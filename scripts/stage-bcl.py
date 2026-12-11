#!/usr/bin/env python3
"""Stage the Mono BCL that ships inside the VPK.

Why the port carries its own BCL instead of using the one in the player's game
folder: Mono refuses to start if the runtime and mscorlib disagree on
MONO_CORLIB_VERSION, and whatever Mono build a given Celeste install happens to
carry is outside our control. Mono's class libraries are MIT licensed, so
shipping a known-good set is both legal and far more predictable.

This script therefore does three things:

  1. Finds a Mono 4.5-profile BCL on this machine.
  2. Checks its corlib version GUID against the Mono we build the runtime from,
     and refuses to stage a mismatched pair -- that mismatch is a confusing
     runtime abort on device, and a trivial check here.
  3. Copies the transitive closure of what Celeste actually references, rather
     than the whole ~200-assembly profile.

Usage:
    scripts/stage-bcl.py [--mono-prefix DIR] [--out dist/bcl]
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys

# Celeste.exe references exactly these, and FNA.dll adds nothing new.
# Everything else staged is pulled in transitively.
ROOTS = ["mscorlib", "System", "System.Core", "System.Xml"]

CANDIDATE_PREFIXES = [
    "/Library/Frameworks/Mono.framework/Versions/Current",
    "/usr/lib/mono",
    "/usr/local/lib/mono",
    "/opt/homebrew/lib/mono",
]

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def find_profile(prefix: str | None) -> str:
    """Returns the directory holding the 4.5 profile assemblies."""
    candidates = []
    if prefix:
        candidates += [os.path.join(prefix, "lib", "mono", "4.5"),
                       os.path.join(prefix, "4.5"), prefix]
    else:
        for p in CANDIDATE_PREFIXES:
            candidates += [os.path.join(p, "lib", "mono", "4.5"),
                           os.path.join(p, "4.5")]
    for c in candidates:
        if os.path.exists(os.path.join(c, "mscorlib.dll")):
            return c
    sys.exit(
        "error: could not find a Mono 4.5 profile BCL.\n"
        "Install Mono, or pass --mono-prefix pointing at a Mono installation."
    )


def corlib_guid_from_assembly(path: str) -> str | None:
    """Reads the MONO_CORLIB_VERSION GUID out of mscorlib.

    Mono stores it as the const string System.Environment.mono_corlib_version,
    which lands in the metadata user-string heap as UTF-16LE.
    """
    with open(path, "rb") as handle:
        text = handle.read().decode("utf-16-le", errors="ignore")
    guids = re.findall(
        r"[0-9A-F]{8}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{4}-[0-9A-F]{12}", text
    )
    # Filter out the well-known COM interface GUIDs that also appear in mscorlib.
    guids = [g for g in guids if not g.endswith("C000-000000000046")]
    return guids[0] if guids else None


def corlib_guid_from_runtime_source() -> str | None:
    configure = os.path.join(REPO, "ext", "mono", "configure.ac")
    if not os.path.exists(configure):
        return None
    with open(configure, encoding="utf-8", errors="replace") as handle:
        for line in handle:
            if line.startswith("MONO_CORLIB_VERSION="):
                return line.split("=", 1)[1].strip()
    return None


def assembly_refs(path: str) -> list[str]:
    try:
        out = subprocess.run(
            ["monodis", "--assemblyref", path],
            capture_output=True, text=True, timeout=120,
        ).stdout
    except FileNotFoundError:
        sys.exit("error: monodis not found; it ships with Mono and is needed to "
                 "compute the assembly closure.")
    except subprocess.TimeoutExpired:
        return []
    return re.findall(r"Name=([A-Za-z0-9_.]+)", out)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--mono-prefix", default=os.environ.get("MONO_PREFIX"))
    parser.add_argument("--out", default=os.path.join(REPO, "dist", "bcl"))
    parser.add_argument("--force", action="store_true",
                        help="stage even if the corlib version does not match")
    args = parser.parse_args()

    profile = find_profile(args.mono_prefix)
    print(f"BCL source:      {profile}")

    bcl_guid = corlib_guid_from_assembly(os.path.join(profile, "mscorlib.dll"))
    src_guid = corlib_guid_from_runtime_source()
    print(f"BCL corlib GUID: {bcl_guid}")
    print(f"runtime expects: {src_guid or '(ext/mono not fetched yet)'}")

    if src_guid and bcl_guid and src_guid != bcl_guid:
        message = (
            "\nerror: corlib version mismatch.\n"
            f"  This BCL reports  {bcl_guid}\n"
            f"  The runtime wants {src_guid}\n"
            "Mono aborts at startup on a mismatch. Install a Mono whose version\n"
            "matches ext/mono (currently the 6.12 series), or re-pin ext/mono."
        )
        if not args.force:
            sys.exit(message)
        print(message + "\n(--force given, staging anyway)")

    # Transitive closure.
    pending, seen, staged = list(ROOTS), set(), []
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        path = os.path.join(profile, name + ".dll")
        if not os.path.exists(path):
            print(f"  note: {name}.dll is not in this profile, skipping")
            continue
        staged.append((name, path))
        pending.extend(r for r in assembly_refs(path) if r not in seen)

    os.makedirs(args.out, exist_ok=True)
    total = 0
    for name, path in sorted(staged):
        shutil.copy2(path, os.path.join(args.out, name + ".dll"))
        size = os.path.getsize(path)
        total += size
        print(f"  {name + '.dll':32} {size / 1024 / 1024:6.2f} MB")

    # machine.config is consulted by System.Configuration during startup.
    for config in ("machine.config", "web.config"):
        candidate = os.path.join(os.path.dirname(profile), "4.5", config)
        if os.path.exists(candidate):
            shutil.copy2(candidate, os.path.join(args.out, config))

    print(f"\nstaged {len(staged)} assemblies, {total / 1024 / 1024:.2f} MB -> {args.out}")
    print("These ship inside the VPK as app0:mono/4.5/, not in the player's data "
          "directory.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
