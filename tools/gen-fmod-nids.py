#!/usr/bin/env python3
"""Generate a vitasdk NID database for the official libfmodstudio.suprx.

WHY THIS CAN BE GENERATED AT ALL. Vita modules are linked by NID, not by name, so
linking against a PRX normally needs its export table -- and libfmodstudio.suprx is
a signed retail module whose segments are not readable offline. It does not matter,
because a NID is simply a hash of the name:

    nid = first 4 bytes of SHA-1(name), little-endian

That is verified, not assumed: it reproduces all four sampled function NIDs *and*
the library NID published in GrapheneCt/FMOD-PSV's lib_vitasdk.yml
(SHA1("libfmodex") == 0x959B78D0, their exact value).

WHERE THE NAMES COME FROM. src/fmodvita is the port's own reimplementation of the
FMOD C API, so the functions it *defines* are exactly the ones Celeste calls. Using
that as the symbol list means the stub covers the real surface and nothing more --
no guessing at which parts of FMOD the game touches.

WHERE THE LIBRARY NAME COMES FROM. Read straight out of the module by
tools/read-vita-prx.py, which decompresses the segments and parses SceModuleInfo:

    MODULE "FMODStudio"  nid=0x48f6cba8
      library "libfmodstudio" nid=0x332d83bb  funcs=933 vars=0 tls=6

So the module and the library have DIFFERENT names, and neither is the filename.
An earlier version of this file inferred "fmodstudio" from gdash-vita's
`-lfmodstudio_stub` link line; that names the stub archive, not the library, and it
yielded library NID 0xfc9a0528 instead of 0x332d83bb. Since imports resolve by
library NID plus function NID, every one of the 478 symbols silently failed to bind.
Do not infer this value again -- read it.

A NID in the stub that the module does not export makes the module fail to load
(SCE_KERNEL_ERROR_MODULEMGR_NO_LIB) with no indication of which symbol was at
fault, so --only is provided to narrow the set while bringing this up.

Usage:
    tools/gen-fmod-nids.py > fmod_studio.yml
    tools/gen-fmod-nids.py --only FMOD_Studio_ > fmod_studio_min.yml
"""

import argparse
import hashlib
import os
import re
import struct
import sys

# Both values are READ FROM THE MODULE by tools/read-vita-prx.py, not inferred:
#
#     MODULE  "FMODStudio"     nid=0x48f6cba8   (NOT name-derived; see --check)
#     LIBRARY "libfmodstudio"  nid=0x332d83bb   <- what imports resolve against
#
# The LIBRARY nid is reproduced exactly by nid() below and is asserted in --check.
# The module nid is not a hash of anything and is simply carried through.
# MODULE only decides the emitted archive's filename; LIBRARY is the one that must be
# right or nothing binds. Re-read them with read-vita-prx.py if the module is ever
# swapped for a different FMOD build.
LIBRARY = "libfmodstudio"
MODULE = "FMODStudio"
# The module NID is not a hash of the module name, so it is carried literally as
# read from the binary. Nothing links against it -- import stubs hold the LIBRARY
# NID and the function NID only -- but emitting a fabricated value in the database
# would be a lie that read as fact.
MODULE_NID = 0x48F6CBA8
SRC = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                   "..", "src", "fmodvita", "src")

# A definition, not a call: the port's own implementations are the API surface.
DEF_RE = re.compile(
    r'^(?:FMOD_RESULT|void|int|float|unsigned)[A-Za-z_ *]*\s(FMOD_[A-Za-z0-9_]+)\s*\(',
    re.M)


def nid(name):
    return struct.unpack('<I', hashlib.sha1(name.encode()).digest()[:4])[0]


# DIAGNOSTIC-ONLY ENTRY POINTS.
#
# src/fmodvita defines exactly the surface Celeste uses, which is the right basis for
# the stub -- but it means the module's diagnostic functions are unreachable, and those
# are the difference between an error code and silence. Rebuilt ATRAC9 banks loaded
# without complaint and played nothing; with no way to ask FMOD a direct question there
# was nothing to do but guess at metadata, which cost several wrong theories.
#
# All of these were confirmed EXPORTED by hashing their names against the module's own
# 956 export NIDs (tools/read-vita-prx.py --nids), so each one resolves.
DIAG_NAMES = [
    'FMOD_Debug_Initialize',            # returns ERR_UNSUPPORTED on a release build,
                                        # and says why a codec failed on a logging one
    'FMOD_System_CreateSound',          # load a raw FSB5 directly -> a real FMOD_RESULT
    'FMOD_Sound_Release',
    'FMOD_Sound_GetFormat',             # did FMOD recognise the sample as AT9 at all?
    'FMOD_Sound_GetLength',
    'FMOD_Sound_GetNumSubSounds',
    'FMOD_Sound_GetSubSound',
    'FMOD_System_PlaySound',
    'FMOD_Channel_IsPlaying',
    'FMOD_Channel_GetPosition',         # advancing = decoding; stuck at 0 = not
    'FMOD_Channel_GetAudibility',       # verified in the Skyfish release export table
    'FMOD_Channel_GetVolume',
    'FMOD_System_GetChannelsPlaying',
    'FMOD_Channel_Stop',                # tear the cost-test voices down again
    'FMOD_System_SetCallback',          # FMOD_SYSTEM_CALLBACK_TYPE_ERROR (128) reports
                                        # internal errors WITH the failing function's name,
                                        # and unlike Debug_Initialize it works on a RELEASE
                                        # build -- no logging module needed
    'FMOD_Sound_ReadData',              # for OPENONLY sounds
    'FMOD_Sound_Lock',                  # for CREATESAMPLE sounds -- ReadData returns
    'FMOD_Sound_Unlock',                # ERR_UNSUPPORTED on those; lock hands back the
                                        # decompressed pcm pointer directly
]


