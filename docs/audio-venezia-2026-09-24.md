# Venezia Vorbis investigation — 2026-09-24

The independent Vita prototype now generates its virtual-bank metadata on the
device, finds setup packets in the loaded FMOD library, and decodes original
compressed bank data on Venezia. No generated source, seek, setup or layout
sidecars are needed for this path. Native UI captures differ from original FMOD
by at most one PCM16 step after alignment. A real-time City capture now agrees
within two steps for nearly 30 seconds of audible three-layer music, including
the loop, with additional streaming scheduling lead time and paused priming.

The decoder and container helpers in `src/venezia-vorbis` are separate from
Celeste and FMOD. A full-track four-voice control passes exact PCM, all output
deadlines and cleanup when idle timers are refreshed. Display suspension still
exposes an unresolved kernel return/cleanup problem. Production audio continues
to use the installed converted banks and FMOD 1.10.19; the experimental bridge
has not been enabled in Celeste.

## Longer real-time City capture

The corrected 3,000-update original/Venezia comparison completes with at most
two PCM16 steps of difference throughout 1,556,480 aligned common frames. Of
those, 1,429,695 frames (29.785 seconds) follow the first audible sample. RMS
difference is 0.616 steps; 2,996 interleaved samples exceed one step. All three
music layers and the authored loop are included. The candidate has an extra
5,120 non-silent frames at the end of the recording; those are excluded from
the comparison and reported explicitly.

The raw onset difference is entirely accounted for by the measured time spent
before event start. Event start and unpause both occur 16,384 capture frames
earlier in the Venezia run. Audio begins 48,449 frames after unpause in **both**
runs. These atomic snapshots have audio-block granularity (512 frames); they
do not establish sub-block timing. Both runs use a 500 ms scheduling lead and
100 paused updates, yielding about 1.009 seconds from unpause to audible output.
That is a test condition, not a recommended gameplay latency.

Venezia handles 1,399 client requests in 13,250,683 us, with a maximum of
40,060 us. Six streams overlap around the loop; adapter PCM peaks at 98,304
bytes. Worker join, both paired resets and shim cleanup complete. These RPC
times are not an ARM CPU-usage measurement or an in-game frame-rate result.
Evidence: `native-city-loop-mep-long-comparison.json` and runs
`native-virtual-original-city-loop-realtime-20260924-214459` /
`native-virtual-mep-bank-city-loop-realtime-20260924-214624`.
Recovery `recovery-20260924-214737` verifies a reboot and all five current
player-file hashes. No probe remains pending, and sleep inhibition is released.

Three UI regressions still have matching onset and at most one PCM16 step of
difference under ASan/UBSan. The first long attempt ran out of the probe's
recording heap before loading banks and exited cleanly; that failed run remains
recorded. Only the test app's heap was enlarged to hold the longer capture.

## Native City loop and scheduling units

The real-time original, ARM and Venezia City captures all cross the authored
loop and finish cleanup. The Venezia run makes 390 client calls in 3,567,960 us,
with a longest call of 40,268 us and five overlapping streams using 81,920 bytes
of adapter PCM. These measurements exclude FMOD, decoder and capture allocations.
Both firmware resets, worker join and shim cleanup complete; the subsequent
reboot verifies all five current player-file hashes.

Those captures do **not** establish equivalent music output. After onset
alignment, ARM and Venezia differ from the original by up to 8,632 and 7,416
PCM16 steps. Two original-decoder runs also differ by up to 9,699 steps. Pausing
for 100 updates before playback opens all three adapter streams but does not
remove the mixed-output mismatch. This leaves stream scheduling under
investigation; it neither isolates a decoder defect nor clears the decoder.

Paced, non-real-time native captures give a narrower positive result: both have
309,248 frames, wrap at update 391, and end at 12,885 ms. After 4.5 seconds their
unaligned mixed output agrees within two PCM16 steps through the rest of the
capture. Startup differs by layer, so shifting the whole recording cannot fix
it. Evidence: `native-city-loop-nrt-error-windows.json` and the corresponding
`native-city-loop-*-comparison.json` files.

The initial scheduling experiment incorrectly treated
`FMOD_STUDIO_ADVANCEDSETTINGS.streamingscheduledelay` as milliseconds. The owned
1.10 managed binding and Vita/desktop native implementations agree on a 24-byte
structure and field offset 20. Native normalization sets that field to 8,192;
the scheduling code uses it in output sample frames. Its use when converting
between the output sample rate and 48 kHz confirms the units. The earlier
"500 ms" controls therefore applied 500 frames (10.417 ms at 48 kHz), reducing
the default lead time. Their manifests preserve this mistake explicitly.

The probe now converts its millisecond option to frames and verifies the value
with `GetAdvancedSettings`. This only changes the independent test application.
With 100 paused updates and a verified 24,000-frame (500 ms) lead, two native
original-decoder captures have identical onsets and bit-identical output over
all 390,144 shared frames. One has an additional 512 non-silent frames because
the capture ends on a wall-time update. The desktop repeats are also exact.

Under those same settings, native ARM and Venezia recordings agree with the
original within two PCM16 steps throughout their onset-aligned overlap,
including all three layers and the authored loop. Both have 197 interleaved
samples differing by more than one step. The strict one-step limit therefore
still fails. Raw onsets differ by -384 ms (ARM) and -352 ms (Venezia), and the
aligned candidates have 2,048 and 3,584 extra non-silent frames respectively.
These results establish content agreement over the common excerpt, not equal
startup latency or full recording duration. Capture begins before bank loading;
the next probe records event start/unpause positions separately to measure that.

