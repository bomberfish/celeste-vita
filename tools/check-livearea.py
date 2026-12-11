#!/usr/bin/env python3
"""Refuse to build a VPK whose LiveArea images the Vita installer will reject.

WHY THIS EXISTS. The installer rejects non-palette LiveArea PNGs with
0x8010113D, an error that names nothing about the format, and the images look
correct everywhere else -- they open fine, they are the right pixel size, they
are 8 bits per channel. A first attempt here shipped RGBA PNGs from macOS `sips`
(which cannot produce indexed PNGs at all) and every install failed.

A wrong file is therefore indistinguishable from a right one by eye, which is
exactly the case that wants a mechanical check rather than care.

Run by src/launcher/CMakeLists.txt before packaging.
"""
import struct
import sys
import os

WANT = {
    "icon0.png": (128, 128),
    os.path.join("livearea", "contents", "bg.png"): (840, 500),
    os.path.join("livearea", "contents", "startup.png"): (280, 158),
}
COLORTYPE = {0: "grayscale", 2: "RGB", 3: "indexed", 4: "gray+alpha", 6: "RGBA"}


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else "assets/sce_sys"
    bad = 0
    seen = 0

    for rel, (ew, eh) in sorted(WANT.items()):
        path = os.path.join(root, rel)
        if not os.path.isfile(path):
            # Absent is allowed: the system draws a default bubble. Only a
            # present-but-wrong file breaks the install.
            print("livearea: %s absent (system default will be used)" % rel)
            continue
        seen += 1
        with open(path, "rb") as f:
            head = f.read(33)
        if head[:8] != b"\x89PNG\r\n\x1a\n":
            print("livearea: %s is not a PNG" % rel)
            bad += 1
            continue
        w, h, depth, ctype = struct.unpack_from(">IIBB", head, 16)
        problems = []
        if ctype != 3:
            problems.append("colortype %d (%s), need 3 (indexed) -- the "
                            "installer will fail with 0x8010113D"
                            % (ctype, COLORTYPE.get(ctype, "?")))
        if depth > 8:
            problems.append("bit depth %d, need 8 or less" % depth)
        if (w, h) != (ew, eh):
            problems.append("%dx%d, expected %dx%d" % (w, h, ew, eh))
        if problems:
            bad += 1
            print("livearea: %s: %s" % (rel, "; ".join(problems)))

    if bad:
        print("livearea: %d file(s) would be rejected by the installer. See "
              "assets/sce_sys/README.md for the exact conversion." % bad)
        return 1
    print("livearea: %d image(s) OK (indexed PNG, expected sizes)" % seen)
    return 0


sys.exit(main())
