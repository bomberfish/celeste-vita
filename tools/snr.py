#!/usr/bin/env python3
"""Aligned SNR between a reference WAV and a decoded raw PCM16 dump.

WHY ALIGNMENT IS NOT OPTIONAL. Comparing sample-for-sample without it reported FADPCM at
1.7 dB on a FULL-SCALE input and negative SNR on a quiet one -- results that are impossible
for a shipping waveform codec and which nearly became "FADPCM is unusable". Encoders pad to
their frame size and can introduce a leading offset, so the comparison must find the offset
before measuring. Two codec verdicts in this session were wrong for exactly this reason.
"""
import math
import struct
import sys


def read_wav(path):
    w = open(path, "rb").read()
    o, ch, data = 12, 0, b""
    while o + 8 <= len(w):
        cid = w[o:o + 4]
        sz = struct.unpack_from("<I", w, o + 4)[0]
        body = w[o + 8:o + 8 + sz]
        if cid == b"fmt ":
            ch = struct.unpack_from("<H", body, 2)[0]
        elif cid == b"data":
            data = body
        o += 8 + sz + (sz & 1)
    return ch, struct.unpack("<%dh" % (len(data) // 2), data)


def aligned_snr(ref, dec, ch, max_shift=64):
    """Best SNR over integer frame shifts. Returns (snr_db, shift_frames).

    Searches a SMALL range at FULL resolution and scores by SNR directly, rather than by a
    subsampled correlation over a wide range. The previous version summed every 8th sample
    over +-4096 shifts; on a 440 Hz sine (period ~109 samples) and on broadband sfx that
    aliases, so it chose offsets like +886 and reported -2 dB for decodes that were in fact
    correct -- nearly condemning FADPCM twice. Encoders here pad the TAIL, not the head, so
    the true offset is small and often zero.
    """
    rl = ref[0::ch]
    dl = dec[0::ch]
    n = min(len(rl), len(dl))
    if n < 64:
        return None, 0
    best = (None, 0)
    for sh in range(-max_shift, max_shift + 1):
        lo = max(0, -sh)
        hi = min(len(rl), len(dl) - sh)
        if hi - lo < 64:
            continue
        err = 0.0
        sig = 0.0
        for k in range(lo, hi):
            e = rl[k] - dl[k + sh]
            err += e * e
            sig += rl[k] * rl[k]
        if err <= 0:
            return 99.0, sh
        snr = 10 * math.log10(sig / err) if sig else -99.0
        if best[0] is None or snr > best[0]:
            best = (snr, sh)
    return best


if __name__ == "__main__":
    ch, ref = read_wav(sys.argv[1])
    raw = open(sys.argv[2], "rb").read()
    dec = struct.unpack("<%dh" % (len(raw) // 2), raw)
    snr, sh = aligned_snr(ref, dec, ch)
    pk = max(abs(x) for x in ref)
    print("  %-28s peak %6d (%6.1f dBFS)  SNR %5.1f dB  (offset %+d frames)"
          % (sys.argv[3] if len(sys.argv) > 3 else "", pk,
             20 * math.log10(pk / 32768.0) if pk else -99,
             snr if snr is not None else -99, sh))