The corrected Venezia run completes 403 requests in 3,648,849 us (maximum
40,029 us), six overlapping streams, both resets, worker join and shim cleanup.
Its PCM window peak is 98,304 bytes. Recovery `recovery-20260924-214252` verifies
the current executable, saves and settings. Evidence:
`native-city-loop-frames-repeat-comparison.json`,
`native-city-loop-arm-frames-comparison.json`, and
`native-city-loop-mep-frames-comparison.json`. The larger lead is a diagnostic
condition, not a production setting or a solution for suspend/exit ownership.

## City music loop and suspend control — 21:12

The shared FMOD probe now accepts a selected sample bank, bounded capture length
and starting timeline position. A desktop City test starts at 220 seconds and
crosses the authored loop at 224 seconds, returning to 10.666 seconds. It streams
three distinct samples (125, 171 and 482), including six overlapping file streams
at the loop. Runtime bank index/layout generation reads no sidecars. The decoder
still reads only original compressed packets.

Original and virtual captures have identical onset, duration and loop update.
Their maximum mixed-output difference is two PCM16 steps, with RMS difference
0.634 steps. The original one-step comparison failed and remains recorded;
this is not bit-exact mixed audio. Peak adapter PCM is 98,304 bytes, excluding
decoder, FMOD and capture memory. Three UI regressions still pass their one-step
limit under ASan/UBSan. The later native results are recorded above.

City's original WAV loading flags request whole samples, even when the adapter
uses small decode windows. That control loaded about 129 MB of PCM. Both sides
of the streaming comparison therefore use streaming WAV flags; the private
control retains the original compressed payload byte for byte. No production
bank is changed. Evidence: `music-fmod-validation/city-loop-assessment.json` and
`music-probe-ui-regression/results.json`.

The cancellation-return control `lock-isolated-20260924-210353` also failed to
resume. Its body returned the actual `8002802d` error and released its semaphore,
but the caller stayed suspended after display-on, a normal PS-button press and
an AppMgr foreground request. It ran no MeP code and changed no firmware. Verified
recovery `recovery-20260924-211040` matches all five current player-file hashes.
Changing the syscall return code does not solve the observed suspension path.

## Kernel return observer — 21:05

The no-decoder control `lock-isolated-20260924-205349` returned from its kernel
body and released the session semaphore successfully. An independent, bounded
kernel observer then recorded process status 3 and the caller thread in
`SCE_THREAD_SUSPENDED` (`0x100`). Both remained suspended after display-on and a
normal AppMgr foreground request. The foreground request preserved the original
process owner; it did not replace the app. The observer finished normally.

This locates the failure after the body and semaphore release. It does not show
a decoder deadlock or establish why normal process resume failed. No thread
flags were modified. Recovery `recovery-20260924-210317` verified a reboot and
all five current player-file hashes. A further control tests returning the
actual mutex cancellation code, rather than substituting zero; its failed result
is recorded above. Decoder transport and production audio are unchanged.

## Runtime layout generation and return diagnostics — 20:45

The reusable `vnz_vorbis_layout.h` builder now generates the remaining virtual
PCM metadata directly from an original bank and its runtime index. It reads no
compressed payload and allocates no virtual PCM. All six banks (4,969 samples)
pass ASan/UBSan and I/O-failure cleanup checks. Five UI layouts are byte-identical
to the earlier Python-generated plans. The music bank's 2.74 GB guarded view
needs about 1.70 MB of retained prefix/suffix metadata, plus its small range table.

Three desktop streaming comparisons now pass with the layout directory empty:
no source, seek or layout sidecars, matching onset, and at most one PCM16 step
of difference. The native ARM test also passes with the same generator and
loaded-FMOD setup lookup: 150 sources, two borrowed setups, one sample decoded,
19 reads / 75,296 compressed bytes and a 16 KiB PCM window. Its layout directory
does not exist. The combined Venezia test also passes capture and cleanup:
40 client requests in 394,335 us. After alignment, both native captures differ
from the fresh original by at most one PCM16 step, with silent unmatched tails.
Onsets differ: ARM is 1,024 frames earlier and MeP 1,024 frames later (21.333 ms),
so this is not a timeline-identical result. The MeP provider was cleared by
verified reboot `recovery-20260924-204751`; all five player-file hashes match.
This removes a preparation dependency from the experiment, not from the shipping
game yet. Audio comparison: `native-runtime-layout-comparison.json`.

The tokenized no-reset control does not yet establish safe syscall retry. Its
baseline completes both requests exactly once. Both positive-return and
zero-return deferred variants have failed to return after suspension; both were
recovered by software reboot, with player-file hashes verified. A continuously
ticking user thread also prevented an explicit display-off test from reaching
the cancellation path, so that run is not a successful resume test. Further
diagnostics isolate the return from the kernel body and release of the session
gate. No deferred-cleanup change has been applied to the decoder bridge.

Evidence: `layout-validation/results.json`, `layout-fmod-validation/results.json`,
`lock-isolated-20260924-203419`, `lock-isolated-20260924-204114`, and verified
recovery `recovery-20260924-204454`. Production files remain unchanged.

## Earlier checkpoint: native metadata, sustained decoding and suspend findings — 20:26

The manual power cycle was verified at 19:58. Subsequent completed probes have
rebooted cleanly and verified the current executable, both saves, settings and
graphics configuration. The latest audit is `recovery-20260924-202348`.

