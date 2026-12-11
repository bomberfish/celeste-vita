# Native FMOD probe

Runs independently of Mono and Celeste. Build with the public VitaSDK and the
port's reconstructed API declarations; supply the FMOD library from your own game.
No proprietary library or audio data is packaged with this tool.

```
python3 tools/vita-fmod-probe/generate-stubs.py
cmake -S tools/vita-fmod-probe -B work/fmod-probe-build -DFMOD_LOGGING=ON
cmake --build work/fmod-probe-build
```

Omit `FMOD_LOGGING` to bind the release library. Renaming a logging module does not
change its export NID. The logging build uses `libfmodstudioL` (`0x574785fe`), and
the release build uses `libfmodstudio` (`0x332d83bb`).

The probe reads `ux0:data/Celeste/audio-probe/module.txt` (one absolute module
path) and `manifest.txt`, and writes `native.log` there. Each manifest row is:

```
stream|absolute path to RIFF/FSB|label
sample|absolute path to FSB|label
bank|absolute path to Studio dependency bank|label
studio|absolute path to music bank|event:/path
```

A successful sound/event is observed for eight seconds. Position and nonzero
master-DSP levels establish decoding/output, not subjective audio quality. The
logging callback queues text for the main thread and enables errors/warnings
only; full file tracing distorts measurements severely.

The September 16 multi-case experiment stalled in the second successful stream.
Use one stream/event per launch until this standalone-harness issue is understood;
short observations do not establish sustained gameplay stability or an FPS gain.
See `docs/audio-2026-09-16.md` for results and exact local run archives.

Current audio/Venezia experiments use the separate **VNZP00001** probe app.
Do not replace Celeste's eboot or use the historical swapping runner. Test
inputs and captures stay in a private probe directory; the working FMOD module
and player saves are not modified.

## Virtual-bank callback test

```sh
python3 tools/vita-fmod-probe/generate-stubs.py
cmake -S tools/vita-fmod-probe -B work/fmod-virtual-build
cmake --build work/fmod-virtual-build --target virtual.self-self -j4
```

`virtual.self` reads `ux0:data/Celeste/venezia-probe/virtual/case.txt`.
The private directory contains:

- `original-banks/`: the owner's Master Bank, strings bank and original UI bank.
- `stream-banks/`: the same dependencies and an original compressed UI bank with
  only its WAV metadata marked streaming for the control.
- `aligned/`, `high/`, `stream/`: metadata plans (`map.bin`, `prefix.bin`, `tail.bin`).
- `fixtures/`: privately extracted original packet fixtures, currently ui-0129
  for rollover and ui-0121 for the button-select streaming test.

Cases `original`, `aligned`, `high`, `original-stream` and `stream` run without
loading a kernel bridge. `mep-aligned`, `mep-high` and `mep-stream` explicitly use
the experimental one-shot Venezia backend. Those require separately validated
`decoder.elf` and `smoke.skprx` in the parent `venezia-probe/` directory.
Never close an app with an unfinished kernel call: keep its allocation alive
until reboot. These temporary-reset probes are not a production audio service.

Prefix an adapter case with `bounded-` for ARM jobs and a 16 KiB PCM window.
`mep-bounded-aligned`, `mep-bounded-high` and `mep-bounded-stream` use the retained
service image and the bridge built with `VNZ_PROBE_MAILBOX=ON`. They must be
supplied together; the one-shot image/bridge are incompatible with these cases.
The worker starts before FMOD loading and stops only after FMOD releases its
callbacks. The kernel session, codebooks and stream state stay loaded between
requests. Compressed input still comes from private fixtures.

Cases `bank-aligned`, `bank-high`, `bank-stream` and their `mep-` forms instead
read compressed packets from the original `ui.bank`. Each plan needs its
`sources.bin` and `seek.bin` metadata, and `setups/` contains privately extracted headers named
by their eight-digit setup CRC. They use the separate `vnz_vorbis_fsb` adapter
with a 4 KiB read cache, 64 KiB request and 16 KiB PCM window.

