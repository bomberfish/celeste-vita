#!/usr/bin/env python3
"""Rebuild a Celeste FMOD bank's FSB5 as MPEG (FSB5 mode 11).

WHY MPEG AND NOT ATRAC9. ATRAC9 was the plan until it was measured: this Vita
libfmodstudio build registers no ATRAC9 sample codec at all. Taking the pristine
original FSB5 and rewriting ONLY its 4-byte mode field, mode 13 returns
ERR_UNSUPPORTED while modes 11 (MPEG), 16 (FADPCM) and 7 (IMAADPCM) all return OK.
No FSB5 metadata can work around a codec that is not present. See
src/monovita/vita_fmod_at9probe.c for the probe that established this.

MPEG carries two further attractions: the Vita has a hardware MP3 decoder reachable
through sceAudiodec (which libfmodstudio does import), and lame/ffmpeg encode it
without wine, an SDK, or a Sony tool -- unlike at9tool.

WHAT AN FSB5 MPEG SAMPLE NEEDS. Nothing beyond the sample header: no codec config
chunk, unlike ATRAC9's chunk 9. The Vorbis setup chunk (11) present in the source
MUST be dropped, because it describes a codec the sample no longer uses. Channel and
frequency chunks (1, 2) are carried over when the source had them, since they override
the packed header fields.

ENCODER DELAY IS NOT CORRECTED HERE. An MP3 decode leads by roughly 576-1152 samples of
encoder priming, and the declared frame count is the source bank's, so the tail is
clipped by about that much. FMOD's own fsbank presumably records the delay; there is no
documented FSB5 field for it. Sounds may therefore begin a few milliseconds late and end
a few milliseconds early. That is a timing question to measure on hardware -- and a very
different failure from the total silence ATRAC9 produced.
"""
import argparse
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fsb5rt

MODE_MPEG = 11
CHUNK_CHANNELS = 1
CHUNK_FREQUENCY = 2


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bank", help="original bank (read-only; used for sample metadata)")
    ap.add_argument("mp3dir", help="directory of NNNN.mp3, one per sample index")
    ap.add_argument("out")
    # No --frames option: the ORIGINAL declared count is always used. An ffprobe-derived
    # count was tried first and was wrong in a way worth recording -- `duration_ts`
    # returned 48000 for every sample, which is the sample RATE, so every sound would
    # have been exactly one second long. The bank's own frame count is the authored
    # length and needs no derivation.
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
        mp3 = os.path.join(a.mp3dir, "%04d.mp3" % i)
        if not os.path.exists(mp3):
            missing += 1
            continue
        s.data = open(mp3, "rb").read()

        # Drop every codec-specific chunk; a Vorbis setup chunk on an MPEG sample
        # describes a codec that is no longer there. Keep only the two that carry
        # channel and rate overrides.
        s.chunks = [(t, b) for (t, b) in s.chunks
                    if t in (CHUNK_CHANNELS, CHUNK_FREQUENCY)]

        # s.frames is left exactly as the source bank declared it.

    if missing:
        print("refusing to build %s with %d missing sample(s)"
              % (os.path.basename(a.out), missing), file=sys.stderr)
        return 1

    f.mode = MODE_MPEG
    fsb = fsb5rt.emit(f)

    # splice_into_bank fixes EVERY chunk enclosing the FSB, not just RIFF/LIST. This code
    # used to patch sizes itself and missed the `SND ` chunk the FSB actually lives in;
    # shrinking codecs left an oversized declaration FMOD tolerated, but IMA grew and the
    # game died with ERR_FILE_BAD before the title screen. See fsb5rt.splice_into_bank.
    out, fixed = fsb5rt.splice_into_bank(bank, fsb)
    open(a.out, "wb").write(out)
    print("  %s: mode %d, %d samples, FSB %d -> %d bytes; %s"
          % (os.path.basename(a.out), MODE_MPEG, n, old_len, len(fsb),
             ", ".join("%s %d->%d" % t for t in fixed)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