The runtime original-bank index and setup lookup in the loaded native FMOD
module now pass on hardware, including the combined Venezia streaming path.
The native guard128 layout decodes only the requested sample instead of four:
19 compressed reads / 75,296 bytes, versus 23 / 85,664. These differ from the
desktop read counts. The combined MeP run makes 40 client requests in 392,358 us,
down from 50 / 489,709 us. Its actual AUDIOOUT capture has the same onset as a
fresh original-bank control (frame 17,920), differs by at most one PCM16 step,
and has a silent unmatched tail. Earlier ARM captures matched after alignment
but had different onsets. Source, seek and setup sidecars are no longer read by
this path; virtual PCM layout metadata still needs host preparation.

Refreshing all idle timers outside timed decode windows lets the four-voice
full-track run finish cleanly. `mailbox-isolated-20260924-200814` produces a
26,528,136-byte capture identical to the scalar reference, passes all 1,628
output windows, and completes both paired resets and all cleanup. Total decode
time is 75,124,387 us; p95 is 55,649 us and maximum is 67,020 us. This exercises
four independent copies of one track, not four distinct authored music layers.

The passive lifecycle observer confirms that VitaCompanion's standby inhibitor
does not prevent display-off process suspension. Both explicit display cycling
and an idle observation recorded suspend/resume events and then unregistered
cleanly. In the idle case, the first stop event arrived 14.750 seconds after
startup; the timer can predate startup, so this does not identify its configured
timeout.

A separate no-reset control isolates the cleanup failure from decoding. Its
normal media-counter/PLS-mutex sequence succeeds. With a forced display-off,
the same mutex returns `THREAD_SUSPENDED` immediately after the media counter
is released. This control never patches firmware, maps a decoder or invokes
MeP. Its kernel log then records a second invocation on the same thread, despite
one user call; the second mutex attempt succeeds and the user returns normally.
This suggests syscall replay on resume. A tokenized control is testing how to
resume only the cancelled phase, without repeating the entire operation.

These findings explain a reproducible suspension path; they do not establish
safe decoder suspend, exit or shared media ownership. The experimental bridge
still must not replace production audio. Evidence includes
`native-mep-index-guard-comparison.json`, `lifecycle-isolated-20260924-201347`,
`lock-isolated-20260924-201835` and `lock-isolated-20260924-202106`.

## Earlier checkpoint: direct metadata and lifecycle diagnostics — 18:35

The device is reachable with NOSLEEP enabled, but recovery from the retained
18:11 probe has not been confirmed. A further three-minute network watch saw
no offline-to-online transition. No new app was launched or destroyed, and the
recovery marker remains. The previously requested manual power cycle is still
pending confirmation.

A read-only audit at 18:34 confirms the executable, both saves, settings and
graphics configuration still match the current 17:49 baseline. It does not
establish reboot recovery and deliberately leaves the marker intact.

`vnz_vorbis_index.h` now reads original-bank sample ranges, format, setup
checksums and seek tables without generated source metadata. The reusable C
parser uses callback-based I/O, a 4 KiB cache and bounded allocations; it skips
compressed payloads. Across all six owned banks, all 4,969 samples and 22,366
seekpoints match the independent Python reference. ASan/UBSan tests cover
truncation, invalid ranges/seeks, I/O failure and offsets above 4 GiB. It also
compiles with the Vita toolchain.

Three desktop FMOD streaming captures using this index pass with source/seek
sidecars absent: identical onset and at most one PCM16 step from original output.
The native probe combines it with setup lookup in the loaded FMOD module and is
built in `virtual-native-index-build/`. Hardware validation is pending. Virtual
PCM layout metadata (`map.bin`, `prefix.bin`, `tail.bin`) still needs host
preparation; this is not yet a complete on-device importer or production switch.

A separate lifecycle observer now builds without any media access or firmware
changes. It records process events in memory and flushes them after unregistering
the callback. Its idle test can compare the existing standby-only inhibitor with
ticks that also prevent screen-off. The screen-off timer is a hypothesis, not a
confirmed cause of `THREAD_SUSPENDED`. Optional bridge diagnostics also record
thread/process state before and after media unlock and reset preparation. Both
diagnostic paths await recovery before testing.

Private evidence: `index-validation/results.json`, `index-fmod-validation/results.json`,
`probe-lifecycle-build/`, `probe-syscall-lifecycle-build/`. Hardware result manifests
now include the 18:08 repeated-session success and the failed 18:11 shutdown;
reset/I/O controls do not count as decoder-image validation.

## Long-session failure and local follow-up — 18:20

The four-voice full-track syscall run `mailbox-isolated-20260924-181142` passes
all audio comparisons: the complete downloaded PCM is byte-identical to the
reference, and all four voices agree. Its 1,628 batches take 75.17 seconds total,
with a 67.47 ms maximum and no missed output-window budgets. Shutdown fails:
after releasing the process-suspend lock, the reset preparation event returns
`0x8002802d` (`THREAD_SUSPENDED`). The kernel retains the allocation; the app was
not destroyed. Software reboot was acknowledged but no restart was observed.
A manual power cycle is pending. This remains a failed lifecycle test.

The failure occurs after `unlock_suspend` and before firmware restoration can
finish. Next investigate process suspension and the ordering of reset/restoration
relative to that unlock. The successful short sessions do not establish a safe
long-running service, and this result does not prove the cause of older stalls.

Two local improvements are ready for later hardware validation. Virtual
128 KiB gaps aim to prevent the three neighboring decodes seen in native
real-time read-ahead. The desktop guard test decodes only the selected sound,
reading 54,816 compressed bytes in fourteen reads; the native performance effect
is not yet measured. Three forced-streaming ASan captures, including a layered event, preserve
onset and differ from original output by at most one PCM16 step. These are
virtual gaps, with no additional PCM stored on disk.