Optional `realtime.txt` contains `0` (default) or `1`. Real-time mode uses actual
audio output and FMOD's mixer/streaming threads; per-read file logging is disabled
to keep it out of the playback path. The DSP still captures into bounded memory.

The `original-city-loop`, `bank-city-loop` and `mep-bank-city-loop` cases test
three distinct City music layers across their authored loop. They read the
owner's private `stream-banks/music.bank`, with only WAV loading flags changed
for the original-Vorbis streaming control. Playback starts at 220 seconds and
runs 600 updates. The adapter cases require runtime index, layout and loaded
native setup lookup; no music sidecars are read. They keep idle timers refreshed
during capture. This does not test manual suspension.

Optional `playback.txt` overrides the update count (1–3000) and starting timeline
in milliseconds (0–3600000), separated by whitespace. `prime.txt` selects 0–500
paused updates before unpausing. `schedule.txt` selects a streaming lead time
in milliseconds (0–2000; zero keeps FMOD's default). The probe converts this to
output frames, the units used by FMOD 1.10, and checks the settings readback.
Capture positions around start/unpause distinguish bank-loading silence from
playback latency. The probe's 24 MiB heap includes long recordings; it is not a
memory requirement for the reusable decoder or the game.

`stream-buffer.txt` optionally selects FMOD's file buffer in bytes (a multiple
of 2048 from 4096 to 1048576). `decode-buffer.txt` independently selects its
decode buffer in milliseconds (50–2000). Zero retains the corresponding
default. Both settings are checked through FMOD's getters before playback.
The shared host controls are `VV_STREAM_BUFFER_BYTES` and `VV_DECODE_BUFFER_MS`.
These are diagnostic options; reducing buffering requires real-time underrun,
startup and loop comparisons before any production change.

Outputs are `probe.log`, `errors.log` and `output.wav`. The native WAV driver
fails opening its file in this harness, so a bounded master-DSP capture writes
PCM afterward through newlib. It accepts FMOD's initial mono bus negotiation
and subsequent stereo output. Capture and file callbacks are diagnostics, not
performance instrumentation for gameplay.

The native short-sound callback test passes, including real MeP submission and
exact output versus the ARM adapter. The cold MeP streaming test produces audio
but starts 704 ms late and truncates the tail; it is not equivalent playback.
The bounded retained-worker capture reduces that measured delay to 74.7 ms,
with at most one PCM16 step of error after alignment. Its short test cleans up;
a full-track standalone control exposed a shutdown stall under investigation.
See [the adapter report](../venezia-vorbis/README.md) and
[the investigation](../../docs/audio-venezia-2026-09-24.md) for evidence.
## Seek and callback timing controls

The virtual probe accepts private `fast-seek.txt` and `trace-io.txt` files,
each containing `0` or `1`. Missing files retain the original behavior.
Fast seeking scans packet headers between the original FSB anchor and the
requested frame, preserving one preroll packet. Timing capture records bounded
read/seek observations in memory and writes them after FMOD cleanup. These are
experimental probe controls, not production game settings.


The optional `VNZ_PROBE_SHORT_CALLS=ON` build selects the separate bounded-call
client and requires `VNZ_PROBE_SYSCALL=ON`. It must use `short-bridge.skprx`, never
the established mailbox bridge. The independent stereo fixture, four-stream
full-track benchmark and LiveArea decoder controls pass. A real-time City
comparison also passes within two PCM16 steps through the authored three-layer
loop, with 100 ms decode buffering and 50 paused updates. Capture alignment,
startup latency and unmatched tails are reported separately. Clear the private
short-suspend control before an audio timing run; duplicate-call diagnostics
also affect timing. Owner-exit cleanup and provider lifetime remain experimental.
Production audio is unchanged.
