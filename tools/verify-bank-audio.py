#!/usr/bin/env python3
"""Check a built ATRAC9 bank for the metadata faults that make samples silent.

STRUCTURAL, NOT ACOUSTIC, AND HERE IS WHY. The first version of this decoded each sample
back and measured its peak. That needs a hand-built .at9 container, and mine was wrong --
byteRate must be bitrate/8 and one fmt-extension field must be 4, neither of which I got
right -- so it reported 11 of 11 samples as broken in a bank that demonstrably plays. A
verifier with false positives is worse than none: it would have hidden the real signal.

The bug this is actually guarding against is metadata, so metadata is what it checks:

  * every sample carries an 8-byte ATRAC9 setup chunk: superframe size, then FE config --
    without a VALID config it cannot decode, and a wrong-but-right-sized config
    is silent with no error at any layer
  * the current conversion pipeline's 3072-frame padding policy is preserved.
    This is an encoder policy check, not proof that FMOD rejects shorter streams;
    the older silence diagnosis was confounded by unsupported compressed samples.
  * data is non-empty and its size is in the right ballpark for the declared duration, so
    a truncated or mismatched payload shows up

  verify-bank-audio.py <built.bank> <original.bank>
"""
import argparse, os, random, struct, subprocess, sys, tempfile
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fsb5rt
from atrac9 import validate_fsb_setup

def slice_fsb(path):
    d = open(path, "rb").read()
    i = d.find(b"FSB5")
    if i < 0:
        raise SystemExit("%s has no FSB5" % path)
    n, shs, nts, ds = struct.unpack_from("<IIII", d, i + 8)
    return fsb5rt.parse(d[i:i + 60 + shs + nts + ds])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("built")
    ap.add_argument("original")
    ap.add_argument("--all", action="store_true")
    ap.add_argument("--control", type=int, default=8)
    a = ap.parse_args()

    new = slice_fsb(a.built)
    old = slice_fsb(a.original)
    if len(new.samples) != len(old.samples):
        raise SystemExit("sample counts differ: %d vs %d" % (len(new.samples), len(old.samples)))

    bad = 0
    for i, s in enumerate(new.samples):
        name = s.name.decode("utf-8", "replace") if s.name else "(unnamed)"
        rate = fsb5rt.FREQ[s.freq_idx] or 48000
        why = None
        configs = [data for typ, data in s.chunks if typ == 9]
        if len(configs) != 1:
            why = "expected exactly one ATRAC9 chunk 9"
        else:
            try:
                validate_fsb_setup(configs[0])
            except ValueError as exc:
                why = str(exc)
        if why is not None:
            pass
        elif s.frames < 3072:
            why = ("declares %d frames, below at9tool's 3072 minimum -- this is the fault "
                   "required by the current encoder-padding policy" % s.frames)
        elif not s.data:
            why = "no audio data"
        else:
            # Rough sanity: bytes should be within an order of magnitude of what the
            # declared duration needs at ATRAC9's lowest and highest rates.
            secs = s.frames / float(rate)
            lo = secs * 36000 / 8 * 0.5
            hi = secs * 320000 / 8 * 2 + 4096
            if not (lo <= len(s.data) <= hi):
                why = ("%d bytes for %.3fs is outside the plausible range %d..%d"
                       % (len(s.data), secs, int(lo), int(hi)))
        if why:
            bad += 1
            print("  %4d  FAIL  %-44s %s" % (i, name, why))
    print("  %d sample(s) checked, %d bad" % (len(new.samples), bad))
    if not bad:
        print("  padded samples now declare their padded length: %d were under 3072 in the source"
              % sum(1 for s in old.samples if s.frames < 3072))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
