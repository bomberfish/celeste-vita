#!/usr/bin/env python3
"""
package.py -- build a PS Vita data set from the user's own Celeste install.

celeste-vita ships no game content.  This script is the only part of the port
that touches the user's files, and it opens them for reading only.  It:

  1. finds a Celeste install (or takes --celeste-dir),
  2. works out whether it is vanilla, Everest-legacy or Everest-core, and
     refuses -- with instructions -- when the managed assembly has been
     rewritten in a way the port cannot run,
  3. checks the versions the port was built against (Celeste 1.4.0.0,
     FNA 21.03.05),
  4. stages Celeste.exe, FNA.dll, gamecontrollerdb.txt and Content/ into an
     output directory laid out exactly like ux0:data/Celeste on the device,
  5. transcodes Content/Graphics/Atlases/**.data into CVTX (block-compressed)
     textures with tools/atlasconv, across all cores, and
  6. optionally wraps a prebuilt eboot.bin into a .vpk.

The output directory is what you copy to the Vita; nothing is ever written back
into the install.

See docs/packaging.md for the on-device layout and the CVTX format spec.
"""

import argparse
import errno
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
sys.path.insert(0, HERE)

import cliassembly  # noqa: E402

# --------------------------------------------------------------------------
# what the port was built against
# --------------------------------------------------------------------------

# CVTX container, as written by tools/atlasconv (see docs/packaging.md 7.2).
CVTX_MAGIC = b"CVTX"
CVTX_VERSION = 1
CVTX_HEADER_SIZE = 64

EXPECTED_CELESTE_VERSION = "1.4.0.0"
EXPECTED_FNA_VERSION = (21, 3, 5, 0)
EXPECTED_MSCORLIB_VERSION = (4, 0, 0, 0)

# Celeste.Celeste::.ctor does `Engine.Version = new Version(1, 4, 0, 0)`.
# In CIL that is ldc.i4.1 ldc.i4.4 ldc.i4.0 ldc.i4.0 newobj, i.e. these bytes
# followed by a 4-byte metadata token.  It occurs exactly once in the shipped
# 1.4.0.0 Celeste.exe, which makes it a cheap and specific version fingerprint
# that does not need an IL parser.  A different point release changes it.
CELESTE_140_IL_FINGERPRINT = b"\x17\x1a\x16\x16\x73"

# Assemblies whose presence in Celeste.exe's AssemblyRef table means the exe was
# converted to .NET Core by Everest's NETCoreifier.  A .NET Framework assembly
# never references these.  (Note: the *string* "System.Runtime" does appear in a
# vanilla Celeste.exe's #Strings heap, which is why this is a table lookup and
# not a byte search -- see tools/cliassembly.py.)
CORE_REF_MARKERS = frozenset([
    "System.Runtime",
    "System.Private.CoreLib",
    "System.Runtime.Extensions",
    "netstandard",
])

# Presence of these means Everest patched the exe in place (legacy mode).
EVEREST_REF_MARKERS = frozenset([
    "Celeste.Mod.mm",
    "MonoMod",
    "MonoMod.Utils",
    "MonoMod.RuntimeDetour",
    "MonoMod.Patcher",
    "MonoMod.Backports",
    "YamlDotNet",
    "Mono.Cecil",
])

# Files the port needs from the install, at the paths the game asks for.
TOP_LEVEL_FILES = ["Celeste.exe", "FNA.dll", "gamecontrollerdb.txt"]

# Content markers used to sanity-check that this really is a complete 1.4
# install (chapter 9 / Farewell is 1.4-and-later content).
CONTENT_MARKERS = [
    "Graphics/Atlases/Gameplay0.data",
    "Graphics/Atlases/Gameplay.meta",
    "Maps/9-Core.bin",
    "Maps/LostLevels.bin",
    "FMOD/Desktop/Master Bank.bank",
    "Dialog/english.txt",
]

# A belt-and-braces guard, not a filter: the plan only ever adds the three
# files in TOP_LEVEL_FILES plus Content/, so nothing here can be picked up by
# accident today. It exists so that a future change that widens the copy rules
# trips an assertion instead of quietly shipping a desktop BCL, Everest, Steam
# or a host-native .dll onto the Vita.
NEVER_COPY_PREFIXES = (
    "Celeste.Mod.", "MonoMod", "Mono.Cecil", "MiniInstaller", "NETCoreifier",
    "Steamworks.NET", "mscorlib", "System.", "System.dll", "Mono.Posix",
    "Mono.Security", "DiscordGameSDK", "DotNetZip", "Jdenticon", "KeraLua",
    "NLua", "Newtonsoft.Json", "YamlDotNet", "MAB.DotIgnore", "Microsoft.",
    "piton-", "everest-lib", "EverestSplash", "runtimes", "vulkan",
    "FNA3D", "libSDL", "SDL2", "libfmod", "fmod", "monoconfig",
    "monomachineconfig", "Celeste.Content.dll",
)


class Fail(Exception):
    """A user-facing failure: printed as an error, no traceback."""


# --------------------------------------------------------------------------
# small helpers
# --------------------------------------------------------------------------

def human(n):
    if n < 1024:
        return "%d B" % n
    for unit in ("KiB", "MiB", "GiB", "TiB"):
        n /= 1024.0
        if n < 1024.0:
            return "%.1f %s" % (n, unit)
    return "%.1f PiB" % n


def rel(path, base):
    try:
        return os.path.relpath(path, base)
    except ValueError:
        return path


def ensure_dir(path):
    try:
        os.makedirs(path)
    except OSError as exc:
        if exc.errno != errno.EEXIST:
            raise


# --------------------------------------------------------------------------
# install discovery
# --------------------------------------------------------------------------

def steam_library_roots():
    """Steam library roots, from the default location plus libraryfolders.vdf."""
    home = os.path.expanduser("~")
    roots = []
    sysname = platform.system()
    if sysname == "Darwin":
        roots.append(os.path.join(home, "Library", "Application Support", "Steam"))
    elif sysname == "Windows":
        for env in ("ProgramFiles(x86)", "ProgramFiles", "ProgramW6432"):
            base = os.environ.get(env)
            if base:
                roots.append(os.path.join(base, "Steam"))
        roots.append(r"C:\Steam")
        for drive in "CDEFGH":
            roots.append("%s:\\SteamLibrary" % drive)
    else:
        roots += [
            os.path.join(home, ".steam", "steam"),
            os.path.join(home, ".steam", "root"),
            os.path.join(home, ".local", "share", "Steam"),
            os.path.join(home, "snap", "steam", "common", ".local", "share", "Steam"),
            os.path.join(home, ".var", "app", "com.valvesoftware.Steam",
                         ".local", "share", "Steam"),
        ]

    # libraryfolders.vdf lists every extra library the user has added.
    extra = []
    for root in list(roots):
        for vdf in (os.path.join(root, "steamapps", "libraryfolders.vdf"),
                    os.path.join(root, "config", "libraryfolders.vdf")):
            if not os.path.isfile(vdf):
                continue
            try:
                with open(vdf, "r", errors="replace") as f:
                    text = f.read()
            except OSError:
                continue
            for m in re.finditer(r'"path"\s*"([^"]+)"', text):
                extra.append(m.group(1).replace("\\\\", os.sep))
    seen, out = set(), []
    for r in roots + extra:
        r = os.path.normpath(r)
        if r not in seen:
            seen.add(r)
            out.append(r)
    return out


def candidate_install_dirs():
    home = os.path.expanduser("~")
    cands = []
    for root in steam_library_roots():
        cands.append(os.path.join(root, "steamapps", "common", "Celeste"))
    # Non-Steam stores keep the same file layout.
    cands += [
        os.path.join(home, "GOG Games", "Celeste"),
        os.path.join(home, "Games", "Celeste"),
        os.path.join(home, "Applications", "Celeste.app"),
        "/Applications/Celeste.app",
        os.path.join(home, ".itch", "celeste"),
    ]
    return cands


def normalise_install_dir(path):
    """Return the directory that actually holds Celeste.exe and Content/."""
    path = os.path.abspath(os.path.expanduser(path))
    tries = [path,
             os.path.join(path, "Celeste.app", "Contents", "Resources"),
             os.path.join(path, "Contents", "Resources"),
             os.path.join(path, "Contents", "MacOS"),
             os.path.join(path, "Celeste")]
    for t in tries:
        if os.path.isdir(os.path.join(t, "Content")) and \
                os.path.isfile(os.path.join(t, "Celeste.exe")):
            return t
    return None


def find_install(explicit):
    if explicit:
        d = normalise_install_dir(explicit)
        if not d:
            raise Fail(
                "no Celeste install at %s\n"
                "  (looked for Celeste.exe next to a Content/ directory, also "
                "inside Celeste.app/Contents/Resources)" % explicit)
        return d
    for c in candidate_install_dirs():
        d = normalise_install_dir(c)
        if d:
            return d
    raise Fail(
        "could not find a Celeste install automatically.\n"
        "  Pass --celeste-dir /path/to/Celeste (the directory that holds "
        "Celeste.exe and Content/).\n"
        "  On macOS that is usually\n"
        "    ~/Library/Application Support/Steam/steamapps/common/Celeste/"
        "Celeste.app/Contents/Resources")