The native FMOD image also contains the required Vorbis setup packets.
`vnz_vorbis_setup.h` adds a bounded, platform-independent lookup for its 32-bit
records. All 32 discovered native packets match the owner's desktop reference
byte for byte through the C lookup. ASan/UBSan checks cover pointer/range bounds,
unaligned regions, conflicting records and mutable runtime cache fields. The
native probe preloads the bank's unique checksums before playback and borrows
the loaded library's packets; it is built but not yet tested on the Vita.
It removes setup-sidecar preparation for that path, while bank-layout/range
metadata still needs an on-device implementation.

## Session lifecycle checkpoint — 18:10

The standalone reset omitted the process preparation event that acquires the
mutex released by resume. An opt-in paired sequence (`0x200`, `0x400e`,
`0x1000e`) passes both a reset-only control and real decoding with zero return
codes, removing the previously tolerated `0x80028165` unlock error.

`VNZ_PROBE_SYSCALL` moves the long session out of kernel module startup. A small
user module loads after the provider and resolves its strong syscall import.
The kernel copies and validates the descriptor, restricts the session to its
owner process, and serializes entry. The original weak import did not work
when the provider loaded after the executable; its I/O-only control required
a reboot and never accessed Venezia.

Eight successive sessions now pass on one provider: each decodes the stereo
UI fixture, joins its worker, restores firmware and clocks, and releases its
mappings. All eight output checksums match; the final complete PCM matches the
independent scalar reference. Sixteen paired resets return zero. Native
real-time FMOD playback through the syscall path produces a byte-identical WAV
to the earlier verified direct-MeP capture, with Vita AUDIOOUT and a separate
mixer thread. Evidence: `mailbox-isolated-20260924-180811/`,
`native-virtual-mep-bank-stream-realtime-20260924-180932/`, and
`native-syscall-realtime-comparison.json`.

The syscall provider remains resident. Both normal unload and explicit library
unregistration returned `MODULEMGR_IN_USE`, including after the client process
exited and a diagnostic reported zero importers. Tests therefore reboot after
the completed session and verify all current player-file hashes. The provider
holds no decoder buffers or firmware changes while idle. This does not yet
solve process exit during active work, suspend/resume, or safe ownership among
media clients; this transport remains confined to the independent probe.

## Direct-bank and streaming checkpoint — 16:21

The new separate `vnz_vorbis_fsb` library takes exact-read and job-executor
callbacks, source metadata and setup headers. It has no FMOD, Vita address or
stdio dependency. Per stream it keeps a 4 KiB compressed cache, 64 KiB job
request and 16 KiB PCM window. Retaining unconsumed packets and cross-block
prefix lookahead avoids repeated compressed file reads. All 182 fixtures match
independent scalar PCM under ASan with the MeP allocator, including unaligned
reads, I/O failures, truncation and logical source offsets above 4 GiB.

Original FSB seek-table entries match the cumulative output **after** their
referenced packet. Restarting at that packet supplies preroll for output at the
entry's frame. The adapter adjusts EOS granules relative to the restart origin.
Indexed seek boundaries and tail trimming pass all 182 fixtures. Seeking near
the end of the 138-second Badeline glitch sample reads only 7,614 compressed
bytes in the host test. Authored FMOD loops and in-game seeks remain untested.

`bank_sources.py` emits private range/seek metadata and can extract setup headers
from the owner's PE FMOD library. This is still host preparation; automatic
on-device metadata discovery/setup import remains work for production. No audio
is re-encoded. Native direct-bank streaming passes through real FMOD callbacks
and Venezia, including virtual offsets above 2 GiB. The tested sound reads
54,816 compressed bytes in fourteen file reads and produces byte-identical WAV
output to bounded ARM, with the same original onset and at most one PCM16 step
of difference. That comparison uses paced non-real-time output.

An opt-in fast Huffman path removes two general-purpose far bit-reader calls
for bounded short first-table codes. All 182 ASan fixtures match. Native ui-0121
RPC time improves from 616,273 to 598,823 us at 166 MHz. At 333 MHz, the complete
138-second track falls from 18,406,626 to 17,683,564 us (about 3.9%). The bridge
restores the original 166 MHz setting on completed shutdown. Optional SIMD
window/MDCT candidates did not show useful improvements and remain disabled.

A four-stream retained-service test decodes four copies of that complete track
with independent overlap state and shared codebooks. All voices match, and the
complete stream-zero PCM matches the independent host reference. Across 1,628
window batches, median decode time is 45.0 ms, p95 55.7 ms and maximum 67.0 ms,
with no missed 85.3 ms full-window budgets. Total decode time is 75.13 seconds;
opening all four streams takes 93.0 ms. Disk output/hashing are outside the timed
regions. This measures four identical preloaded sources, not arbitrary live
game voices. Worker join, unload, firmware restoration and clock restoration
pass. An FTP capture timeout was recovered separately and is preserved in the
result's `capture_retry` record; it was not a coprocessor/lifecycle failure.

Real-time-output original and direct-MeP captures also have identical onset
(frame 17,408) and at most one PCM16 step difference across the captured sound.
The final probe selects Vita AUDIOOUT (output 18) and records 303 DSP callbacks
on FMOD's mixer thread, distinct from the main thread. The original capture's
extra 512 frames are silent. Production integration still requires dependable media
ownership, suspend/exit handling, sustained layered music and authored loops.
The earlier long-run shutdown stall remains unexplained despite later clean
runs. No production executable, bank, save or setting was changed.