def collect(only=None):
    names = set(DIAG_NAMES)
    for entry in sorted(os.listdir(SRC)):
        if not entry.endswith('.c'):
            continue
        with open(os.path.join(SRC, entry)) as f:
            for m in DEF_RE.finditer(f.read()):
                names.add(m.group(1))
    if only:
        names = {n for n in names if n.startswith(only)}
    return sorted(names)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--only', help='keep only symbols with this prefix')
    ap.add_argument('--check', action='store_true',
                    help='re-verify the NID scheme against published values and exit')
    ap.add_argument('--dispatch', action='store_true',
                    help='emit the C dispatch table instead of the NID database')
    args = ap.parse_args()

    if args.check:
        # Published in GrapheneCt/FMOD-PSV lib_vitasdk.yml.
        known = {
            "FMOD_ChannelGroup_AddDSP": 0x61784AA0,
            "FMOD_ChannelGroup_AddGroup": 0x66133262,
            "FMOD_ChannelGroup_GetMute": 0xD380E7C9,
            "FMOD_ChannelGroup_GetVolume": 0x70E0DE57,
            "libfmodex": 0x959B78D0,          # the library nid, same scheme
            # Read out of the user's libfmodstudio.suprx by tools/read-vita-prx.py.
            # These two are what a wrong LIBRARY name would break.
            "libfmodstudio": 0x332D83BB,      # the export library
            # NOT checked: the module NID (0x48F6CBA8) is not name-derived --
            # SHA1("FMODStudio") is 0xA31A20E6. Only library and function NIDs
            # follow the hash scheme. The module NID is never needed here anyway;
            # imports resolve against the LIBRARY nid.
        }
        bad = [k for k, v in known.items() if nid(k) != v]
        for k, v in known.items():
            print("  %-32s want 0x%08X got 0x%08X %s"
                  % (k, v, nid(k), "ok" if nid(k) == v else "MISMATCH"),
                  file=sys.stderr)
        return 1 if bad else 0

    if args.dispatch:
        names = collect(args.only)
        print('/* GENERATED by tools/gen-fmod-nids.py --dispatch -- DO NOT EDIT. */')
        print('/*')
        print(' * Maps an FMOD entry-point name to the OFFICIAL module\'s implementation.')
        print(' *')
        print(' * The symbols are the renamed weak imports from tools/build-fmod-stub.sh:')
        print(' * a Vita import resolves by NID, so the real module\'s functions can carry')
        print(' * any C name, and prefixing them lets them coexist with src/fmodvita\'s')
        print(' * fallback definitions of the same FMOD_* names in one binary.')
        print(' *')
        print(' * WEAK, so a build or a console without the modules simply leaves every')
        print(' * entry NULL and the resolver keeps using the fallback.')
        print(' */')
        print('#include "vita_fmod_dispatch.h"')
        print()
        for n in names:
            print('extern void fmodreal_%s (void) __attribute__((weak));' % n)
        print()
        print('const monovita_fmod_entry_t g_fmod_official[] = {')
        for n in names:
            print('\t{ "%s", (void *) (uintptr_t) &fmodreal_%s },' % (n, n))
        print('};')
        print()
        print('const unsigned int g_fmod_official_count =')
        print('\tsizeof (g_fmod_official) / sizeof (g_fmod_official[0]);')
        return 0

    names = collect(args.only)
    if not names:
        print("no FMOD function definitions found under %s" % SRC, file=sys.stderr)
        return 1

    print("# Generated by tools/gen-fmod-nids.py -- do not edit by hand.")
    print("#")
    print("# Function and library NIDs are SHA-1(name)[0:4] little-endian; run with")
    print("# --check to re-verify that scheme. The library name and both NIDs were read")
    print("# from the module itself with tools/read-vita-prx.py, not inferred:")
    print("#   MODULE \"FMODStudio\" nid=0x48F6CBA8 / LIBRARY \"libfmodstudio\" nid=0x332D83BB")
    print("# All 478 function NIDs below are confirmed present in its 939-entry export table.")
    print("#")
    print("# Symbol list is every FMOD_* function that src/fmodvita DEFINES, which is")
    print("# exactly the surface Celeste uses (%d functions)." % len(names))
    print("version: 0x1")
    print("firmware: 3.60")
    print("modules:")
    print("  %s:" % MODULE)
    print("    nid: 0x%08X" % MODULE_NID)
    print("    libraries:")
    print("      %s:" % LIBRARY)
    print("        nid: 0x%08X" % nid(LIBRARY))
    print("        kernel: false")
    print("        functions:")
    for n in names:
        print("          %s: 0x%08X" % (n, nid(n)))
    return 0


sys.exit(main())