# --------------------------------------------------------------------------
# install classification
# --------------------------------------------------------------------------

class ExeKind(object):
    VANILLA = "vanilla"
    EVEREST_CORE = "everest-core"
    EVEREST_LEGACY = "everest-legacy"
    UNKNOWN = "unknown"


# Per-file expectations: the assembly's own simple name, and references that a
# genuine unpatched copy must have.
EXPECTED_IDENTITY = {
    "Celeste.exe": ("Celeste", ("mscorlib", "FNA")),
    "FNA.dll":     ("FNA", ("mscorlib",)),
}


def classify_assembly(path, name):
    """(kind, AssemblyInfo or None, human-readable reason)."""
    try:
        info = cliassembly.read(path)
    except Exception as exc:  # noqa: BLE001 - any parse failure is a hard no
        return ExeKind.UNKNOWN, None, "cannot read .NET metadata: %s" % exc
    refs = info.ref_names()

    core = sorted(refs & CORE_REF_MARKERS)
    if core:
        return (ExeKind.EVEREST_CORE, info,
                "references .NET Core assemblies (%s)" % ", ".join(core))
    ever = sorted(refs & EVEREST_REF_MARKERS)
    if ever:
        return (ExeKind.EVEREST_LEGACY, info,
                "references Everest/MonoMod assemblies (%s)" % ", ".join(ever))

    want_name, want_refs = EXPECTED_IDENTITY.get(name, (None, ()))
    if want_name and info.name != want_name:
        return (ExeKind.UNKNOWN, info,
                "assembly name is '%s', expected '%s'" % (info.name, want_name))
    missing = [r for r in want_refs if r not in refs]
    if missing:
        return (ExeKind.UNKNOWN, info,
                "does not reference %s (refs: %s)"
                % (", ".join(missing), ", ".join(sorted(refs))))
    return (ExeKind.VANILLA, info,
            "unpatched .NET Framework assembly, refs: %s"
            % ", ".join(sorted(refs)))


REFUSE_CORE = """\
%s has been converted to .NET Core by Everest (%s).

celeste-vita runs the ORIGINAL .NET Framework assembly under its own Mono
runtime. It cannot load a .NET Core assembly, and it will not edit your install
to undo the conversion.

Everest keeps a pre-patch backup at
    %s
and this tool uses that automatically when it is present and unpatched --
but %s

To get an unpatched copy back, do one of:

  * Verify the game files in Steam: Library -> Celeste -> right click ->
    Properties -> Installed Files -> Verify integrity of game files.
    That restores the original %s. (It also removes Everest's patch;
    re-run the Everest installer afterwards if you still want it on desktop.)

  * Or restore orig/%s over %s yourself, if you have that backup.

  * Or point --celeste-dir at a separate unmodified copy of the install.

Nothing was written.\
"""


def pick_assembly(install, name, args):
    """
    Choose the managed file to package for `name`, preferring an Everest
    'orig/' backup when the live one has been patched.
    Returns (path, AssemblyInfo, note).
    """
    live = os.path.join(install, name)
    orig = os.path.join(install, "orig", name)

    live_kind, live_info, live_why = (
        classify_assembly(live, name) if os.path.isfile(live) else
        (ExeKind.UNKNOWN, None, "missing"))
    orig_kind, orig_info, _orig_why = (
        classify_assembly(orig, name) if os.path.isfile(orig) else
        (ExeKind.UNKNOWN, None, "missing"))

    if live_kind == ExeKind.VANILLA:
        note = "unpatched, %s %s" % (live_info.name, live_info.version_str())
        if os.path.isfile(orig):
            note += "; an orig/ backup exists but is not needed"
        return live, live_info, note

    if orig_kind == ExeKind.VANILLA:
        return (orig, orig_info,
                "PATCHED (%s); using Everest's backup orig/%s instead"
                % (live_why, name))

    if live_kind == ExeKind.EVEREST_CORE:
        if args.allow_patched:
            return live, live_info, "PATCHED, forced by --allow-patched: " + live_why
        if not os.path.isfile(orig):
            why_no_backup = "that file does not exist."
        else:
            why_no_backup = ("that file is itself unusable: %s." % _orig_why)
        raise Fail(REFUSE_CORE % (name, live_why, orig, why_no_backup, name,
                                  name, name))

    if live_kind == ExeKind.EVEREST_LEGACY:
        if args.allow_patched:
            return live, live_info, "PATCHED, forced by --allow-patched: " + live_why
        raise Fail(
            "%s has been patched in place by Everest (%s) and there is no "
            "usable backup at %s.\n"
            "  celeste-vita needs the unmodified assembly. Verify the game "
            "files in Steam (Properties -> Installed Files -> Verify integrity "
            "of game files), or restore orig/%s yourself.\n"
            "  Nothing was written." % (name, live_why, orig, name))

    if not os.path.isfile(live):
        raise Fail("%s is missing from %s" % (name, install))

    raise Fail("cannot identify %s: %s.\n"
               "  Refusing to package an assembly the port may not be able to "
               "load. Nothing was written." % (live, live_why))


def check_versions(exe_path, exe_info, fna_info, install, warn):
    """Verify what we can about versions; append notes to `warn`."""
    checks = []

    def vstr(v):
        return ("%d.%d.%d.%d" % v) if v else "absent"

    want_fna = vstr(EXPECTED_FNA_VERSION)
    fna_ref = exe_info.ref_version("FNA") if exe_info else None
    if fna_ref == EXPECTED_FNA_VERSION:
        checks.append("Celeste.exe -> FNA %s  OK" % want_fna)
    else:
        checks.append("Celeste.exe -> FNA %s  MISMATCH (expected %s)"
                      % (vstr(fna_ref), want_fna))
        warn.append("Celeste.exe references FNA %s but the port is built "
                    "against %s, and FNA3D is pinned to the commit that "
                    "pairs with it; graphics behaviour may differ"
                    % (vstr(fna_ref), want_fna))

    ms_ref = exe_info.ref_version("mscorlib") if exe_info else None
    if ms_ref == EXPECTED_MSCORLIB_VERSION:
        checks.append("Celeste.exe -> mscorlib %s  OK" % vstr(ms_ref))
    else:
        checks.append("Celeste.exe -> mscorlib %s  UNEXPECTED" % vstr(ms_ref))
        warn.append("Celeste.exe does not reference mscorlib 4.0.0.0; the "
                    "bundled BCL targets .NET Framework 4.5")

    if fna_info is not None:
        if fna_info.version == EXPECTED_FNA_VERSION:
            checks.append("FNA.dll assembly version %s  OK"
                          % vstr(fna_info.version))
        else:
            checks.append("FNA.dll assembly version %s  MISMATCH (expected %s)"
                          % (vstr(fna_info.version), want_fna))
            warn.append("FNA.dll is %s, not %s; the port pins FNA3D to the "
                        "commit that FNA %s pairs with"
                        % (vstr(fna_info.version), want_fna, want_fna))

    # Celeste's own version number is a hard-coded Version(1,4,0,0) in its
    # constructor, so fingerprint the CIL rather than trusting a file name.
    try:
        with open(exe_path, "rb") as f:
            blob = f.read()
        hits = blob.count(CELESTE_140_IL_FINGERPRINT)
    except OSError as exc:
        hits = -1
        warn.append("could not re-read %s to fingerprint its version: %s"
                    % (exe_path, exc))
    if hits == 1:
        checks.append("Celeste.exe CIL fingerprint -> version %s  OK"
                      % EXPECTED_CELESTE_VERSION)
    elif hits == 0:
        checks.append("Celeste.exe CIL fingerprint -> NOT %s"
                      % EXPECTED_CELESTE_VERSION)
        warn.append("Celeste.exe does not contain the "
                    "Engine.Version = new Version(1,4,0,0) code sequence, so "
                    "it is probably not 1.4.0.0. The port has only been "
                    "developed against 1.4.0.0")
    elif hits > 1:
        checks.append("Celeste.exe CIL fingerprint -> ambiguous (%d hits)" % hits)

    missing = [m for m in CONTENT_MARKERS
               if not os.path.isfile(os.path.join(install, "Content", m))]
    if missing:
        checks.append("Content markers -> MISSING %s" % ", ".join(missing))
        warn.append("these expected content files are missing, so the install "
                    "may be incomplete or an older version: %s"
                    % ", ".join(missing))
    else:
        checks.append("Content markers (incl. chapter 9 / Farewell)  OK")

    if exe_info is not None and "Steamworks.NET" in exe_info.ref_names():
        warn.append("Celeste.exe references Steamworks.NET %s. The desktop "
                    "Steamworks.NET.dll is deliberately NOT copied (it needs "
                    "the Steam client); the runtime shipped in the VPK has to "
                    "supply a stub assembly with that identity, or the CLR "
                    "will fail to load Celeste.exe"
                    % vstr(exe_info.ref_version("Steamworks.NET")))
    return checks