Private evidence: `fsb-stream-validation/`, `direct-fmod-validation/`,
`native-direct-comparison.json`, `native-realtime-verified-comparison.json`,
`mailbox-isolated-20260924-160732/` and the `native-virtual-*-realtime-*` captures.

## Bounded transport checkpoint — 15:32

The reusable setup API shares prepared codebooks between decoders. All 182
fixtures, each with eight interleaved job streams and two passes, pass ASan after
this change. The eight-stream hardware fixture fell from 3,463,325 to 1,973,772
microseconds (43% shorter), with arena peak falling from 1,131,008 to 547,088
bytes (52% smaller). This controlled correctness workload includes repacking
and hashing; it is not proof of eight real-time voices.

The retained service passes successive RPCs with the same private mapping.
The isolated user/kernel mailbox then passed 29 client requests for `ui-0121`,
with complete PCM identical to the host scalar reference and full cleanup.
Its shared request/reply ownership is serialized by a user semaphore. Each
side owns separate cache lines; data is published before its sequence number.
An outstanding call keeps the dedicated user thread and CDRAM allocation alive.

`bounded_fixture.c` keeps a 16 KiB PCM window and 64 KiB request buffer. It still
holds the entire compressed fixture on ARM. Sequential and arbitrary byte reads,
backward replay, and end boundaries match independent PCM under ASan, including
the complete 138-second Badeline glitch layer. Native bounded ARM streaming
matches original FMOD onset, with at most one PCM16 step of difference.
`native-virtual-mep-bounded-stream-20260924-152325` connects those callbacks to
the persistent MeP transport. Its 74.7 ms startup delay remains a limitation.
These are paced non-real-time mixer captures, not gameplay measurements.

The long hardware run `mailbox-isolated-20260924-152516` decoded all 6,632,034
stereo frames of that Badeline layer. All 26,528,136 output bytes match the
independent host reference. It made 1,630 client requests, with 36,152,240 us
total RPC time and 46,965,977 us in the kernel service loop including ARM file
output/control. However, its user app never reported thread return/unload after
the bridge logged successful patch restoration, memory release and unmapping.
This is a failed lifecycle test despite correct audio. A cold reboot was
requested and observed offline then online; the private progress note tracks
integrity verification. No app destroy was issued during unresolved shutdown.

An optional IVC2 window multiplication kernel now builds as
`decoder-mep-service-window`. All 182 fixtures match scalar output under the
host ASan model. The ui-0121 hardware service test also passes exact PCM and
cleanup, with 612,924 us versus the earlier 616,273 us control. That roughly
0.5% difference is too small to establish a useful improvement. It is disabled
by default. Its two-lane signed high product preserves Tremor's rounding.

Private evidence is under `work/venezia-vorbis-20260924/`, including
`shared-setup-validation/`, `bounded-window-validation/`,
`window-model-validation/`, `native-bounded-mep-stream-comparison.json` and
the per-run logs. Direct original-bank packet reads, indexed seeking, sustained
multiple music layers, proper media lifecycle and game integration remain.

## Current device state

The current player baseline is `player-baseline-20260924-174916/`, referenced by
`current-player-baseline.txt`. Its audit found save 0 had changed since the
earlier snapshot; it preserves that newer file without writing to the Vita.
The executable, save 1, settings and graphics configuration matched the earlier
baseline. All coprocessor runs use the separate `VNZP00001` app. The earlier
long-track mailbox shutdown required recovery as described above. No executable
restoration is pending; old save snapshots must not replace the current files.
Sleep is inhibited during active testing.

The corrected `ksceIoSyncByFd(log_fd, &status)` passed an I/O-only control in
`io-isolated-20260924-140218/`. The earlier owned-stack run, 140244, then stalled
before opening shared memory returned. That veneer switched SP into a range
before a firmware open helper performed cache maintenance over that same range.
It has been retired by hash in the runner's `rejected-images.json`.

The revised wrapper opens disjoint code/RPC, stack and workspace regions while
on the firmware stack. It switches to the returned private stack mapping only
around decoding and restores the firmware stack before closing any region.
Runs 142942 through 143740 all passed. This corrects the identified ordering
problem; it does not establish the cause of the older pre-stack failures.

A runner must leave an unfinished kernel call's process and allocation alive.
Never destroy that app: MeP may still be using its memory. The reboot marker
blocks subsequent launches until recovery is confirmed. Historical eboot-
swapping runners and `recover-device.py` must not be reused.

The unchanged playable executable is archived at
`smoke-20260924-031117/original-eboot.bin`, SHA-256
`57878393b0466d60bf597dcd279a2fd65b8794623ef2c6f9647a99fe67fcf5ae`.
The Reflection build was handed back before this experiment and remains in
`work/reflection-boss-20260924/candidate-shipping/`; see the
[Reflection report](perf-reflection-boss-2026-09-24.md).

## Hardware established so far

Research used VVNZRunner commit `62c46c234212346f1309b6463d1d062c5d762245` and
mepsdk commit `dd639d89078ac9d1238e06068edfcde384947f33`. The upstream runner was
not loaded: its module-stop path lacks cleanup for persistent callbacks and
firmware patches. The local standalone bridge instead restores its temporary
thunk and mapping before a successful synchronous invocation returns.

The read-only capability probe established CodecEngineWrapper module NID
`c79aa393` and Avcodec NID `f180f731`, and confirmed the MeP image mapping and
memory helper signatures on this Vita. Firmware reports 3.73, which may be
spoofed; module fingerprints guard the private offsets. Firmware dumps stay in
the ignored local work directory.

