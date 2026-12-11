#!/usr/bin/env python3
"""Rebuild a bank's FSB5 as IMA ADPCM (FSB5 mode 7).

Mode 7 is confirmed accepted by this Vita libfmodstudio build, unlike mode 13 (AT9).
IMA needs no codec config chunk at all -- no equivalent of ATRAC9's chunk 9 -- so the
only per-sample metadata is the packed header FMOD already has.

Any Vorbis setup chunk from the source is dropped: a chunk describing a codec the sample
no longer uses is exactly the shape of bug that produced silent success before.
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fsb5rt

MODE_IMAADPCM = 7
CHUNK_CHANNELS = 1
CHUNK_FREQUENCY = 2


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bank")
    ap.add_argument("imadir", help="directory of NNNN.ima")
    ap.add_argument("out")
    a = ap.parse_args()

    bank = open(a.bank, "rb").read()
    off = bank.find(b"FSB5")
    if off < 0:
        print("no FSB5 in %s" % a.bank, file=sys.stderr)
        return 1
    n, shs, nts, ds = struct.unpack_from("<IIII", bank, off + 8)
    old_len = 60 + shs + nts + ds
    f = fsb5rt.parse(bank[off:off + old_len])

    missing = 0
    for i, s in enumerate(f.samples):
        p = os.path.join(a.imadir, "%04d.ima" % i)
        if not os.path.exists(p):
            missing += 1
            continue
        s.data = open(p, "rb").read()
        s.chunks = [(t, b) for (t, b) in s.chunks
                    if t in (CHUNK_CHANNELS, CHUNK_FREQUENCY)]
        # s.frames stays as the source declared it: IMA is sample-accurate, so the
        # authored length is still exactly right (no encoder delay to account for).

    if missing:
        print("refusing to build %s with %d missing sample(s)"
              % (os.path.basename(a.out), missing), file=sys.stderr)
        return 1

    f.mode = MODE_IMAADPCM
    fsb = fsb5rt.emit(f)

    # splice_into_bank fixes EVERY chunk enclosing the FSB, not just RIFF/LIST. This code
    # used to patch sizes itself and missed the `SND ` chunk the FSB actually lives in;
    # shrinking codecs left an oversized declaration FMOD tolerated, but IMA grew and the
    # game died with ERR_FILE_BAD before the title screen. See fsb5rt.splice_into_bank.
    out, fixed = fsb5rt.splice_into_bank(bank, fsb)
    open(a.out, "wb").write(out)
    print("  %s: mode %d, %d samples, FSB %d -> %d bytes; %s"
          % (os.path.basename(a.out), MODE_IMAADPCM, n, old_len, len(fsb),
             ", ".join("%s %d->%d" % t for t in fixed)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