# --------------------------------------------------------------------------
# atlasconv
# --------------------------------------------------------------------------

def build_atlasconv(args):
    src = os.path.join(HERE, "atlasconv", "atlasconv.c")
    if not os.path.isfile(src):
        raise Fail("missing %s" % src)
    if args.atlasconv:
        exe = os.path.abspath(os.path.expanduser(args.atlasconv))
        if not os.path.isfile(exe):
            raise Fail("--atlasconv %s does not exist" % exe)
        return exe

    outdir = os.path.join(HERE, ".build")
    ensure_dir(outdir)
    exe = os.path.join(outdir, "atlasconv")
    if os.path.isfile(exe) and os.path.getmtime(exe) >= os.path.getmtime(src) \
            and not args.force:
        return exe
    cc = args.cc or os.environ.get("CC") or "cc"
    cmd = [cc, "-O2", "-std=c99", "-o", exe, src, "-lm"]
    try:
        subprocess.run(cmd, check=True, cwd=os.path.join(HERE, "atlasconv"))
    except FileNotFoundError:
        raise Fail("no host C compiler: '%s' not found. Install Xcode command "
                   "line tools / gcc, or pass --atlasconv with a prebuilt "
                   "binary." % cc)
    except subprocess.CalledProcessError as exc:
        raise Fail("failed to build atlasconv (%s exited %d)"
                   % (" ".join(cmd), exc.returncode))
    return exe


# --------------------------------------------------------------------------
# the plan
# --------------------------------------------------------------------------

class Job(object):
    __slots__ = ("kind", "src", "dst", "src_size", "out_size", "error",
                 "warning", "dup_src", "extra")

    def __init__(self, kind, src, dst, src_size, dup_src=False, extra=None):
        self.kind = kind          # "copy" or "atlas"
        self.src = src
        self.dst = dst
        self.src_size = src_size
        self.out_size = 0
        self.error = None
        self.warning = None       # non-fatal atlasconv stderr, surfaced below
        # True for the extra verbatim .data copy that --keep-data stages beside
        # a .cvtx. Its output bytes are real and are counted, but its *input*
        # bytes are the same bytes the "atlas" job already counted, so the input
        # totals must not add them twice.
        self.dup_src = dup_src
        # Per-job atlasconv arguments, on top of the run-wide ones. Only
        # --half uses this so far; see HALVE_PREFIXES.
        self.extra = list(extra) if extra else []


# Atlas groups stored at half resolution.
#
# The device cannot hold Celeste's atlases: 207 MiB of them against ~112 MiB of
# CDRAM and a main partition already shared with two heaps (docs/mono-port.md).
# Halving a group quarters it, and for art that is drawn far smaller than it is
# stored that is close to invisible.
#
# THIS LIST IS NOT "the big ones". Two of the biggest must never be halved:
# Gameplay0 and Gui0 are pixel art at 1:1 with Celeste's internal 320x180 buffer,
# so halving them destroys the art instead of saving memory quietly.
#
# Portraits/<character>/ qualifies because a textbox portrait's on-screen size is
# not its texture size: Textbox.cs reads
#     portraitScale = 240f / (float) xml.AttrInt ("size", 160)
# from the sprite's own element in Portraits.xml. All 11 portrait sprites use the
# default 160, so stage_portrait_scale() below writes size="80" into each, which
# doubles the scale and cancels the halving exactly.
#
# WHICH directories, exactly. This started as "everything under Portraits/ in a
# subdirectory" and that was wrong: Portraits/ also holds directories that are
# not textbox portraits and get no compensating size attribute, so halving them
# shrinks them on screen. textbox/ is the clearest -- Textbox.cs takes the frame
# with GFX.Portraits["textbox/default"] and draws it unscaled, so a halved
# textbox is a visibly broken UI. credits/ and mom/ are likewise undeclared, and
# the loose files (final1..5, finalbg, hug*) are the ending vignettes, drawn by
# CS08_Ending.cs as Image(GFX.Portraits[...]) at Scale = Vector2.One.
#
# So the set of halved directories is derived from Portraits.xml itself and is
# exactly the set of sprites stage_portrait_scale() writes size="80" into. That
# correspondence is the invariant worth having: anything halved is compensated,
# anything not declared is left alone, and neither list can drift from the other
# because both come from the same parse.
PORTRAIT_ATLAS_ROOT = "Graphics/Atlases/Portraits/"

# Textures sampled by 3D geometry, where halving is invisible by construction.
#
# A DIFFERENT justification from the portraits, and a stronger one. These are
# applied to ObjModel meshes whose vertices carry normalized texture coordinates
# (ObjModel.cs builds VertexPositionTexture with TextureCoordinate = uvs[...] read
# from the .obj), so nothing anywhere depends on the texture's pixel dimensions --
# no rect, no scale, no XML attribute. Halving changes the sampled detail and
# nothing else, so unlike the portraits this needs no compensating edit at all.
#
# The names come from MTN.Load(), which is the only thing that binds them:
#   Mountain["mountain_N"|"buildings_N"|"skybox_N"] -> the terrain/building/skybox
#   models, plus moon, fog, space, spacestars and starstream, all mesh-sampled.
# Named individually rather than by directory because Graphics/Atlases/Mountain/
# also holds ordinary 2D sprites (marker/ and others) that are drawn through
# MTexture rects and must keep their resolution.
MESH_TEXTURES = frozenset(
    "Graphics/Atlases/Mountain/" + n for n in (
        "mountain_0", "mountain_1", "mountain_2",
        "buildings_0", "buildings_1", "buildings_2",
        "skybox_0", "skybox_1", "skybox_2",
        "moon", "fog", "space", "spacestars", "starstream",
    )
)


def portrait_sprite_dirs(install):
    """Directory paths declared by the portrait sprites in Portraits.xml.

    Returns a set of names without trailing slashes, e.g. {"madeline", "ghost"}.
    Empty when the file is missing or declares no directory paths, which makes
    the halving a no-op rather than a guess.
    """
    import xml.etree.ElementTree as ET

    src = os.path.join(install, "Content", "Graphics", "Portraits.xml")
    if not os.path.isfile(src):
        return set()
    try:
        root = ET.parse(src).getroot()
    except ET.ParseError:
        return set()
    dirs = set()
    for el in root:
        path = el.get("path") or ""
        if path.endswith("/") and "/" not in path[:-1]:
            dirs.add(path[:-1])
    return dirs


def atlas_extra_for(rel_posix, halve_dirs):
    """Per-file atlasconv arguments for the atlas at this content-relative path."""
    if rel_posix.endswith(".data") and rel_posix[:-len(".data")] in MESH_TEXTURES:
        return ["--half"]
    if not rel_posix.startswith(PORTRAIT_ATLAS_ROOT):
        return []
    tail = rel_posix[len(PORTRAIT_ATLAS_ROOT):]
    if "/" not in tail:
        return []                      # a loose file, not a portrait directory
    if tail.split("/", 1)[0] not in halve_dirs:
        return []
    return ["--half"]


def build_plan(install, out_root, args):
    jobs = []
    skipped_top = []
    halve_dirs = portrait_sprite_dirs(install)

    for name in TOP_LEVEL_FILES:
        src = os.path.join(install, name)
        if not os.path.isfile(src):
            raise Fail("%s is missing from %s" % (name, install))

    # Celeste.exe / FNA.dll come from pick_assembly (which may point at orig/),
    # so they are added by the caller. gamecontrollerdb.txt is a plain copy.
    src = os.path.join(install, "gamecontrollerdb.txt")
    jobs.append(Job("copy", src, os.path.join(out_root, "gamecontrollerdb.txt"),
                    os.path.getsize(src)))

    content = os.path.join(install, "Content")
    if not os.path.isdir(content):
        raise Fail("no Content/ directory in %s" % install)

    for dirpath, dirnames, filenames in os.walk(content):
        dirnames.sort()
        for fn in sorted(filenames):
            if fn == ".DS_Store":
                continue
            src = os.path.join(dirpath, fn)
            if os.path.islink(src) and not os.path.exists(src):
                continue
            r = os.path.relpath(src, content)
            try:
                size = os.path.getsize(src)
            except OSError:
                continue
            is_atlas = (fn.lower().endswith(".data")
                        and r.replace(os.sep, "/").startswith("Graphics/"))
            if is_atlas and not args.skip_atlas:
                dst = os.path.join(out_root, "Content",
                                   r[:-len(".data")] + ".cvtx")
                jobs.append(Job("atlas", src, dst, size,
                                extra=atlas_extra_for(r.replace(os.sep, "/"),
                                                      halve_dirs)))
                if args.keep_data:
                    jobs.append(Job("copy", src,
                                    os.path.join(out_root, "Content", r), size,
                                    dup_src=True))
            else:
                jobs.append(Job("copy", src,
                                os.path.join(out_root, "Content", r), size))

    # Everything else in the install is deliberately left behind: the port
    # brings its own BCL, has no Steam/Everest/MonoMod support, and ships its
    # own FNA3D, SDL2 and FMOD builds. Recorded so the summary can say so out
    # loud instead of silently omitting it.
    for fn in sorted(os.listdir(install)):
        if fn in TOP_LEVEL_FILES or fn in ("Content", "orig") or fn.startswith("."):
            continue
        skipped_top.append(fn)
    return jobs, skipped_top


