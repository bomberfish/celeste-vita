# Audio transcoding: what the codec choice actually is

> **Superseded codec conclusions:** use FADPCM for sound effects and MPEG for
> music. IMA was rejected by the player, and ATRAC9 is stream-only on Vita, not
> absent. The contrary claims below are historical and must not guide deployment.
> See [the corrected audio investigation](audio-2026-09-16.md) and the audio
> section of [the September 15 progress report](progress-2026-09-15.md).

## The measurement that decided it

Twelve identical looping voices of the same content, `FMOD_System_GetCPUUsage`, only the
codec differing (`src/monovita/vita_fmod_at9probe.c`):

| FSB5 mode | codec | dsp | vs Vorbis | ui.bank |
|-----------|-------------------|--------|--------------|----------|
| 15 | VORBIS (shipping) | 80.28% | -- | 5.28 MB |
| 11 | MPEG (MP3) | 34.92% | 2.3x cheaper | 3.49 MB |
| 7 | **IMAADPCM** | **14.97%** | **5.4x cheaper** | 11.25 MB |
| 13 | AT9 | ERR_UNSUPPORTED | not available | -- |

`dsp` includes codec-independent mixing, so decode alone differs by more than these
ratios suggest. The Badeline chase measured `dsp 102.2%`, which is Vorbis decode across
many simultaneous sfx voices -- this is the direct lever on that.

## ATRAC9 is not available, and that is settled

Taking the pristine original FSB5 and rewriting **only its 4-byte mode field**, mode 13
returns `ERR_UNSUPPORTED` while 11, 16 and 7 return OK. This `libfmodstudio.suprx`
registers no ATRAC9 sample codec; no FSB5 metadata can work around that. It imports
`SceAudiodecUser` regardless, presumably for MPEG.

Everything built for ATRAC9 -- `tools/at9-encode.sh`, `tools/convert-banks-at9.sh`, the
AT9 paths in `tools/fsb5-build-at9.py` -- is dead. It is retained, not deleted, because
this repository has no commits and a delete would be unrecoverable.

## The split is by content, not by user

MP3 carries 576-1152 samples of encoder priming (12-24 ms at 48 kHz). Inaudible under
music; very audible on a dash or a footstep. IMA is sample-accurate.

| bank | codec | why | size |
|-----------------|-------|------------------------------------------|------------------|
| sfx.bank | IMA | many concurrent voices; attack timing | 164.5 -> 280 MB |
| ui.bank | IMA | same | 5.3 -> 10.8 MB |
| dlc_sfx.bank | IMA | same | 34.8 -> ~59 MB |
| music.bank | MP3 | streamed; delay irrelevant; IMA too big | 375 -> ~300 MB |
| dlc_music.bank | MP3 | same | 67.5 -> 52.1 MB |

IMA costs disk (about 1.7-2.1x) and buys the largest CPU saving. MP3 for music is both
smaller than the original Vorbis and 2.3x cheaper to decode, so it wins on both axes
there.

This also settles the two-tier question. IMA is simple enough to encode **on the Vita**
-- two table lookups and an add per sample, no library -- so the on-device tier can be
IMA for everything, and the computer-side tier differs only in using MP3 for music.

## Verifying a codec numerically instead of by ear

`FMOD_Sound_Lock` hands back the PCM FMOD itself decoded, so codec correctness is
arithmetic: encode a known signal on the host, decode it locally, compare. The signal
should be discriminating -- a ramp with a periodic step, so a one-sample-per-block shift
changes the checksum visibly -- and the expected value for EACH candidate layout computed
before the run, so the log says which layout is right rather than only "mismatch".

Use `Lock` for a `FMOD_CREATESAMPLE` sound. `FMOD_Sound_ReadData` returns
ERR_UNSUPPORTED (68) on those; it is for `FMOD_OPENONLY` sounds that decode on demand.

This matters because every other signal available -- container accepted, channel playing,
position advancing, dsp% down -- is equally true of a decoder emitting noise.

## The IMA block format, established from FMOD's own decoder

