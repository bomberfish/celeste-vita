#!/usr/bin/env python3
"""
verify_corpus.py -- prove atlasconv's .data decoder matches Celeste's own.

For every ``*.data`` under a Content directory this decodes the file twice:

  1. with refdecode.py, a literal transliteration of the CIL of
     Monocle.VirtualTexture::Reload from the user's Celeste.exe, and
  2. with ``atlasconv --digest``, the fast C decoder that the packager uses,

then compares the CRC-32 + Adler-32 digest of the two RGBA buffers.  A single
mismatched byte anywhere in the corpus changes the digest, so a clean run is
real evidence that the C decoder is behaviourally identical to the game's.

It reads the caller's own game files and writes nothing but its own report.

usage: verify_corpus.py <atlasconv-binary> <Content-dir> [--limit N] [--quiet]
exit status: 0 all match, 1 at least one mismatch or failure
"""

import os
import subprocess
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import refdecode  # noqa: E402

def digest(buf):
    """Must match atlasconv --digest: CRC-32 then Adler-32, both zlib's."""
    return "%08x%08x" % (zlib.crc32(buf) & 0xFFFFFFFF,
                         zlib.adler32(buf) & 0xFFFFFFFF)


def main(argv):
    if "-h" in argv[1:] or "--help" in argv[1:]:
        sys.stdout.write(__doc__)
        return 0
    # Both "--limit=N" and "--limit N" work. The space-separated form used to be
    # accepted by the usage string and silently ignored by the parser -- limit
    # stayed None and the whole corpus ran -- so this walks argv in order instead
    # of filtering it.
    args = []
    quiet = False
    limit = None
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--quiet":
            quiet = True
        elif a.startswith("--limit="):
            limit = int(a.split("=", 1)[1])
        elif a == "--limit":
            if i + 1 >= len(argv):
                sys.stderr.write("--limit needs a count\n")
                return 1
            i += 1
            limit = int(argv[i])
        elif a.startswith("-"):
            sys.stderr.write("unknown option %s\n\n" % a)
            sys.stderr.write(__doc__)
            return 1
        else:
            args.append(a)
        i += 1
    if len(args) != 2:
        sys.stderr.write(__doc__)
        return 1
    if limit is not None and limit <= 0:
        sys.stderr.write("--limit must be positive\n")
        return 1
    binary, content = args[0], args[1]

    files = []
    for dp, _dn, fn in os.walk(content):
        for f in sorted(fn):
            if f.endswith(".data"):
                files.append(os.path.join(dp, f))
    files.sort()
    if limit is not None:
        files = files[:limit]
    if not files:
        sys.stderr.write("no .data files under %s\n" % content)
        return 1

    ok = bad = 0
    failures = []
    t0 = time.time()
    total_px = 0
    for i, path in enumerate(files, 1):
        try:
            w, h, has_alpha, rgba = refdecode.decode(path)
        except Exception as exc:  # noqa: BLE001 - report, do not mask
            failures.append("%s: oracle failed: %s" % (path, exc))
            bad += 1
            continue
        want = "%s %dx%d hasAlpha=%d %d" % (
            digest(rgba), w, h, int(has_alpha), len(rgba),
        )
        try:
            got = subprocess.run(
                [binary, "--digest", path],
                check=True, capture_output=True, text=True,
            ).stdout.strip()
        except subprocess.CalledProcessError as exc:
            failures.append("%s: atlasconv failed: %s" % (path, exc.stderr.strip()))
            bad += 1
            continue
        if got == want:
            ok += 1
        else:
            bad += 1
            failures.append("%s:\n  oracle   %s\n  atlasconv %s" % (path, want, got))
        total_px += w * h
        if not quiet and (i % 50 == 0 or i == len(files)):
            sys.stderr.write(
                "\r  %d/%d  ok=%d bad=%d  %.1f Mpx  %.0fs"
                % (i, len(files), ok, bad, total_px / 1048576.0, time.time() - t0)
            )
            sys.stderr.flush()
    if not quiet:
        sys.stderr.write("\n")

    print("verify_corpus: %d files, %d match, %d mismatch (%.1f Mpx, %.0fs)"
          % (len(files), ok, bad, total_px / 1048576.0, time.time() - t0))
    for f in failures[:20]:
        print("  FAIL " + f)
    if len(failures) > 20:
        print("  ... and %d more" % (len(failures) - 20))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