# Same bounds atlasconv enforces (MAX_DIM / GAME_BUFFER_PX in atlasconv.c), so
# the two agree on what a plausible .data header looks like.
DATA_MAX_DIM = 8192
GAME_BUFFER_PX = 16 * 1024 * 1024      # the game's fixed 0x4000000-byte buffer


def data_dims(path):
    """(width, height, has_alpha) from a Celeste .data header.

    Raises Fail on anything that is not a plausible header. The pixel count it
    yields feeds the "once decoded to RGBA" line in the summary, which is the
    number the 340 MB Vita RAM budget is judged against, so returning a silent 0
    for an unreadable header would quietly understate it. Callers report what
    they could not read instead.
    """
    try:
        with open(path, "rb") as f:
            hdr = f.read(9)
    except OSError as exc:
        raise Fail("%s: cannot read the .data header: %s" % (path, exc))
    if len(hdr) < 9:
        raise Fail("%s: only %d bytes, too short to be a .data header"
                   % (path, len(hdr)))
    w, h = struct.unpack("<ii", hdr[:8])
    if not (0 < w <= DATA_MAX_DIM and 0 < h <= DATA_MAX_DIM):
        raise Fail("%s: implausible .data dimensions %dx%d" % (path, w, h))
    if hdr[8] > 1:
        raise Fail("%s: .data hasAlpha byte is %d, expected 0 or 1"
                   % (path, hdr[8]))
    return w, h, hdr[8] == 1


def data_rgba_size(path):
    """width*height*4 from a .data header: how much RAM the raw texture needs."""
    w, h, _ = data_dims(path)
    return w * h * 4


def cvtx_intact(path, st):
    """True when path is a complete CVTX container of exactly the size its own
    header declares.

    An atlas job's output size cannot be predicted without re-encoding, so the
    freshness test cannot compare against an expected byte count the way the
    copy jobs do. What it *can* do is ask the container whether it is whole:
    magic, header_size, data_offset, and st_size == data_offset + data_size.
    That rejects a truncated or half-written .cvtx instead of trusting any
    non-empty file, which is what the old `st_size == 0` test did.
    """
    if st.st_size < CVTX_HEADER_SIZE:
        return False
    try:
        with open(path, "rb") as f:
            hdr = f.read(CVTX_HEADER_SIZE)
    except OSError:
        return False
    if len(hdr) < CVTX_HEADER_SIZE or hdr[:4] != CVTX_MAGIC:
        return False
    version, hdr_size = struct.unpack_from("<HH", hdr, 4)
    data_off, data_size = struct.unpack_from("<II", hdr, 36)
    if version != CVTX_VERSION or hdr_size != CVTX_HEADER_SIZE:
        return False
    if data_off != CVTX_HEADER_SIZE:
        return False
    return st.st_size == data_off + data_size


def needs_work(job, force):
    if force:
        return True
    try:
        st = os.stat(job.dst)
    except OSError:
        return True
    if job.kind == "copy":
        return st.st_size != job.src_size or st.st_mtime < os.path.getmtime(job.src)
    if not cvtx_intact(job.dst, st) or st.st_mtime < os.path.getmtime(job.src):
        return True
    # The conversion OPTIONS are part of the output, not just the input bytes.
    # Without this, adding or removing --half leaves every previously converted
    # atlas in place -- intact, newer than its source, and the wrong resolution.
    # This project has already lost time twice to a build that reported success
    # while shipping stale artefacts, so the check compares what the container
    # actually holds against what the current options ask for.
    want = expected_cvtx_dims(job)
    if want is not None:
        have = cvtx_dims(job.dst)
        if have is not None and have != want:
            return True
    return False


def cvtx_dims(path):
    """(width, height) a CVTX container declares, or None if unreadable."""
    try:
        with open(path, "rb") as f:
            hdr = f.read(CVTX_HEADER_SIZE)
    except OSError:
        return None
    if len(hdr) < CVTX_HEADER_SIZE:
        return None
    return struct.unpack_from("<II", hdr, 16)


