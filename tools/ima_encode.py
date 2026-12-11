#!/usr/bin/env python3
"""IMA ADPCM encoder in the block layout FMOD's FSB uses (FSB5 mode 7).

WHY IMA AND NOT MP3 FOR SFX. MP3 carries roughly 576-1152 samples of encoder priming --
12-24 ms at 48 kHz -- which is inaudible on a music track and very audible on a footstep
or a dash. IMA ADPCM is sample-accurate, fixed 4 bits per sample, and decodes with two
table lookups and an add; no transform, no bit reservoir. For short one-shots it is both
cheaper and more faithful to the timing than any transform codec.

WHY IT IS VIABLE AT ALL. Measured on hardware: FSB5 mode 7 (IMAADPCM) returns OK from
this Vita libfmodstudio build, where mode 13 (AT9) returns ERR_UNSUPPORTED. See
src/monovita/vita_fmod_at9probe.c.

BLOCK LAYOUT, CONFIRMED ON HARDWARE.
0x24 (36) byte blocks, one per channel, channel blocks consecutive:

    [0:2]   int16  predictor (LE) -- and this IS the block's first output sample
    [2]     uint8  step index (0..88)
    [3]     uint8  zero
    [4:36]  32 bytes of nibbles, low nibble first = 64 more samples

so a block carries exactly **64** samples: the header sample plus 63 from nibbles. The
64th nibble is present in the file and never read -- FMOD derives samples-per-block as
(36 - 4) * 2 = 64 and COUNTS THE HEADER SAMPLE as one of them, which leaves 4 bits per
block unused. That is FMOD's arithmetic, not a choice worth arguing with.

Every part of this was measured by reading FMOD's own decode back through
FMOD_Sound_Lock, and it took two corrections:

  1. First attempt: header as decoder state only, 64 nibble samples emitted per block.
     FMOD returned `0 -11 -41 -104 ...` where the encoder intended `-11 -41 -104 ...` --
     a leading zero, so the header sample IS emitted.
  2. Second attempt: header sample + 64 nibbles = 65 per block. FMOD's stream was then the
     encoder's with every 64th sample MISSING (`... -3016 -2985 ...` where the encoder had
     `... -3016 -2998 -2985 ...`), so only 63 nibbles are consumed.

Either error would have drifted by one sample per block and put a discontinuity every
~64 samples: at 48 kHz that is a buzz near 750 Hz, not silence. Note how nearly it
shipped -- FMOD accepted the container, the channel played, the position advanced, and
dsp% fell 5.4x. Every signal short of reading the decoded PCM looked like success.
"""

STEP_TABLE = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
    253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
    3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
]
INDEX_TABLE = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]

BLOCK_BYTES = 36
BLOCK_NIBBLES = 64          # 32 payload bytes hold 64 nibbles...
BLOCK_USED_NIBBLES = 63     # ...but FMOD reads only 63 of them (see below)
BLOCK_SAMPLES = 64          # 1 header sample + 63 nibble samples


def _clamp(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def encode_channel_block(samples, index):
    """One 36-byte block from up to 64 PCM16 samples. Returns (block, index).

    samples[0] goes in the header verbatim -- the decoder emits it -- and samples[1:64]
    become the first 63 nibbles. The 64th nibble is written as zero because FMOD never
    reads it. There is no incoming predictor: each block re-seeds from its own first
    sample, which is what makes the format seekable per block.
    """
    if not samples:
        return None, index
    pred = _clamp(samples[0], -32768, 32767)
    out = bytearray()
    out += int(pred & 0xFFFF).to_bytes(2, "little")
    out.append(index & 0xFF)
    out.append(0)

    nibbles = []
    for i in range(BLOCK_USED_NIBBLES):
        target = samples[i + 1] if i + 1 < len(samples) else pred
        step = STEP_TABLE[index]
        diff = target - pred

        code = 0
        if diff < 0:
            code = 8
            diff = -diff
        # Three-bit magnitude, most significant first; mirrors the decoder's
        # delta = step>>3; if(b&4) delta+=step; if(b&2) delta+=step>>1; ...
        delta = step >> 3
        if diff >= step:
            code |= 4
            diff -= step
            delta += step
        if diff >= (step >> 1):
            code |= 2
            diff -= step >> 1
            delta += step >> 1
        if diff >= (step >> 2):
            code |= 1
            delta += step >> 2

        pred = _clamp(pred - delta if (code & 8) else pred + delta, -32768, 32767)
        index = _clamp(index + INDEX_TABLE[code], 0, 88)
        nibbles.append(code)

    nibbles.append(0)                  # the 64th nibble: written, never read by FMOD
    for i in range(0, BLOCK_NIBBLES, 2):
        out.append((nibbles[i] & 0x0F) | ((nibbles[i + 1] & 0x0F) << 4))
    return bytes(out), index


def encode(pcm_by_channel):
    """pcm_by_channel: list of per-channel int16 lists. Returns interleaved-block bytes."""
    nch = len(pcm_by_channel)
    total = max(len(c) for c in pcm_by_channel) if nch else 0
    index = [0] * nch
    out = bytearray()
    pos = 0
    while pos < total:
        for c in range(nch):
            chunk = pcm_by_channel[c][pos:pos + BLOCK_SAMPLES]
            if not chunk:
                chunk = [0]
            blk, index[c] = encode_channel_block(chunk, index[c])
            out += blk
        pos += BLOCK_SAMPLES        # 64: header sample + 63 nibble samples
    return bytes(out)
