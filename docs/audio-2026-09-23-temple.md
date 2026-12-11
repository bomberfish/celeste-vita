# Mirror Temple music decoding

The post-mirror Temple session in save 0 is A-side room `d-05`. Dashing activates
the swap blocks and leaves twelve music streams decoding alongside ambience,
including inaudible layers. The installed release FMOD 1.10.19 module supports
FADPCM streaming with much lower decoding cost than the existing MPEG bank.
Bloom and lighting remain enabled with the Balanced preset and 50% targets.

## Bank conversion and setup

The main `music.bank` contains 647 samples. Its FADPCM replacement is
727,441,756 bytes, compared with 333,800,372 bytes for the previous MPEG file:
about 375 MiB additional storage. Effects remain FADPCM and DLC music remains
MPEG. The working native FMOD module is unchanged.

`src/assetprep/pipeline.cpp` now selects FADPCM for the main music bank and
streams waves whose encoded size exceeds 2 MiB. Existing streams and short
resident samples retain their loading modes. The `bank-fadpcm-stream-v1` cache
policy invalidates previous music output on a setup recheck. The complete bank
was also converted with the setup converter's host core, which uses the same
FADPCM encoder as the Vita helper. Setup's preflight against the original
installation requests 2,260 MiB free after source copying.

Both complete conversions passed all 647 name, GUID, sample-rate, channel-count,
frame-count, loop/peak-metadata and encoded-payload-size checks. Four Temple
stems were decoded through official desktop FMOD and compared against their
original PCM:

| Stem | FSBank FADPCM SNR | Setup FADPCM SNR |
|---|---:|---:|
| Eyewall pulse | 55.06 dB | 55.06 dB |
| Light reverse | 56.20 dB | 56.19 dB |
| Dark reverse | 51.86 dB | 51.86 dB |
| Whispers | 28.52 dB | 28.52 dB |

All four decode to exactly the original length. The quiet, noise-like whisper
stem has lower absolute SNR, but improves on the current MPEG version's 16.08 dB
after aligning its measured 2,257-frame encoder delay. These are numerical
fidelity checks; they do not replace listening for crackling during gameplay.

The desktop converter needed two corrections. `fsb5-build-from-fsb.py` now
preserves authored loop/peak chunks instead of replacing them with FSBank's
defaults. `convert-banks-fadpcm.sh` explicitly pads the decoded WAV to 256-frame
blocks before encoding: FSBank otherwise stretches unaligned input, causing
progressive timing drift. The rebuilt bank retains the original declared
length, excluding this padding. The setup encoder already pads partial blocks
without stretching.

Ten FMOD tooling tests and nine asset-preparation tests passed, including
real-installation metadata agreement between the Python and C++ streaming
policies. The host core, Vita helper, game executable and VPK build successfully.
Logs and quality reports are under `work/temple-20260918/`.

## Why silent-layer virtualization was rejected

FMOD priority 0 prevents virtualization even at zero audibility. Raising the
priority allowed silent layers to virtualize in a desktop experiment, but a
resumed layer drifted by 1,952 PCM frames, about 40.7 ms at 48 kHz. The control
stayed aligned within the polling resolution. No music-priority override was
implemented in the game, and the experimental initialization flag was removed
from the final executable. All music layers continue decoding in sync.

Repeated known invalid-handle and missing-ambience diagnostics are also limited
to occurrences 1, 2, 4, 8 and so on. Every FMOD command still executes; unknown
errors and allocation failures remain visible. The installed comparison binary
already includes this logging change, so the bank comparison does not measure
its effect separately. Concurrent sanitizer tests for the filter passed.

## Measurement method

The hardware comparison uses the same diagnostic executable, copied debug-slot
session, downward-dash replay and graphics settings before and after replacing
the bank. Ordinary save slots and settings are verified by readback and never
restored from snapshots. Temporary profiling and input markers are removed after
each run. Frame captures happen after measurement.

FMOD's DSP, streaming and total percentages are its own timing counters, not
whole-system CPU utilization. Results use median gameplay windows and post-ready
audio samples. The September 23 MPEG control measured 44.35 fps across 32 windows,
22.485 ms work, 6.573 ms update and 15.044 ms draw. FMOD medians were 103.4% total,
29.8% DSP and 67.4% streaming, with 13 real voices. The room, player position and
124-death count stayed unchanged. Two preceding launches hit the known startup
code-write stall; they produced no gameplay and are excluded.

The matched FADPCM run completed successfully:

| Median | MPEG control | FADPCM |
|---|---:|---:|
| Gameplay FPS | 44.35 | 51.4 |
| Frame work | 22.485 ms | 19.376 ms |
| Update | 6.573 ms | 6.288 ms |
| Draw | 15.044 ms | 13.343 ms |
| FMOD total | 103.4% | 46.5% |
| FMOD DSP | 29.8% | 36.3% |
| FMOD streaming | 67.4% | 8.6% |
| Real voices | 13 | 13 |

That is about 16% higher FPS and 87% lower streaming timing. DSP timing increases,
but total audio timing falls substantially. The candidate has 29 measured windows,
unchanged room/player/death state, nonzero stereo music output and an advancing
timeline. No allocation failures were logged. The final memory sample reports
33 MiB free USER_RW, with FMOD using about 15 MiB of its 48 MiB pool; no memory
exhaustion was established. The capture shows the expected room and lighting.
All ordinary saves and settings match their pre-run bytes.