def expected_cvtx_dims(job):
    """Dimensions this atlas job should produce, or None when not determinable.

    Mirrors atlasconv's --half: each halving is a floor-divide with a floor of 1,
    matching downsample_box().
    """
    halvings = 0
    for a in job.extra:
        if a == "--half":
            halvings += 1
        elif a.startswith("--half="):
            try:
                halvings += int(a.split("=", 1)[1])
            except ValueError:
                return None
    try:
        # data_dims returns (width, height, has_alpha).
        w, h, _alpha = data_dims(job.src)
    except Fail:
        return None       # not a readable .data; the conversion will report it
    if not w or not h:
        return None
    for _ in range(halvings):
        w = max(1, w // 2)
        h = max(1, h // 2)
    return (w, h)


def run_copy(job):
    ensure_dir(os.path.dirname(job.dst))
    tmp = job.dst + ".part"
    shutil.copyfile(job.src, tmp)
    shutil.copystat(job.src, tmp)
    os.replace(tmp, job.dst)
    job.out_size = os.path.getsize(job.dst)


def run_atlas(job, atlasconv, extra):
    ensure_dir(os.path.dirname(job.dst))
    cmd = [atlasconv] + extra + job.extra + [job.src, job.dst]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        job.error = (p.stderr.strip() or p.stdout.strip()
                     or "atlasconv exited %d" % p.returncode)
        return
    # atlasconv writes non-fatal warnings to stderr on an otherwise successful
    # run -- notably "this atlas is larger than the buffer the unmodified game
    # allocates". Swallowing those made the one condition that most needs saying
    # the one condition never said, so they are kept and reported.
    if p.stderr.strip():
        job.warning = p.stderr.strip()
    job.out_size = os.path.getsize(job.dst)


# --------------------------------------------------------------------------
# vpk
# --------------------------------------------------------------------------

def make_vpk(args, out_dir, notes):
    eboot = args.eboot or os.path.join(REPO, "build", "eboot.bin")
    if not os.path.isfile(eboot):
        notes.append(
            "--vpk requested but %s does not exist, so no .vpk was built.\n"
            "    Build the Vita executable first (the shared CMake build "
            "writes build/eboot.bin), or pass --eboot <path>." % eboot)
        return None
    pack = shutil.which("vita-pack-vpk")
    mksfo = shutil.which("vita-mksfoex")
    if not pack or not mksfo:
        notes.append(
            "--vpk requested but %s is not on PATH, so no .vpk was built.\n"
            "    Add $VITASDK/bin to PATH (vitasdk is expected at "
            "/usr/local/vitasdk)."
            % ("vita-pack-vpk" if not pack else "vita-mksfoex"))
        return None

    stage = os.path.join(out_dir, ".vpk-stage")
    ensure_dir(stage)
    sfo = os.path.join(stage, "param.sfo")
    subprocess.run([mksfo, "-s", "TITLE_ID=%s" % args.title_id,
                    args.title_name, sfo], check=True)

    vpk = os.path.join(out_dir, "%s.vpk" % args.vpk_name)
    cmd = [pack, "-s", sfo, "-b", eboot]
    if args.sce_sys:
        base = os.path.abspath(os.path.expanduser(args.sce_sys))
        if not os.path.isdir(base):
            raise Fail("--sce-sys %s is not a directory" % base)
        for dp, _dn, fns in os.walk(base):
            for fn in sorted(fns):
                p = os.path.join(dp, fn)
                cmd += ["-a", "%s=sce_sys/%s" % (p, os.path.relpath(p, base))]
    cmd.append(vpk)
    subprocess.run(cmd, check=True)
    shutil.rmtree(stage, ignore_errors=True)
    notes.append("VPK contains eboot.bin and param.sfo only: the ~%s of game "
                 "data goes on the memory card, not in the VPK." % "1 GiB")
    return vpk


# --------------------------------------------------------------------------
# main
# --------------------------------------------------------------------------

def parse_args(argv):
    p = argparse.ArgumentParser(
        prog="package.py",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        description=__doc__)
    p.add_argument("--celeste-dir", metavar="DIR",
                   help="the Celeste install to read (default: autodetect "
                        "Steam/GOG paths for this OS)")
    p.add_argument("--out", metavar="DIR",
                   default=os.path.join(REPO, "dist", "vita"),
                   help="output directory; a 'Celeste' subdirectory is created "
                        "inside it that mirrors ux0:data/Celeste "
                        "(default: %(default)s)")
    p.add_argument("--skip-atlas", action="store_true",
                   help="copy Graphics/**.data verbatim instead of transcoding "
                        "(fast dry run; the result is NOT usable on device "
                        "unless the runtime decodes .data itself)")
    p.add_argument("--keep-data", action="store_true",
                   help="also copy the original .data files alongside the "
                        ".cvtx output (roughly doubles the graphics footprint)")
    p.add_argument("--jobs", "-j", type=int, default=0, metavar="N",
                   help="parallel transcodes (default: min(cpus, 8); each one "
                        "can use ~90 MiB of RAM)")
    p.add_argument("--hq", action="store_true",
                   help="atlasconv --hq: slower block search. Measured gain on "
                        "Gameplay0 is +0.08 dB PSNR, so this is rarely worth it")
    p.add_argument("--mips", action="store_true",
                   help="generate mip chains (Celeste never samples them; only "
                        "useful for the Mountain model textures)")
    p.add_argument("--verify-sample", type=int, default=3, metavar="N",
                   help="run atlasconv --verify on the N largest atlases and "
                        "print the measured round-trip error (0 to disable)")
    p.add_argument("--vpk", action="store_true",
                   help="also wrap a prebuilt eboot.bin into a .vpk")
    p.add_argument("--eboot", metavar="PATH",
                   help="eboot.bin for --vpk (default: <repo>/build/eboot.bin)")
    p.add_argument("--sce-sys", metavar="DIR",
                   help="directory whose contents become sce_sys/ in the VPK")
    p.add_argument("--title-id", default="CLST00001",
                   help="VPK title id (default: %(default)s)")
    p.add_argument("--title-name", default="Celeste",
                   help="VPK title (default: %(default)s)")
    p.add_argument("--vpk-name", default="celeste-vita",
                   help="basename of the .vpk (default: %(default)s)")
    p.add_argument("--atlasconv", metavar="PATH",
                   help="use this prebuilt atlasconv instead of compiling one")
    p.add_argument("--cc", metavar="CC", help="host C compiler (default: $CC or cc)")
    p.add_argument("--no-check", action="store_true",
                   help="skip the cvtxcheck validation pass over the staged "
                        "containers")
    p.add_argument("--force", action="store_true",
                   help="redo work whose output already looks up to date")
    p.add_argument("--allow-patched", action="store_true",
                   help="package a Celeste.exe that Everest has patched. It "
                        "almost certainly will not run; for development only")
    p.add_argument("--dry-run", action="store_true",
                   help="identify the install and print the plan, write nothing")
    p.add_argument("--quiet", action="store_true", help="no progress output")
    return p.parse_args(argv[1:])


# Where an FMOD shared library might be, in the order worth trying. Everest
# installs carry the Windows natives for every platform under everest-lib/, which
# is convenient here because the PE build is the one the extractor can read.
FMOD_LIB_CANDIDATES = (
    "everest-lib/lib64-win-x64/fmod64.dll",
    "everest-lib/lib64-win-x64/fmodstudio64.dll",
    "fmod64.dll",
    "fmodstudio64.dll",
    "lib64-win-x64/fmod64.dll",
)


# The container archive: one file instead of 1065.
#
# MEASURED REASON. Texture loading is 84% filesystem, and it is the per-file cost
# that dominates rather than the bytes: on hardware, 600 textures cost 17.9 s in
# open+read against 3.6 s of GPU upload -- about 30 ms per file, for files averaging
# 25 KiB. A directory lookup and open on the memory card is simply expensive, and
# the port pays it 868 times during startup. GFX LOAD is 28 s of the 42 s to first
# frame, so this is the largest single startup cost in the port.
#
# One archive plus an index replaces 868 opens with one open and 868 seeks. The
# individual .cvtx files are still staged, so the runtime can fall back to them and
# an older runtime keeps working -- the cost is disk space on the card, which is the
# cheapest resource here.
#
# FORMAT, little-endian throughout:
#   magic   "CVPK"                     4 bytes
#   version u16 = 1                    2
#   pad     u16 = 0                    2
#   count   u32                        4
#   index   count x { pathLen u16, path utf8, offset u32, length u32 }
#   payload each entry's bytes, 4-byte aligned, in index order
#
# Paths are content-relative with forward slashes ("Graphics/Atlases/Gui0.cvtx"), so
# the runtime can look up exactly the string it would otherwise have opened.
CVPK_MAGIC = b"CVPK"
CVPK_VERSION = 1


def stage_cvtx_pak(out_root, jobs, warn):
    """Build Content/cvtx.pak from the .cvtx files this run staged."""
    content = os.path.join(out_root, "Content")
    entries = []
    for j in jobs:
        if j.kind != "atlas" or j.error:
            continue
        if not j.dst.endswith(".cvtx") or not os.path.isfile(j.dst):
            continue
        rel = os.path.relpath(j.dst, content).replace(os.sep, "/")
        entries.append((rel, j.dst, os.path.getsize(j.dst)))
    if not entries:
        return None
    entries.sort()

    index = bytearray()
    for rel, _path, size in entries:
        raw = rel.encode("utf-8")
        if len(raw) > 0xFFFF:
            warn("cvtx.pak: path too long to index, skipped: %s" % rel)
            return None
        index += struct.pack("<H", len(raw)) + raw + struct.pack("<II", 0, size)

    header_size = 4 + 2 + 2 + 4 + len(index)
    # Offsets are absolute in the file, so fill them in once the header size is
    # known. Rebuilt rather than patched, to keep the layout in one place.
    index = bytearray()
    offset = (header_size + 3) & ~3
    placed = []
    for rel, path, size in entries:
        raw = rel.encode("utf-8")
        index += struct.pack("<H", len(raw)) + raw + struct.pack("<II", offset, size)
        placed.append((path, offset, size))
        offset = (offset + size + 3) & ~3

    dst = os.path.join(content, "cvtx.pak")
    ensure_dir(os.path.dirname(dst))
    with open(dst, "wb") as f:
        f.write(CVPK_MAGIC)
        f.write(struct.pack("<HHI", CVPK_VERSION, 0, len(entries)))
        f.write(index)
        for path, off, size in placed:
            if f.tell() < off:
                f.write(b"\0" * (off - f.tell()))
            with open(path, "rb") as src:
                f.write(src.read())
    total = os.path.getsize(dst)
    return "cvtx.pak: %d container(s), %s (replaces %d file opens at load time)" % (
        len(entries), human(total), len(entries))


def half_field(v):
    """Halve one int16 of frame geometry, INCLUDING negative values.

    THE BUG THIS REPLACES, because it survived a round-trip check and still shipped:

        vals = [max(1, v // 2) if v > 0 else v for v in vals]

    `if v > 0` quietly passed negatives through untouched. Six of the eight fields are
    never negative, so for an ordinary portrait -- offsets 0, everything else positive --
    the output was correct and the bug was invisible. The trimmed ones are not ordinary:

        ghost/serious27  src (0,0,160,279, -240,-240, 640,640)
                         got (0,0, 80,139, -240,-240, 320,320)   <- offsets unhalved

    Badeline's ghost portraits are trimmed out of a 640x640 canvas with a -240 offset,
    which is what lets her hair hang below the frame and, later, climb out of it. With
    the offset left at full scale and everything around it halved, Textbox draws the
    portrait 360 units off in both axes at scale 3.0 -- reported as "the portrait is
    skewed way out of place". Every 160x160 portrait rendered correctly throughout,
    which is exactly why this took so long to find.

    Rounding mirrors the positive case (toward zero, clamped away from zero) so a
    one-pixel frame cannot collapse to nothing in either direction.
    """
    if v == 0:
        return 0
    if v > 0:
        return max(1, v // 2)
    return -max(1, (-v) // 2)


def stage_portrait_meta(install, out_root, warn):
    """Halve the frame geometry in Portraits.meta for the halved portrait directories.

    THE OTHER HALF OF stage_portrait_scale, AND IT WAS MISSING. That function fixes the
    draw SCALE (Textbox.cs reads size= from Portraits.xml) and this fixes the ORIGIN,
    which comes from somewhere else entirely: the .meta carries realWidth/realHeight --
    the untrimmed frame size that Monocle's <Center /> centres on. Copying the .meta
    unchanged left the origin at 80 for an 80x80 texture, and Textbox.cs hardcodes

        portraitSprite.Position += new Vector2 (120f, 272f * tween * 0.5f);

    on the assumption that origin * scale == 120. At scale 3.0 the origin contributed 240,
    so every dialogue portrait drew exactly 120 units up and left of the textbox -- half
    its own size off, which is what a player saw and reported as "the center is anchored
    to the top left corner".

    Format, reverse-engineered from the bytes and verified against a known frame
    (final1 -> 0,0,1920,1080, 0,0,1920,1080):

        int32  version
        string command                      (7-bit length prefix, as BinaryReader writes)
        float  packer stamp
        int16  pageCount
          string pageName
          int16 spriteCount
            string spriteName
            int16 x, y, width, height, offsetX, offsetY, realWidth, realHeight

    REFUSES RATHER THAN GUESSES. Before writing anything it runs a no-op pass and checks
    that the output is byte-identical to the input. A binary asset rewriter that merely
    produces plausible numbers looks exactly like one that works until something renders
    wrong hours later, so the round-trip is the licence to write at all.
    """
    rel = os.path.join("Content", "Graphics", "Atlases", "Portraits.meta")
    src = os.path.join(install, rel)
    dst = os.path.join(out_root, rel)
    if not os.path.isfile(src):
        warn("no %s in the install; halved portraits will draw off-centre" % rel)
        return None
    halve_dirs = portrait_sprite_dirs(install)
    if not halve_dirs:
        return None                       # nothing halved; leave it alone

    def rd_str(d, off):
        n = 0
        shift = 0
        while True:
            b = d[off]
            off += 1
            n |= (b & 0x7f) << shift
            if not (b & 0x80):
                break
            shift += 7
        return d[off:off + n].decode("utf-8"), off + n

    def walk(data, dirs):
        out = bytearray()
        off = 0
        out += data[off:off + 4]; off += 4                    # version
        _, noff = rd_str(data, off); out += data[off:noff]; off = noff
        out += data[off:off + 4]; off += 4                    # packer stamp
        pages = struct.unpack_from("<h", data, off)[0]
        out += data[off:off + 2]; off += 2
        touched = 0
        for _ in range(pages):
            _, noff = rd_str(data, off); out += data[off:noff]; off = noff
            count = struct.unpack_from("<h", data, off)[0]
            out += data[off:off + 2]; off += 2
            for _ in range(count):
                name, noff = rd_str(data, off); out += data[off:noff]; off = noff
                vals = list(struct.unpack_from("<8h", data, off)); off += 16
                norm = name.replace("\\", "/")
                top = norm.split("/", 1)[0]
                if "/" in norm and top in dirs:
                    vals = [half_field(v) for v in vals]
                    touched += 1
                out += struct.pack("<8h", *vals)
        if off != len(data):
            raise Fail("%s: %d trailing byte(s); the layout is not what this expects"
                       % (rel, len(data) - off))
        return bytes(out), touched

    def read_frames(buf):
        """name -> the 8 geometry fields, for comparing a rewrite against its input."""
        frames = {}
        o = 4
        _, o = rd_str(buf, o)
        o += 4
        npages = struct.unpack_from("<h", buf, o)[0]
        o += 2
        for _ in range(npages):
            _, o = rd_str(buf, o)
            cnt = struct.unpack_from("<h", buf, o)[0]
            o += 2
            for _ in range(cnt):
                nm, o = rd_str(buf, o)
                frames[nm.replace("\\", "/")] = struct.unpack_from("<8h", buf, o)
                o += 16
        return frames

    data = open(src, "rb").read()
    same, _ = walk(data, set())
    if same != data:
        raise Fail("%s: a no-op rewrite did not reproduce the input, so this parser does "
                   "not understand the file; refusing to modify it" % rel)
    out, touched = walk(data, halve_dirs)

    # Verify the halving actually halved, field by field. The round-trip check above
    # only proves the parser understands the layout -- it passed happily while negative
    # offsets were being copied through at full scale. This compares every touched
    # sprite against its source and fails if any field is not within a rounding step of
    # half, which is the invariant the whole function exists to establish.
    before, after = read_frames(data), read_frames(out)
    for name, src_vals in before.items():
        top = name.split("/", 1)[0]
        if "/" not in name or top not in halve_dirs:
            continue
        for i, (a, b) in enumerate(zip(src_vals, after[name])):
            if abs(b) > abs(a) // 2 + 1:
                raise Fail("%s: %s field %d is %d, which is not half of %d -- the "
                           "halving missed it" % (rel, name, i, b, a))

    ensure_dir(os.path.dirname(dst))
    open(dst, "wb").write(out)
    return ("Portraits.meta: geometry halved for %d sprite(s) in %d directory(ies), so "
            "<Center /> origins match the halved textures" % (touched, len(halve_dirs)))


# NO LIVEAREA STAGING HERE, deliberately.
#
# The bubble icon and LiveArea background were briefly generated here from the
# player's install, to keep game artwork out of the VPK. That was wrong on both
# counts: it made a homescreen icon require a Celeste install plus an image
# resizer, and bundling interface chrome is agreed to be fine for this project.
# They are committed under assets/sce_sys/ and packaged by src/launcher/CMakeLists.
#
# This script's job is converting game CONTENT into the formats the port reads --
# .cvtx textures, the atlas .meta geometry, the cvtx.pak archive. The on-device
# preparer now implements these transforms too; this remains the desktop path
# and independent reference for its verification.


def stage_portrait_scale(install, out_root, warn):
    """Rewrite Portraits.xml so halved portraits still draw at full size.

    This is the other half of HALVE_PREFIXES and is NOT optional: shipping the
    halved images without it makes every textbox portrait draw at half size.
    Textbox.cs sizes a portrait as

        portraitScale = 240f / (float) xml.AttrInt ("size", 160)

    read from that sprite's own element in Portraits.xml, and the stock file sets
    size on none of its 11 sprites, so all of them use 160 and a scale of 1.5.
    Writing size="80" doubles the scale to 3.0, which exactly cancels the halved
    pixels -- the portrait occupies the same 240 units it always did.

    Returns a note for the summary, or None if nothing needed doing. The game's
    own file is never touched: this reads from the install and writes only into
    the staging tree.
    """
    import xml.etree.ElementTree as ET

    rel = os.path.join("Content", "Graphics", "Portraits.xml")
    src = os.path.join(install, rel)
    dst = os.path.join(out_root, rel)
    if not os.path.isfile(src):
        warn("no Content/Graphics/Portraits.xml in the install; portraits will "
             "draw at half size if their atlases were halved")
        return None
    halve_dirs = portrait_sprite_dirs(install)
    if not halve_dirs:
        return None            # nothing was halved; leave the file alone

    try:
        tree = ET.parse(src)
    except ET.ParseError as exc:
        raise Fail("could not parse %s: %s" % (src, exc))
    root = tree.getroot()

    changed = 0
    for el in root:
        have = el.get("size")
        if have is None:
            el.set("size", "80")
            changed += 1
        else:
            # Someone (a future group, a modded install) already set one. Halve
            # it rather than overwrite, and refuse rather than guess if it is
            # not a number we can halve cleanly.
            try:
                n = int(have)
            except ValueError:
                raise Fail("%s: <%s size=\"%s\"> is not an integer; cannot "
                           "compensate for halved portraits"
                           % (rel, el.tag, have))
            if n % 2 != 0:
                warn("%s: <%s size=\"%d\"> is odd; halving rounds down and the "
                     "portrait will be very slightly off" % (rel, el.tag, n))
            el.set("size", str(max(1, n // 2)))
            changed += 1

    ensure_dir(os.path.dirname(dst))
    tree.write(dst, encoding="utf-8", xml_declaration=True)
    return "Portraits.xml: size= set on %d sprite(s) to match halved portraits" % changed


def stage_vorbis_setup(install, out_root, warn):
    """Generate Content/FMOD/Desktop/fmod_vorbis_setup.bin from the user's FMOD.

    Without this file the port has no audio at all, and the failure is quiet in
    the worst way: every bank parses, every event resolves, the mixer runs, and
    each sample returns FMOD_ERR_FORMAT when something tries to play it. FSB5
    Vorbis streams are headerless -- a sample names its encoder's setup packet by
    crc32 and the packet itself lives inside the FMOD shared library, not in the
    bank -- so the packets have to come from the player's own copy of FMOD.

    Which is why this is generated here and never shipped: the codebooks are
    FMOD's, they stay on the machine that extracted them, and this repository
    contains none of them. Same rule as the atlases, for the same reason.

    Returns a one-line status for the summary. Never raises: no audio is a
    degraded port, not a failed packaging run, and saying so beats aborting.
    """
    dst_dir = os.path.join(out_root, "Content", "FMOD", "Desktop")
    dst = os.path.join(dst_dir, "fmod_vorbis_setup.bin")
    extractor = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                             "..", "src", "fmodvita", "test",
                             "extract_vorbis_setup.py")
    extractor = os.path.normpath(extractor)

    if not os.path.isdir(dst_dir):
        return "not staged (no Content/FMOD/Desktop in this staging set)"
    if not os.path.isfile(extractor):
        warn.append("%s is missing, so no Vorbis setup sidecar was generated "
                    "and the port will be silent." % extractor)
        return "FAILED (extractor missing)"

    lib = None
    for cand in FMOD_LIB_CANDIDATES:
        q = os.path.join(install, cand)
        if os.path.isfile(q):
            lib = q
            break
    if lib is None:
        warn.append(
            "no FMOD library found in your install (looked for %s), so no "
            "Vorbis setup sidecar could be generated. The game will run with "
            "NO AUDIO: FSB5 Vorbis is headerless and the setup packets live in "
            "FMOD's own library. The extractor reads the Windows build; if you "
            "have one from any Celeste install, run "
            "src/fmodvita/test/extract_vorbis_setup.py by hand and put the "
            "result at Content/FMOD/Desktop/fmod_vorbis_setup.bin."
            % ", ".join(FMOD_LIB_CANDIDATES))
        return "NOT GENERATED (no FMOD library found; the port will be silent)"

    try:
        proc = subprocess.run(
            [sys.executable, extractor, lib, dst],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    except OSError as exc:
        warn.append("could not run %s (%s); the port will be silent."
                    % (extractor, exc))
        return "FAILED (%s)" % exc

    if proc.returncode != 0 or not os.path.isfile(dst):
        tail = (proc.stdout or b"").decode("utf-8", "replace").strip()
        tail = tail.splitlines()[-1] if tail else "no output"
        warn.append("extracting the Vorbis setup packets from %s failed (%s); "
                    "the port will be silent."
                    % (rel(lib, install), tail))
        return "FAILED (%s)" % tail

    # How many packets landed, so the summary says something checkable rather
    # than just "done". The extractor prints one "crc32 ..." line per packet.
    out = (proc.stdout or b"").decode("utf-8", "replace")
    packets = sum(1 for line in out.splitlines() if "crc32" in line)
    return "%d packets, %s, from %s" % (
        packets, human(os.path.getsize(dst)), rel(lib, install))


def main(argv):
    args = parse_args(argv)
    t_start = time.time()

    install = find_install(args.celeste_dir)
    out_base = os.path.abspath(os.path.expanduser(args.out))
    out_root = os.path.join(out_base, "Celeste")

    if os.path.abspath(install) == os.path.abspath(out_root) or \
            out_base.startswith(os.path.abspath(install) + os.sep):
        raise Fail("--out would write inside the Celeste install (%s). "
                   "Refusing: this tool never modifies your game files."
                   % install)

    warn = []
    exe_path, exe_info, exe_note = pick_assembly(install, "Celeste.exe", args)
    fna_path, fna_info, fna_note = pick_assembly(install, "FNA.dll", args)
    checks = check_versions(exe_path, exe_info, fna_info, install, warn)

    print("celeste-vita packager")
    print("  install    %s" % install)
    print("  Celeste.exe %s  [%s]" % (rel(exe_path, install), exe_note))
    print("  FNA.dll     %s  [%s]" % (rel(fna_path, install), fna_note))
    for c in checks:
        print("    %s" % c)
    print("  output     %s" % out_root)
    print()

    jobs, skipped_top = build_plan(install, out_root, args)
    jobs.insert(0, Job("copy", exe_path, os.path.join(out_root, "Celeste.exe"),
                       os.path.getsize(exe_path)))
    jobs.insert(1, Job("copy", fna_path, os.path.join(out_root, "FNA.dll"),
                       os.path.getsize(fna_path)))

    for j in jobs:
        top = os.path.relpath(j.dst, out_root).split(os.sep)[0]
        if top != "Content" and any(top.startswith(pfx)
                                    for pfx in NEVER_COPY_PREFIXES):
            raise Fail("internal error: the plan would stage '%s', which is on "
                       "the never-copy list. Refusing." % top)

    n_atlas = sum(1 for j in jobs if j.kind == "atlas")
    n_copy = len(jobs) - n_atlas
    n_dup = sum(1 for j in jobs if j.dup_src)
    bytes_atlas_in = sum(j.src_size for j in jobs if j.kind == "atlas")
    # --keep-data stages the same .data both as a .cvtx and verbatim. Those input
    # bytes belong to bytes_atlas_in; adding them to bytes_copy_in as well made
    # every input total, and the plan line, count them twice.
    bytes_copy_in = sum(j.src_size for j in jobs
                        if j.kind == "copy" and not j.dup_src)
    bytes_dup_in = sum(j.src_size for j in jobs if j.dup_src)

    print("  plan: %d files to copy (%s), %d atlases to transcode (%s)"
          % (n_copy - n_dup, human(bytes_copy_in), n_atlas,
             human(bytes_atlas_in)))
    if n_dup:
        print("  --keep-data: %d of those .data files (%s) are ALSO staged "
              "verbatim beside their .cvtx; their input bytes are counted once, "
              "under 'transcode'" % (n_dup, human(bytes_dup_in)))
    if args.skip_atlas:
        print("  --skip-atlas: .data files are copied verbatim, NOT transcoded")
    if args.dry_run:
        print("\n  --dry-run: nothing written.")
        return 0

    atlasconv = None
    if n_atlas:
        atlasconv = build_atlasconv(args)
        print("  atlasconv  %s" % atlasconv)

    ensure_dir(out_root)

    jobs_n = args.jobs if args.jobs > 0 else min(os.cpu_count() or 2, 8)
    extra = []
    if args.hq:
        extra.append("--hq")
    if args.mips:
        extra.append("--mips")

    # An mtime comparison cannot see that the *encoder settings* changed, so
    # remember them. Flipping --hq or --mips, or rebuilding atlasconv, makes
    # every existing .cvtx stale even though it is newer than its .data.
    # Kept beside the staged Celeste/ directory, not inside it, so it never
    # gets copied to the memory card.
    stamp_path = os.path.join(out_base, ".atlasconv-stamp")
    stamp = ""
    if atlasconv:
        stamp = "%s\natlasconv-mtime %d\n" % (
            " ".join(extra) or "(default)", int(os.path.getmtime(atlasconv)))
    stale_settings = False
    if stamp:
        try:
            with open(stamp_path) as f:
                stale_settings = f.read() != stamp
        except OSError:
            stale_settings = os.path.isdir(os.path.join(out_root, "Content"))
        if stale_settings:
            print("  atlasconv settings or binary changed since the last run: "
                  "re-transcoding everything")

    todo = [j for j in jobs
            if needs_work(j, args.force or (stale_settings and j.kind == "atlas"))]
    reused = len(jobs) - len(todo)
    if reused:
        print("  %d outputs already up to date (use --force to redo)" % reused)

    done = [0]
    total = len(todo)
    t0 = time.time()
    # Only redraw a \r progress line on a terminal; piped or logged output gets
    # the summary instead of a thousand partial lines.
    progress = (not args.quiet) and sys.stderr.isatty()

    def work(job):
        try:
            if job.kind == "copy":
                run_copy(job)
            else:
                run_atlas(job, atlasconv, extra)
        except Exception as exc:  # noqa: BLE001 - record, keep going
            job.error = str(exc)
        done[0] += 1
        if progress and (done[0] % 10 == 0 or done[0] == total):
            pct = 100.0 * done[0] / total if total else 100.0
            sys.stderr.write("\r  [%3.0f%%] %d/%d  %.0fs  %s"
                             % (pct, done[0], total, time.time() - t0,
                                os.path.basename(job.dst)[:40].ljust(40)))
            sys.stderr.flush()

    if total:
        with ThreadPoolExecutor(max_workers=jobs_n) as pool:
            list(pool.map(work, todo))
        if progress:
            sys.stderr.write("\n")
        elif not args.quiet:
            print("  %d/%d done in %.0fs" % (done[0], total, time.time() - t0))

    if stamp and not [j for j in jobs if j.kind == "atlas" and j.error]:
        try:
            with open(stamp_path, "w") as f:
                f.write(stamp)
        except OSError as exc:
            # Failing to write the stamp costs the next run its resume: it will
            # re-transcode everything. That is the safe direction, but say so
            # rather than losing the optimisation silently.
            warn.append("could not write the encoder-settings stamp %s (%s), so "
                        "the next run will re-transcode every atlas"
                        % (stamp_path, exc))

    failures = [j for j in jobs if j.error]

    # Audio's one external input. Done after the banks are in place so it can be
    # written straight beside them.
    audio_note = stage_vorbis_setup(install, out_root, warn)

    # After the plain copies, so it overwrites the verbatim Portraits.xml that
    # the copy pass just staged. Order matters: the other way round ships the
    # stock file and every portrait draws at half size.
    portrait_note = stage_portrait_scale(install, out_root, warn)

    # And the origin, which lives in the .meta rather than the .xml. Both halves are
    # needed: size= alone fixes the scale and leaves every portrait drawn half its own
    # size up and to the left, because <Center /> centres on the .meta's realWidth.
    portrait_meta_note = stage_portrait_meta(install, out_root, warn)

    # After the atlases exist, since it packs their output.
    pak_note = stage_cvtx_pak(out_root, jobs, warn)


    # Leftovers from a previous run with different flags waste memory-card
    # space and, worse, let the stock .data decoder win a race the runtime hook
    # is supposed to settle. Point them out; do not delete anything.
    stale = []
    want = set(j.dst for j in jobs)
    content_out = os.path.join(out_root, "Content")
    for dp, _dn, fns in os.walk(content_out):
        for fn in fns:
            q = os.path.join(dp, fn)
            if q not in want and (fn.endswith(".cvtx") or fn.endswith(".data")):
                stale.append(q)
    if stale:
        stale_bytes = sum(os.path.getsize(q) for q in stale)
        warn.append("%d file(s) (%s) under %s are left over from an earlier run "
                    "with different options and are not part of this staging "
                    "set, e.g. %s. Nothing was deleted; remove them, or start "
                    "from an empty --out."
                    % (len(stale), human(stale_bytes), content_out,
                       rel(stale[0], out_root)))

    # Sizes: measure what is on disk now, including the reused outputs.
    for j in jobs:
        if not j.out_size:
            try:
                j.out_size = os.path.getsize(j.dst)
            except OSError:
                j.out_size = 0

    atlas_out = sum(j.out_size for j in jobs if j.kind == "atlas")
    copy_out = sum(j.out_size for j in jobs if j.kind == "copy")
    # data_rgba_size raises on a header it cannot trust. Count what is readable
    # and say out loud how much of the RAM figure is missing, rather than folding
    # an unreadable atlas in as 0 bytes.
    decoded_rgba_bytes = 0
    rgba_unreadable = []
    oversize = []
    for j in jobs:
        if j.kind != "atlas":
            continue
        try:
            w, h, _ = data_dims(j.src)
        except Fail as exc:
            rgba_unreadable.append(str(exc))
            continue
        decoded_rgba_bytes += w * h * 4
        # atlasconv warns about this too, but only on the runs it performs; doing
        # it here as well means a resumed run that skipped the transcode still
        # reports an atlas the unmodified game physically cannot load.
        if w * h > GAME_BUFFER_PX:
            oversize.append("%s is %dx%d = %d px"
                            % (rel(j.src, install), w, h, w * h))
    if rgba_unreadable:
        warn.append("the decoded-RGBA total below is a LOWER BOUND: %d atlas "
                    "header(s) could not be read, e.g. %s"
                    % (len(rgba_unreadable), rgba_unreadable[0]))
    if oversize:
        warn.append("%d atlas(es) exceed the %d-pixel (0x4000000-byte) buffer "
                    "the unmodified Celeste.exe allocates and it cannot load "
                    "them, e.g. %s. The .cvtx was still written."
                    % (len(oversize), GAME_BUFFER_PX, oversize[0]))

    # Round-trip evidence on the biggest atlases.
    verify_lines = []
    if args.verify_sample and n_atlas and atlasconv:
        big = sorted((j for j in jobs if j.kind == "atlas"),
                     key=lambda j: -j.src_size)[:args.verify_sample]
        for j in big:
            # No output path: atlasconv encodes into memory, decodes the blocks
            # back, compares against the exact .data pixels and writes nothing.
            p = subprocess.run([atlasconv, "--verify"] + extra + [j.src],
                               capture_output=True, text=True)
            out = p.stdout.rstrip()
            # The first line names the input path; the relative name is enough.
            out = "\n".join(("verify:" if i == 0 and ln.startswith("verify ")
                             else ln)
                            for i, ln in enumerate(out.splitlines()))
            verify_lines.append("%s\n%s" % (rel(j.src, install), out))

    # Structural validation of every container we just wrote, plus a
    # cross-check of each header against the .data it came from.
    cvtx_report = None
    if n_atlas and not args.no_check:
        checker = os.path.join(HERE, "atlasconv", "cvtxcheck.py")
        # Tell the checker which groups are deliberately stored at reduced
        # resolution, or it reports every one of them as a dimension mismatch
        # and the pass is red on every run that halves anything.
        check_cmd = [sys.executable, checker,
                     os.path.join(out_root, "Content"),
                     "--against", os.path.join(install, "Content")]
        for d in sorted(portrait_sprite_dirs(install)):
            check_cmd += ["--halved", "%s%s/:1" % (PORTRAIT_ATLAS_ROOT, d)]
        for m in sorted(MESH_TEXTURES):
            check_cmd += ["--halved", "%s.cvtx:1" % m]
        check_cmd.append("--quiet")
        p = subprocess.run(check_cmd, capture_output=True, text=True)
        cvtx_report = (p.stdout + p.stderr).rstrip()
        if p.returncode != 0:
            failures.append(Job("check", checker, checker, 0))
            failures[-1].error = "cvtxcheck reported problems (see above)"

    notes = []
    vpk = None
    if args.vpk:
        vpk = make_vpk(args, out_base, notes)

    # ---------------------------------------------------------------- report
    print()
    print("=" * 72)
    print("packaged in %.0fs" % (time.time() - t_start))
    print()
    dup_out = sum(j.out_size for j in jobs if j.dup_src)
    print("  copied      %6d files   %10s -> %10s"
          % (n_copy - n_dup, human(bytes_copy_in), human(copy_out - dup_out)))
    if n_atlas:
        ratio = (float(bytes_atlas_in) / atlas_out) if atlas_out else 0.0
        print("  transcoded  %6d atlases %10s -> %10s  (%.2fx vs .data,"
              " %s%s once decoded to RGBA)"
              % (n_atlas, human(bytes_atlas_in), human(atlas_out), ratio,
                 ">= " if rgba_unreadable else "",
                 human(decoded_rgba_bytes)))
    if n_dup:
        print("  kept .data  %6d files   %10s -> %10s  (--keep-data; input "
              "bytes already counted above)"
              % (n_dup, human(bytes_dup_in), human(dup_out)))
    print("  total in                   %10s  (each source byte counted once)"
          % human(bytes_copy_in + bytes_atlas_in))
    print("  total out                  %10s" % human(copy_out + atlas_out))
    print("  left behind %6d files at the top level of the install "
          "(BCL, Everest, MonoMod, Steamworks, FNA3D/SDL2/FMOD natives)"
          % len(skipped_top))
    print()

    if verify_lines:
        print("  round-trip error on the largest atlases (decoded back from")
        print("  the stored blocks and compared to the exact .data pixels):")
        for v in verify_lines:
            for line in v.splitlines():
                print("    %s" % line)
        print()

    if cvtx_report:
        for line in cvtx_report.splitlines():
            print("  %s" % line)
        print()

    atlas_warned = [j for j in jobs if j.warning]
    if atlas_warned:
        print("  %d atlas(es) transcoded WITH WARNINGS from atlasconv:"
              % len(atlas_warned))
        for j in atlas_warned[:20]:
            for line in j.warning.splitlines():
                print("    %s: %s" % (rel(j.src, install), line))
        if len(atlas_warned) > 20:
            print("    ... and %d more" % (len(atlas_warned) - 20))
        print()

    if failures:
        print("  %d FAILURES:" % len(failures))
        for j in failures[:20]:
            print("    %s: %s" % (rel(j.src, install), j.error))
        if len(failures) > 20:
            print("    ... and %d more" % (len(failures) - 20))
        print()

    for w in warn:
        print("  warning: %s" % w)
    for n in notes:
        print("  note: %s" % n)
    if warn or notes:
        print()

    print("  next: copy the staged directory to the Vita's memory card so that")
    print("        %s/" % out_root)
    print("  audio: %s" % audio_note)
    if portrait_note:
        print("  art:   %s" % portrait_note)
    if portrait_meta_note:
        print("  art:   %s" % portrait_meta_note)
    if pak_note:
        print("  pack:  %s" % pak_note)
    print()
    print("        lands at")
    print("        ux0:data/Celeste/")
    print("        i.e. ux0:data/Celeste/Celeste.exe, ux0:data/Celeste/Content/...")
    print()
    if vpk:
        print("  VPK:  %s   (install with VitaShell)" % vpk)
    elif args.vpk:
        print("  VPK:  not built, see the note above")
    else:
        print("  VPK:  eboot.bin and the BCL ship inside the VPK, which this")
        print("        tool does not build unless you pass --vpk.")
    if not args.keep_data and n_atlas:
        print()
        print("  IMPORTANT: atlases are staged as Content/**/*.cvtx, not .data.")
        print("        Monocle.VirtualTexture asks the filesystem for "
              "'<name>.data'")
        print("        and decodes it itself, so the port's runtime MUST "
              "intercept")
        print("        that load and take the .cvtx instead. See "
              "docs/packaging.md")
        print("        ('Runtime contract'). Use --keep-data if you need the")
        print("        originals on device as well.")

    return 1 if failures else 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except Fail as exc:
        sys.stderr.write("package.py: %s\n" % exc)
        sys.exit(2)
    except KeyboardInterrupt:
        sys.stderr.write("\npackage.py: interrupted\n")
        sys.exit(130)
