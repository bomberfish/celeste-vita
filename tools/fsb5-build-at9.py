#!/usr/bin/env python3
"""Rebuild a bank's FSB5 with ATRAC9 audio, and patch it back into the bank.

Reuses tools/fsb5rt.py's model (which round-trips Celeste's banks byte-identically) and
changes only what the codec swap requires: mode, per-sample data, and the per-sample
chunk carrying ATRAC9's config word.

FMOD 1.10 on Vita uses mode 13 and an eight-byte chunk 9: a little-endian
superframe byte count followed by the four ATRAC9 configuration bytes. The logging
1.10.19 module rejected the earlier config-only chunk with a setup-length assertion;
the prefixed form plays the same payload as the working RIFF control. See
`docs/audio-2026-09-16.md`. ATRAC9 is for streams, not compressed sound effects.

The bank itself is barely touched: bank.c reads "u32 absolute FSB5 offset, u32 size" from
a chunk, so the events, parameters and refs Celeste authored stay byte-identical and only
that pointer pair plus the enclosing RIFF/LIST sizes move.
"""
import argparse, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fsb5rt
from atrac9 import fsb_setup


def at9_parts(path):
    """(configData, raw AT9 frames, totalSamples, channels) from an at9tool .at9."""
    d = open(path, "rb").read()
    if d[:4] != b"RIFF" or d[8:12] != b"WAVE":
        raise ValueError("%s is not a RIFF/WAVE .at9" % path)
    o, cfg, data, total, ch = 12, None, None, None, None
    while o + 8 <= len(d):
        cid = d[o:o + 4]
        sz = struct.unpack_from("<I", d, o + 4)[0]
        body = d[o + 8:o + 8 + sz]
        if cid == b"fmt ":
            ch = struct.unpack_from("<H", body, 2)[0]
            # ATRAC9 RIFF fmt layout, verified byte-for-byte against at9tool output:
            #
            #   [ 0:18]  WAVEFORMATEX (wFormatTag 0xfffe, cbSize 34)
            #   [18:20]  wSamplesPerBlock / wValidBitsPerSample
            #   [20:24]  dwChannelMask
            #   [24:40]  SubFormat GUID
            #   [40:44]  versionInfo          <-- NOT the config
            #   [44:48]  configData           <-- this is the config
            #   [48:52]  reserved
            #
            # THE BUG THIS REPLACES. This used to slice [40:44], i.e. versionInfo,
            # which is 01 00 00 00. Every AT9 sample was therefore built with a
            # meaningless ATRAC9 config, and FMOD's behaviour was to load the bank,
            # report a playing event, and emit total silence with no error at any
            # layer -- which is why the payload bytes verified byte-identical to
            # at9tool's while nothing was ever audible.
            #
            # The bytes are copied verbatim, not byte-swapped: vgmstream reads this
            # chunk as a big-endian u32, which reconstructs exactly this file order.
            cfg = body[44:48]
            if len(cfg) != 4:
                raise ValueError("%s: fmt chunk too short for ATRAC9 configData" % path)
            # A valid ATRAC9 config always begins 0xFE. Cheap guard against ever
            # silently shipping the wrong four bytes again.
            if cfg[0] != 0xFE:
                raise ValueError(
                    "%s: ATRAC9 config starts 0x%02X, expected 0xFE -- wrong fmt offset"
                    % (path, cfg[0]))
        elif cid == b"fact":
            total = struct.unpack_from("<I", body, 0)[0]
        elif cid == b"data":
            data = body
        o += 8 + sz + (sz & 1)
    if cfg is None or data is None or total is None:
        raise ValueError("%s: missing fmt/fact/data" % path)
    return cfg, data, total, ch


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bank")
    ap.add_argument("at9dir")
    ap.add_argument("out")
    ap.add_argument("--mode", type=int, default=13)
    ap.add_argument("--chunk", type=int, default=9)
    a = ap.parse_args()

    bank = open(a.bank, "rb").read()
    fsb_off = bank.find(b"FSB5")
    if fsb_off < 0:
        print("no FSB5 in %s" % a.bank, file=sys.stderr)
        return 1
    n, shs, nts, ds = struct.unpack_from("<IIII", bank, fsb_off + 8)
    old_len = 60 + shs + nts + ds
    f = fsb5rt.parse(bank[fsb_off:fsb_off + old_len])
    body = sum(len(s.name) + 1 for s in f.samples) if f.had_names else 0
    if f.had_names:
        f.name_pad = nts - (4 * len(f.samples) + body)

    f.mode = a.mode
    for i, s in enumerate(f.samples):
        p = os.path.join(a.at9dir, "%04d.at9" % i)
        cfg, data, total, ch = at9_parts(p)
        if ch != s.channels:
            print("  sample %d: .at9 has %dch, bank says %dch" % (i, ch, s.channels),
                  file=sys.stderr)
            return 1
        s.data = data
        # FRAME COUNT: the bank's own figure, EXCEPT for samples that had to be padded.
        #
        # The bank's declared length is the authored one, and using the encoder's total
        # instead lengthens every sound by the decoder tail -- that bug is why the
        # converter trims to `frames` before encoding.
        #
        # The converter pads inputs under 3072 frames for at9tool, and this keeps
        # that existing padded-length policy. Earlier silent-playback tests also
        # had invalid chunk-9 setup, so they do NOT establish that FMOD requires
        # the padded length. Short streams need a fresh test with corrected setup
        # before changing this policy. The current music probe does not cover it.
        if s.frames < 3072:
            s.frames = total
        elif total < s.frames:
            print("  sample %d: encoder total %d is shorter than the declared %d"
                  % (i, total, s.frames), file=sys.stderr)
            return 1
        # FMOD 1.10 expects size + config, not the older four-byte config-only
        # chunk. Preserve loop/gain metadata while replacing Vorbis setup.
        s.chunks = [(typ, blob) for typ, blob in s.chunks if typ not in (9, 11)]
        s.chunks.append((a.chunk, fsb_setup(cfg)))
    new_fsb = fsb5rt.emit(f)

    # Splice via the shared helper. This file used to do it itself and patched the
    # SNDH offset/size pair plus RIFF -- but its chunk walk `break`s on the first 4CC that
    # is not RIFF/LIST, so it never reached the `SND ` chunk the FSB actually lives in.
    # That is one of the four fields a bank records, and missing any of them gives
    # ERR_FILE_BAD on a grown FSB. splice_into_bank does all four.
    out, fixed = fsb5rt.splice_into_bank(bank, new_fsb)
    open(a.out, "wb").write(out)
    print("  %s: mode %d, chunk %d, %d samples" % (os.path.basename(a.out), a.mode,
                                                   a.chunk, len(f.samples)))
    print("  FSB %d -> %d bytes, bank %d -> %d; %s"
          % (old_len, len(new_fsb), len(bank), len(out),
             "; ".join("%s %d->%d" % t for t in fixed)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