The scalar hardware test in `smoke-20260924-030843/` passed:

```text
exec=00000000 words=565a4e31/aabbcce4/00000002/00000007
SMOKE PASSED
patch restored=1
release=00000000
unmap=00000000
unload=00000000 stop=00000000
```

This verifies execution, far constant access and shared-memory roundtrip. It
does not verify Vorbis decoding. The bridge also observes a framework mutex
release error after the hardware reset; only the inspected
`suspend=0 / resume=80028165` combination is tolerated. This needs a proper
service lifecycle before use alongside the game or other media clients.

The SIMD image that hung had its VLIW function at `0x2000107e`, because the linker
merged `.vtext` into `.text`. MeP's VLIW64 branch rounds down to an eight-byte
boundary. That is a likely cause, not a hardware-confirmed diagnosis. Both
linker scripts now preserve an aligned VLIW section. The new preflight and nine
corruption tests reject misaligned functions/sections, merged core/VLIW entry,
bad mappings and malformed tables. Corrected smoke and decoder images pass.
The corrected SIMD code passed on the device in
`smoke-isolated-20260924-073322/`. Both signed product high words matched
(`10000000`, `fc000000`), RPC returned in 99 microseconds, and patch restoration,
memory release, unmapping and module unload all succeeded. This validates the small SIMD calculation. The full decoder with optional
overlap SIMD subsequently passed the tests recorded below.

The full-decoder harness now builds a separate `VNZP00001` app package so future
decoder tests can avoid replacing Celeste's executable. It is installed. Its
decoder branch uses writable shared-memory mapping and
publishes/invalidates the complete arena and PCM allocation, following the
runner's writable-buffer protocol. A complete mono decode verified this path.
The scalar smoke branch is preserved.

`decode-isolated-20260924-073408/` decoded the original `music-0001.vvp`: 856 mono
frames at 48 kHz, all 1,712 PCM bytes identical to the host scalar reference.
The MeP arena peak was 108,592 bytes. RPC took 123,000 microseconds including
header/setup decoding, sample decoding, PCM hashing and teardown; this tiny
sample does not establish sustained throughput. Cleanup and executable checks
passed. `decode-isolated-20260924-073456/` is the failed stereo `ui-0000.vvp`
attempt; its last bridge log is the RPC invocation, without a return.

After recovery, `decode-isolated-20260924-121314/` decoded `ui-0000.vvp`:
41,600 stereo frames, all 166,400 PCM bytes equal to the host reference, FNV
`2c1c9693`, arena peak 125,808 bytes. The traced RPC took 666,094 microseconds.
`decode-isolated-20260924-121353/` repeated that fixture eight times with setup
retained, taking 4,335,600 microseconds. Each pass checked its frame count;
the final pass's complete PCM matched the host reference. Both runs restored
patches, released memory, unloaded the module and verified Celeste's eboot.

The incremental estimate `(T8 - T1) / 7` is 524,215 microseconds per 866,667
microseconds of audio, about 1.65 times real time for this fixture. This includes
trace overhead and repeated packet/output processing; it is not a production
audio deadline, a multi-stream result, or an ARM-versus-MeP comparison.

`decode-isolated-20260924-121426/` stalled before reset returned, with no
`executing entry` line. This establishes a bridge lifecycle failure distinct
from the original unexplained stereo RPC stall; it does not identify its root
cause or prove that tracing fixes either issue.

After recovery, `decode-isolated-20260924-122811/` repeated the public-workspace
control with finer reset logging: exact PCM, 666,104 microseconds and successful
cleanup. `decode-isolated-20260924-122901/` then decoded the same stereo fixture
using the private workspace in **254,983 microseconds**, with identical PCM and
successful cleanup. Arena peak remained 125,808 bytes. This is a measured 2.61x
reduction in that cold fixture's total RPC time, not a sustained multi-stream
result.

The next eight-pass private attempt, `decode-isolated-20260924-122930/`, lost
network access before logs were retrieved. Its logs were empty after recovery.
That attempt provided no warm private timing. Several earlier sessions had two
passing launches before a later failure; this pattern does not establish a root
cause. Later measurements with the corrected owned stack are below.

### Corrected private-stack runs

All eight runs returned exact final PCM, restored the firmware patch, released
and unmapped their allocation, unloaded the bridge, and verified Celeste's
executable unchanged. Full paths and hashes are in `hardware-results.json` and
`stack-v2-builds.json` under the private work archive.

| Run suffix | Build / fixture | Passes | RPC microseconds | Stack peak bytes |
|---|---|---:|---:|---:|
| 142942 | Traced scalar / music-0001 | 1 | 71,830 | 5,476 |
| 143018 | Traced scalar / ui-0000 | 1 | 258,915 | 4,004 |
| 143052 | Traced scalar / ui-0000 | 8 | 1,519,058 | 4,004 |
| 143150 | Traced IVC2 / ui-0000 | 1 | 256,650 | 4,004 |
| 143320 | Scalar / ui-0000 | 1 | 258,650 | 3,996 |
| 143436 | Scalar / ui-0000 | 8 | 1,516,479 | 3,996 |
| 143659 | IVC2 / ui-0000 | 8 | 1,499,585 | 3,996 |
| 143740 | IVC2 / ui-0121 | 1 | 561,349 | 3,996 |