Evidence: `run-20260923-012557-mpeg-sep23-retry2` and
`run-20260923-015326-fadpcm-sep23` under `work/temple-20260918/`, including
`profile.json`, `summary.json`, logs and save verification. This short comparison
does not establish a steady 60 fps or prove that audible crackling is eliminated.

A longer run requested 260 seconds and produced 130 measured windows, crossing
from `d-05` into `d-01` without deaths or allocation errors. Stereo music continued
through looping, with about 33 MiB free USER_RW and 15 MiB FMOD usage. The heavier
adjoining room brought the aggregate median to 35.6 fps; that is a different
workload, not a comparison with the stationary `d-05` result. Its capture was
visually checked and ordinary saves/settings remained unchanged. Evidence:
`run-20260923-020109-temple-transition-soak`.

## City resident-memory correction

The first City regression reached 59.9 fps while stationary, with healthy stereo
music output, but FMOD peaked at 46,432 of 49,152 KiB. Three long City tracks
(`mus_lvl1_main_piano_loop`, `mus_lvl1_main_synths_loop` and
`mus_lvl1_main_perc_loop`) were resident compressed samples. At roughly 11.2 MiB
each, their FADPCM data left too little room for additional sounds.

The streaming policy changes these three waves from load type 0 to 2 in their
`WAV ` metadata. Desktop FMOD confirms that `EventDescription_IsStream` becomes
true and the channels change from mode `0x200020a` to `0x203008a`. Its measured
allocation falls from 40,495,276 to 5,459,563 bytes, with identical audio payload.
Both conversion paths validate the known metadata layout before changing it.
Only three bytes differ across the complete bank.

The final City movement/respawn regression passed on hardware:
`run-20260923-022221-city-stream-movement-retry`, 90 seconds requested, 47 measured
windows. The median was 59.8 fps, with 16.631 ms work, 6.025 ms update and
11.712 ms draw. The replay stayed in room `2` and added eleven deaths to the
copied debug session. It includes moving, respawning and a stationary tail;
it is not a matched comparison with the earlier 59.9 fps stationary run or a
claim of 60 fps during every action.

All three City music channels reported streaming mode `0x203008a`. FMOD peaked
at 22,791 of 49,152 KiB (46%), versus 46,432 KiB (94%) in the earlier stationary
resident-bank run. The different workloads prevent treating these as a matched
performance comparison, but the final run establishes substantially more memory
headroom while playing sounds. Free USER_RW remained 34 MiB. There were no
allocation errors, and music output had nonzero stereo peak/RMS values from the
second post-ready meter sample onward, with the timeline advancing past 100 s.
Median FMOD timings were 32.1% total, 28.8% DSP and 2.6% streaming. The capture
was visually checked; ordinary saves and settings remained byte-identical.
The first City attempt hit the existing startup code-lock stall before gameplay;
it was excluded and cleaned up successfully before the retry.

## Installation and integrity

The bank transfer stages a separate file and requires its complete byte count
and SHA256 to match before publishing it. Network readback slowed to roughly
250–300 KiB/s, so a temporary native reader computes the digest directly from
the entire staged file on the Vita. It uses VitaSDK OpenSSL with a known-answer
self-check. The baseline game executable is backed up, restored and verified
before gameplay testing; the checksum helper is not part of the game package.
The exact previous bank is retained on the Vita as
`music.bank.before-temple-20260919` for rollback.

The complete FADPCM bank initially verified as
`dc30e87ac7788063ff198422fe23a00b29c53a32e9f9c0930df35e5d9c5f0515`.
The City loading correction was then applied with a temporary native utility
that checks the complete known metadata prefix and file size before writing
only the three loading words. It rereads and verifies the whole 1,529,824-byte
prefix afterward, and rolls the flags back on a write or verification failure.
The audio payload is never written. The expected final bank digest is
`4826abfb89d38788a0779112c49e83df051d592e90667a97d00daf47057462b8`.
Verification of this final form is the full base-bank SHA256 plus the guarded
metadata edit/readback, not a second whole-bank hash. Both temporary utilities
restored and verified the game executable; neither is included in the VPK.

The installed game and setup helper are archived with the matching ELF and VPK
in `work/temple-20260918/playable-stream-sep23/`. Deployment backed up existing
binaries and verified exact readback. The managed assembly was unchanged.

| Artifact | SHA256 |
|---|---|
| Game eboot | `e5ed2cd2dde8ccd365999ae67ea5d3ae15c5717c2c362a2950b1b1b753fc054e` |
| Setup helper | `83987da14ac18b4bbf219a584b7b7fcd03af8a475124e05873cb9464f8fa93f6` |
| VPK | `d32b5149e39fc989f58821b850adabd6f53bd9975e42ad8a5a608a4ed892de18` |

Final verification completed in `work/temple-20260918/final-20260923-022631/`.
Installed game/helper bytes match the archived VPK, and the managed assembly
matches the measured build. Normal startup passed on its first attempt and the
title capture was visually reviewed. Profiling, replay, copied-session and
temporary utility markers are absent. Save slots 0 and 1, game settings and
Balanced graphics settings match the fresh September 23 snapshot byte for byte.
The game was left at its normal title screen, and VitaCompanion acknowledged
restoring automatic sleep after all device testing finished. The pre-existing
intermittent startup code-lock stall remains unresolved.
