#!/usr/bin/env python3
"""Rebuild a bank's FSB5 using codec bytes taken from an FSB that FMOD's fsbank produced.

WHY GO THROUGH FMOD'S ENCODER. Two hand-rolled codecs in this tree went wrong in ways that
took a long time to see: the ATRAC9 config was read four bytes early, and the IMA block
format needed two corrections before FMOD's decoder agreed with it -- while every FMOD
return code said success throughout. fsbank is the encoder FMOD ships, so its output is
correct by construction.

WHY NOT JUST SHIP FSBANK'S FSB DIRECTLY. The bank's metadata was authored against ITS FSB:
sample order, names, frame counts, and the GUID in the FSB5 header. fsbank writes its own
name table, its own GUID and pads frame counts to its codec's frame size. So only the
per-sample DATA is taken, and it is placed into the original FSB's structure -- keeping the
declared frame counts (so FMOD stops at the authored length rather than in the padding) and
the four length fields the bank records.

  fsb5-build-from-fsb.py <original.bank> <fsbank-output.fsb> <mode> <out.bank>
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fsb5rt
import bankstream


def replace_samples(destination, encoded):
    if len(encoded.samples) != len(destination.samples):
        raise ValueError("sample count mismatch")

    for original, replacement in zip(destination.samples, encoded.samples):
        if original.channels != replacement.channels or original.freq_idx != replacement.freq_idx:
            raise ValueError("sample channel count or rate changed")
        if replacement.frames < original.frames:
            raise ValueError("encoded sample is shorter than the authored length")

        original.data = replacement.data
        # Loop points and peak levels belong to the authored sample. Replace only
        # codec setup; fsbank's DONTLOOP output deliberately has no loop chunk.
        retained = [(kind, data) for kind, data in original.chunks if kind not in (9, 11)]
        retained_types = {kind for kind, _ in retained}
        original.chunks = retained + [
            chunk for chunk in replacement.chunks if chunk[0] not in retained_types
        ]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bank")
    ap.add_argument("srcfsb", help="FSB built by tools/fsbankenc from the same samples, in order")
    ap.add_argument("mode", type=int, help="FSB5 mode to declare (16 = FADPCM)")
    ap.add_argument("out")
    ap.add_argument("--stream-large-music", action="store_true",
                    help="stream FADPCM music waves larger than 2 MiB")
    a = ap.parse_args()

    bank = open(a.bank, "rb").read()
    off = bank.find(b"FSB5")
    if off < 0:
        print("no FSB5 in %s" % a.bank, file=sys.stderr)
        return 1
    n, shs, nts, ds = struct.unpack_from("<IIII", bank, off + 8)
    old_len = 60 + shs + nts + ds
    dst = fsb5rt.parse(bank[off:off + old_len])
    src = fsb5rt.parse(open(a.srcfsb, "rb").read())

    if len(src.samples) != len(dst.samples):
        print("sample count mismatch: bank has %d, fsbank output has %d"
              % (len(dst.samples), len(src.samples)), file=sys.stderr)
        return 1

    try:
        replace_samples(dst, src)
    except ValueError as error:
        print(str(error) + "; refusing", file=sys.stderr)
        return 1

    dst.mode = a.mode
    fsb = fsb5rt.emit(dst)
    out, fixed = fsb5rt.splice_into_bank(bank, fsb)
    if a.stream_large_music:
        if a.mode != 16:
            raise ValueError("Large-music streaming policy requires FADPCM")
        out, changes = bankstream.stream_large_music(out, dst.samples)
        print("  marked %d large music waves for streaming" % len(changes))
    open(a.out, "wb").write(out)
    print("  %s: mode %d, %d samples, FSB %d -> %d; %s"
          % (os.path.basename(a.out), a.mode, n, old_len, len(fsb),
             "; ".join("%s %d->%d" % t for t in fixed)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