0x24 (36) byte blocks, one per channel, channel blocks consecutive:

    [0:2]   int16  predictor (LE) -- EMITTED as the block's first output sample
    [2]     uint8  step index (0..88)
    [3]     uint8  zero
    [4:36]  32 bytes of nibbles, low nibble first -- only the FIRST 63 are read

**64 samples per block: 1 header sample + 63 nibbles.** FMOD computes samples-per-block as
`(36 - 4) * 2 = 64` and counts the header sample among them, so the 64th nibble is written
and never read: 4 bits of dead space per block.

Verified bit-exactly. A known signal was encoded on the host, decoded by FMOD on the
device, read back with `FMOD_Sound_Lock`, and its checksum matched the host model
(`fnv=3ebceecc`) including the sample either side of the first block boundary.

Getting there took two corrections, both invisible without reading the decoded PCM:

1. Header treated as decoder state only, 64 nibble samples emitted. FMOD returned a
   leading `0` -- so the header sample IS emitted.
2. Header sample + 64 nibbles = 65 per block. FMOD's stream then had every 64th sample
   missing (`... -3016 -2985 ...` where the encoder had `... -3016 -2998 -2985 ...`) -- so
   only 63 nibbles are consumed.

Either would have drifted one sample per block with a discontinuity every ~64 samples: a
buzz near 750 Hz at 48 kHz, easily mistaken for ADPCM simply being lossy. Both versions
were accepted by FMOD, played, advanced their position, and cut dsp% by 5.4x.

Quality: 4.50 bits/sample, 31.5 dB SNR on tonal content. `tools/ima_encode.py` is the
reference and `tools/imaenc.c` is byte-identical to it; any change must change both.

## A consequence to watch: IMA doubles pool pressure

A compressed sample occupies its CODEC bytes in the FMOD pool, so an IMA sample costs about
2.1x what the Vorbis one did. The pool is 48 MB (`ux0:data/Celeste/fmod-pool-mb.txt`) and
the residency policy in `src/monovita/vita_fmod_samples.c` -- `PRELOAD_BUDGET_PCT 30`,
`EVICT_HIGH_PCT 75`, `EVICT_PANIC_PCT 88` -- was tuned against Vorbis sizes. Effective
capacity therefore roughly halves.

Measured, and it is fine. With the transcoded banks the pool peaks at 44034K of 49152K
(89.6%) against 5827K on Vorbis, and eviction pulls it back to ~36000K. 89.6% is a
designed regime -- above EVICT_PANIC_PCT the preload simply stops being protected -- not
distress.

**RAISING THE POOL DOES NOT HELP, measured.** At 72 MB the peak became 70074K of 73728K --
95%, proportionally WORSE -- and load time went from 49099 ms to 57674 ms. The reason is
that `PRELOAD_BUDGET_PCT` and the eviction thresholds in vita_fmod_samples.c are all
PERCENTAGES, so residency scales its appetite to whatever pool it is given and settles
just as close to the top. A bigger pool buys more resident samples and a slower load, not
headroom.

So the 48 MB default stays. If sfx ever go missing under load, the lever is the
PERCENTAGES, not the pool size.

## Trying it

    scripts/swap-audio-banks.sh <ip> status     # what codec each bank on the device is
    scripts/swap-audio-banks.sh <ip> staged     # push work/stage/*.bank
    scripts/swap-audio-banks.sh <ip> original   # restore from the Steam install

`original` always re-reads the read-only Steam install, never a copy.

## How to ask FMOD another codec question

`ux0:data/celeste/probe-manifest.txt`, one `path|label` per line. Labels containing
`COST` get a 12-voice CPU measurement; one containing `PLAY` is played with its position
sampled. No rebuild required -- the probe reads the manifest at boot.

Two traps this cost real time:

- FMOD returns **FMOD_OK and silence** for a structurally valid bank with wrong codec
  metadata. Never diagnose by ear; ask `CreateSound` for a return code.
- `CREATECOMPRESSEDSAMPLE` loads the whole file into the 48 MB pool, and exhausting it is
  reported as `ERR_FILE_BAD`, which looks exactly like a corrupt container. The probe now
  holds one file resident at a time.