For the scalar ui-0000 control, `(T8 - T1) / 7` is 179,690 microseconds for
866,667 microseconds of stereo audio, approximately 4.82 times real time.
The eight-pass IVC2 result is 1.1% shorter than scalar; more demanding kernels
still need profiling. These timings include harness work and do not establish
a production deadline, ARM submission cost, or concurrent music throughput.
The larger ui-0121 fixture contains 109,600 stereo frames (438,400 PCM bytes).
Its arena peak is 125,968 bytes, versus 125,808 for ui-0000.

## Decoder validation

Tremor commit `820fb3237ea81af44c9cc468c8b4e20128e3e5ad` supplies fixed-point
Vorbis synthesis; libogg 1.3.5 supplies its bit reader. Original BSD licenses
and a record of local modifications are retained. The packet API contains no
FMOD, filesystem or Vita types. The freestanding runtime supplies a bounded
arena and the C operations needed by the decoder.

The fixture extractor reads compressed packets from the owner's original banks
and reconstructs their omitted headers using the owner's FMOD setup table.
It does not transcode audio or distribute the extracted codebooks. The original
test set covers all 150 UI samples plus 12 effects and 12 short music samples.
A second set adds eight complete stereo tracks: City piano, both Badeline fight
layers, the Reflection fall, Reflection B-side, Temple eyeball, a Farewell synth
layer and Farewell's finale. Those eight total 1,349.21 seconds of audio.

| Check | Result |
|---|---|
| Host packet decoding | All 182 fixtures pass exact frame counts |
| Fragmented reads and restart/replay | Byte-identical to full reads for every fixture |
| MeP allocator/runtime on host with AddressSanitizer | All 182 pass, byte-identical PCM |
| Optional overlap call sites under host model/ASan | All 182 pass alignment/disjointness checks and PCM equality |
| Independent floating libvorbis reference | Maximum difference 2 PCM steps; highest fixture RMS 0.236583 steps |
| Scalar MeP build, repeat-capable harness | 83,966 bytes text+data; image maps 88,072 bytes |
| Experimental IVC2 MeP build, repeat-capable harness | 84,364 bytes text+data; image maps 88,488 bytes |
| Full hardware mono decoder | One small sample passes exact PCM and cleanup checks |
| Full hardware stereo decoder | Traced single-pass and eight-pass runs pass; final PCM exact |
| Private workspace | Exact PCM; scalar warm fixture estimate 4.82 times real time |
| Owned 64 KiB stack | Corrected order passes eight launches; measured peak at most 5,476 bytes |
| Repeated service startup | Eight consecutive corrected launches pass; older failures not fully explained |
| Overlap SIMD timing | Exact PCM; eight-pass fixture RPC about 1.1% shorter than scalar |

The host arena's peak live allocation is 113,872–131,376 bytes. That is measured
on a 64-bit host, not MeP, and excludes stack use, allocator metadata, input and
output buffers. Upstream allocation failures are not comprehensively handled.
The hardware harness decodes one small trusted fixture into a bounded PCM
buffer. Its one-to-eight-pass extension now passes the stereo fixture with
setup retained.
A persistent multi-stream service has not been implemented.

The optional IVC2 overlap-add uses packed signed 32-bit lanes and direct
coprocessor loads/stores. Disassembly confirms actual `cpadd3.w` instructions
and some paired scalar address arithmetic. It stays opt-in. No speedup is
claimed from the host model or compiler output, and the expensive MDCT/window
paths are not yet vectorized.

An opt-in `VV_MEP_PRIVATE=1` experiment separates the public code/RPC region
from a private arena/input/PCM workspace, using the runner's private-memory
helpers. Its hardware result is recorded above. `VV_MEP_STACK=1` reserves a
separate 64 KiB stack at `0x20030000` and records original SP and deepest observed
write in the RPC result. Its first ordering stalled as described above.

The revised wrapper opens three disjoint regions while still on the firmware
stack: public code/RPC below `0x20030000`, private stack up to `0x20040000`, and
workspace above it. The assembly veneer uses the returned stack mapping only
around `vv_fixture_decode`; it restores the firmware stack before any mapping
is closed. Scalar, traced, SIMD and public-control builds pass ELF validation.
Three fixture comparisons at one/eight passes pass AddressSanitizer on the host
after separating the parser from firmware mapping. Those six host checks do not
emulate stack switching. The revised `*-stack-v2` images also pass the separate
hardware tests above; the runner rejects the three old owned-stack image hashes.

## FMOD adapter finding

Venezia execution alone will not make FMOD use this decoder. The installed
Skyfish release module is FMOD 1.10.19. Its `RegisterCodec` export and 1.10 codec
descriptor layout were inspected locally; that descriptor lacks the leading
API-version field present in newer SDK examples. The native observer builds,
but has not run on the Vita.

A separate observer ran against the owner's desktop FMOD 1.10.20 through
Rosetta. Its custom codec was registered at priority zero and always declined
input. The unknown-file control called it once. Opening an original FSB called
it once for the outer container; playing an internal subsound did not call it
again. Loading original Studio banks and playing `event:/ui/main/rollover_up`
produced zero codec callbacks throughout.

This establishes that public codec registration alone does not redirect the
observed Studio bank playback. It does not yet establish the corresponding
native 1.10.19 behavior. Integration needs a separately verified internal
adapter or another demonstrated FMOD mechanism. Preserve the existing native
mixing, authored events, seeking and loop behavior when investigating it.

### Virtual bank through public file callbacks

`tools/venezia-vorbis/studio_virtual_probe.c` now demonstrates another mechanism
on desktop FMOD 1.10.20. It preserves the event metadata while exposing a PCM16
FSB through `SetFileSystem`. Requested sample bytes are decoded from the original
compressed packet fixtures by the reusable decoder. It writes no PCM bank and
does not modify the installed assets.

Nine UI event comparisons are audible and differ from the original FMOD mixed
output by at most one PCM16 step. The virtual sample boundaries are aligned to
FMOD's 2048-byte physical reads. For `rollover_up`, this eliminates three
unnecessary neighboring decodes and reduces the host callback's PCM cache peak
from 1,075,200 to 4,480 bytes, with identical rendered output. The complete UI
view has 131,448 bytes of metadata; its virtual PCM payload is never stored.

A synthetic 2,187,753,472-byte view tests FMOD file sizes and sample reads above
2 GiB without allocating that gap. Its output matches the normal-offset view
exactly. A forced-streaming `button_select` test at those offsets also passes
AddressSanitizer and matches an original-Vorbis streaming control within one
PCM step, with equal onset and duration. Both streaming controls require paced
updates to give FMOD's asynchronous open worker time; an unpaced run produced
silence and is not counted as a playback success.

Those are desktop results. The prototype still caches each requested sound in
full (438,400 PCM bytes in that streaming example) and uses extracted packet
fixtures. PCM cache metrics exclude decoder state and FMOD memory. Native and
Venezia integration results follow below. Direct original-bank packet access,
bounded FMOD decode windows, authored loops, arbitrary seek/preroll and
simultaneous real-time voices remain unverified. The original music bank would expose about 2.47 GiB
of PCM; the high-offset desktop check addresses one concern, not the native
library's complete limits. See the [probe instructions](../tools/venezia-vorbis/README.md)
and private `virtual-ui*/` results.

### Native FMOD and Venezia callback results

The independent native app uses the installed release FMOD 1.10.19. The first
capture attempt exposed Vita's existing `freopen` limitation; explicit FILE
streams fixed logging. The native WAV writer then returned FILE_NOTFOUND during
initialization. The probe now records a bounded master-DSP buffer without file
I/O in the mixer callback, and writes its PCM16 WAV through newlib afterward.
This capture route also passes an original/virtual desktop comparison.

| Native case | Actual mixed-output result |
|---|---|
| Original Vorbis `rollover_up` | Non-silent reference capture |
| ARM adapter, aligned PCM view | At most one PCM16 step from original |
| ARM adapter, virtual offsets above 2 GiB | Byte-identical to aligned view |
| MeP decoder invoked inside FMOD file callback | Byte-identical to ARM adapter |
| Original Vorbis forced-streaming `button_select` | Non-silent streaming control |
| ARM whole-sample streaming adapter | Starts 21.333 ms late; after alignment, at most one PCM step different |
| MeP whole-sample streaming adapter | Starts 704 ms late and truncates the quiet tail; rejected as equivalent playback |

The short-sound MeP invocation decoded 1,120 stereo frames in 73,700 us of RPC
and completed patch restoration, memory release and module unload. Native
original/ARM comparison is `native-original-aligned-comparison.json`; native
streaming comparisons are `native-stream-comparisons.json`. Completed captures
are under `native-virtual-*/`. A run's `status=passed` means its capture and
cleanup checks passed; the separate audio comparisons reject the cold MeP
streaming result. No gameplay performance claim follows from these tests.

### Bounded jobs

`include/vnz_vorbis_jobs.h` and `jobs.c` add OPEN, DECODE, RESTART and CLOSE jobs
with eight generation-tagged stream handles. Input and output are each limited
to 64 KiB, with no pointers in the wire format. A full output buffer leaves the
remaining packets and pending PCM for later jobs. Decoder setup persists across
jobs. The worker executes jobs serially; it is not an eight-core scheduler.

All 182 fixtures pass eight interleaved streams and two passes against the
packet driver's full PCM under AddressSanitizer with the MeP allocator. This
includes the eight long tracks. Truncated batches are rejected before modifying
decoder state, and closed handles are rejected. Results are in
`bounded-job-validation/results.json`.

`decode-isolated-20260924-150153/` also passes the eight-stream job fixture on
Venezia: stream zero's complete PCM matches the host, all stream hashes agree,
arena peak 1,131,008 bytes, stack peak 4,372 bytes, full cleanup succeeds.
Its 3,463,325-us RPC includes eight cold setups, intentionally small output
buffers, repacking and hashing. It is a correctness control inside one RPC,
not proof of eight simultaneous real-time voices. A separate retained-state
service and multi-RPC control are now being tested; the FMOD adapter still uses
the one-shot whole-sample backend.

## Remaining work

1. Validate syscall replay and deferred cleanup after process suspension. The
   idle-timer-controlled long run passes; manual suspension is still unsafe.
2. Replace the experimental reset-based lifecycle with proper media ownership,
   cancellation and suspend/resume cleanup.
3. Profile expensive decoder stages and measure ARM submission/cache cost,
   memory and worst-case deadlines before further SIMD or V-Thread scheduling.
4. Extend runtime layout playback validation beyond the UI bank. Metadata for
   all six banks now builds without host preparation; runtime source metadata,
   native setup lookup and generated UI layout pass on-device.
5. Test authored loops, simultaneous streaming layers, bank unloading and
   sustained real-time music beyond the short native streaming capture.
6. Only then compare original banks with converted-bank gameplay controls and
   decide whether to switch. There is no production-bank migration in this work.

Build/API details are in [the library README](../src/venezia-vorbis/README.md).
Private evidence is under `work/venezia-vorbis-20260924/`, including
`post-refactor-results.json`, `long-results.json`,
`float-reference-results.json`, `post-trace-host-results.json` (all 546
post-instrumentation host checks pass), toolchain/build logs and codec logs.
