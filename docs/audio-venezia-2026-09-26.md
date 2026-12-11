# Venezia Vorbis throughput — September 26

The installed game retains the completed large-room optimizations and converted
audio. Original-bank playback is still confined to the isolated test apps.
The current experiment uses the packet planner and SIMD decoder at 222 MHz,
with larger buffers in the FSB adapter and FMOD file reader.

**Latest City result:** targeted sample cleanup completes fourteen deaths without
exhausting FMOD's pool. Original-bank run `game-audio-20260927-002153` peaks at
42,335,584 bytes (40.4 MiB), completes 6,267 decoder jobs, releases all callbacks
and recovers with protected files unchanged. Its converted control also passes.
This is one isolated movement test; effect-reload latency and other chapters
remain to validate before production use.

**Previous blocker:** original-bank City movement exhausted FMOD's 48 MiB pool.
The lifetime repeat `game-audio-20260927-000211` reaches 50,330,736 of 50,331,648
bytes after seven deaths, then reports sound-allocation errors and exits through
`Celeste.Audio.Update` with `ERR_INTERNAL`. Its converted control completes
fourteen deaths and peaks at 24,462,224 bytes. Both have verified recovery and
protected-file hashes. An earlier original-bank run, `game-audio-20260926-224758`,
crashed in an invalid virtual resource-release call; its relation to the pool
exhaustion is not established. Both failures remain excluded.

Desktop FMOD sample-load measurements rule out virtual padding as a resident
cost for the tested effects: guards of zero, 2 KiB and 128 KiB allocate exactly
the same amount. Footstep loads about 14.2 MB of PCM across its surface variants;
grab loads 8.5 MB. Unloading each returns to the baseline. This is desktop
evidence, not a native padding measurement. Streaming all effects avoids those
allocations but delays sounds by two seconds with the current music scheduling
settings, so that candidate is rejected. No asset or codec change was adopted.

An isolated residency candidate now tracks successful sample-load references
and considers only loaded, idle effects. It bounds FMOD queries, preserves
music/ambience, and never cancels a loading event. This avoids spending the old
scan's budget on hundreds of descriptions without loaded samples. Mocked
ownership/state tests pass. Desktop FMOD also recreates five unloaded effects
with identical onset-aligned captured audio; the harness waits for sample loading,
so that result does not establish in-game reload latency. Evidence:
`resident-memory-host/`, `effect-stream-host/`, `effect-reload-host/`,
`effect-reload-brick-host/`,
`residency-policy-host/`, and `city-residency-20260927-001448/` under the work
directory. This candidate is not accepted for production.

The new City recordings start 16.192 seconds apart, leaving only 13.808 seconds
in common; their direct comparison remains failed. An independent comparison
against the existing complete desktop song references verifies all 720,000
frames in each recording, using one source offset and the unchanged control gain.
Original-bank correlation is 0.999999907660; every audible one-second window
exceeds 0.9999989. There are no detected silent gaps or repeated blocks. This
checks the recorded music bus, not effects or hardware output. Evidence:
`city-residency-source-proof-20260927-002153/`.

**Earlier long-session failure:** the quiet-provider ten-minute Temple original-bank
run `game-audio-20260926-195742` recorded one music-bank callback error and
correctly refused ordinary cleanup. It remains failed despite completing its
final 30-second recording and debug save. Reboot recovery and protected-file
verification passed. Its matched converted control passed. That callback failure led to the 32-slot candidate below. Neither run
continuously recorded the preceding nine minutes.

Focused repeat `game-audio-20260926-203341` reproduced a failed stream OPEN:
transport succeeds and the codec returns `VV_NOMEM`. The failed read starts
at byte zero of sample 523, `mus_lvl5_torcharp_reverse_loop`, with no underlying
source-read error. Repeat `game-audio-20260926-205900` adds counters under the
client gate and records `live=16 peak=16` at the rejected OPEN. This confirms
the sixteen-slot limit: `open_stream` rejects a full table before attempting
an arena allocation. The replacement stream needs an additional context at
the loop boundary. A matched five-minute converted control passed first.

A local 32-context candidate passes two complete scalar-reference replays per
stream in the bounded host arena, with 32 stereo contexts and a separate mixed
mono/stereo case. Peaks are 1,178,688 and 1,020,128 bytes within the existing
1,830,912-byte arena. This uses serial host synthesis and does not establish
native throughput. Rebuilding the selected 16-slot MeP image from the same
source is byte-identical; only `jobs.o` changes for 32 slots. Diagnostic and quiet
32-slot providers are built. Initial native checks pass exact replay through two
client generations, owner reclamation between decode calls, and all seven
deadlines for sixteen UI streams (1.873 seconds of decode time). All 32 contexts
also open, reproduce exact PCM and close, but that simultaneous workload misses
all seven deadlines (3.767 seconds for 2.283 seconds of audio). The extra slots
are not a promise of 32 audible real-time voices. Four full music streams also
pass exact PCM and all 791 deadlines (42.253 seconds, versus 42.195 previously).
These tests have verified recovery. The quiet provider also passes two complete
replays through successive client generations without creating a kernel trace.
The native queue is `slots32-native-20260926-210744`. Chapter and long-session
results follow below; wider gameplay and full-console sleep remain open.

Fresh native FMOD comparisons for this provider also pass and recover: UI
differs by at most one PCM16 step, and City music and the mixed music/UI case
by at most two steps after onset alignment. Evidence is
`file128-timing-banks-20260926-212458`. Three additional owner-exit attempts
missed their intended during-DECODE window and remain failed despite clean
recovery. A longer valid short-block workload now passes complete native replay
and an exit observed inside DECODE, followed by exact playback from a new client.
Evidence is `slots32-arm-exit-20260926-214445/results.json`; the accepted exit is
`worker-20260926-214550`. No delay was inserted, and the provider, decoder and
222 MHz MeP clock are unchanged. The synthetic workload also matches independent
libvorbis within one PCM16 step on the host.

The first five-chapter route completed its loads and recovery but failed its
music-meter gate: the diagnostic watcher missed Farewell's DLC music prefix.
That failed run and its reviewed captures remain archived. The isolated
`file128musicwatch` build corrects only that diagnostic path. Its fresh matched
chapter pair now passes: City → Temple → Summit → Farewell → City, with nonzero
stereo music in each chapter, all ten captures reviewed, and verified recovery.
The original-bank route completes 4,637 jobs at 222 MHz with zero callback errors
across all seven banks, joined callbacks and no retained streams or PCM. Evidence
is `layered-route-20260926-214853/results.json`.

The quiet-provider ten-minute Temple repeat now completes 25,017 jobs and clean
callback shutdown, with no bank errors or retained streams. The control observes
644.331 seconds after readiness and the original observes 646.524 seconds. Both
recover with protected hashes unchanged, and both final screenshots are reviewed.
Their direct 30-second recording comparison **fails**: the recordings begin
13.210667 seconds apart in the music, outside the comparator's 12-second search.
Their true overlap is only 16.789 seconds, below its required 20 seconds. That
failed comparison remains archived in `quiet-temple-20260926-215909`.

An independent check of all 720,000 original frames passes using complete,
hash-verified scalar sources, fixed converted-control layer gains and one common
source-time shift. Correlation is 0.9999999063; RMS error is 0.435 PCM16 steps
(maximum 5.584). Both layers have zero relative timing drift and preserve their
control gains within 0.1%. No missing silent intervals or repeated 400 ms blocks
are detected. The separate source proof is
`quiet-temple-source-proof-20260926-221245/content-proof.json`. This validates
recorded content, not initial event latency or continuous audio over the preceding
nine minutes. Median observed FPS is 46.2 converted and 44.9 original, with
recording medians 46.5 and 45.3; these are instrumented stationary observations.

Movement and Farewell checks are in progress. The first City control recorded
successfully but failed gameplay coverage because its input script did not climb
the starting wall. That failed coverage result remains excluded. The existing
climbing replay now produces fourteen respawns in the converted control. Its
original-bank counterpart crashed after seven, as described above. The recovered
music recording correlates 0.999582 over 548,480 overlapping frames, with no
silent dropouts detected; that diagnostic does not accept the failed gameplay run.
A matched lifetime pair confirmed the memory failure described above. Production migration remains blocked until
the remaining checks pass, including the still-untested full-console sleep.

Intermittent startup stalls are being investigated separately. Local candidates
narrow four ARM trampoline guards and the method code-generation guard so domain
allocation and metadata work do not run under the code-writing lock. The actual
cross-compiled functions pass 256 trampoline cases and 128 codegen cases under
Unicorn with mocked runtime boundaries and identical output. The combined runtime
changes two of 310 archive members and has built as isolated `file128guard2`.
It has not been deployed. Other broad guards remain; these tests do not establish
native deadlock freedom or a complete startup fix.

The recovered final recording from that failed native run still has aligned
Temple layers: both shift by the same 181,888 mixer frames against the control,
with a full-recording scalar-fit residual of 0.422 PCM16 RMS. This diagnoses
the final recording only and does not accept the failed run. A separate desktop
repeat covers 15,389,696 unshifted frames at 24 kHz (over ten minutes), including
two loops. Original and virtual banks differ by at most one PCM16 step, and all
callbacks release without errors. The desktop virtual run peaks at fifteen
PCM-owning files; it does not include the game's ambient-sound workload.

The selected settings are a 400 ms decode buffer, 2,000 ms scheduling lead,
128 KiB FMOD file buffer, and two 64 KiB PCM windows per stream. Current
stationary game comparisons against converted-bank controls are:

| Chapter | Original-bank repeats | Music correlation | Repeated 400 ms blocks |
| --- | ---: | ---: | --- |
| City | 3 passed | 0.999525–0.999533 | None detected |
| Mirror Temple | 3 passed | 0.9999976–0.9999977 | None detected |
| Summit | 3 passed | 0.9998498–0.9998513 | None detected |
| Reflection fight track | 3 passed | 0.9993918–0.9994103 | None detected |

City and Temple also pass independent layer timing checks. Every listed run
has reviewed screenshots, clean shutdown, verified recovery and unchanged
protected player files. These are music-bus recordings, not hardware-output
recordings or movement benchmarks. Earlier failures below describe superseded
settings and remain part of the evidence.

Summit's three captures use 4.019–6.251 seconds of decode RPC time per 30 seconds.
Recording FPS medians are 38.2, 37.9 and 38.0, against 38.45 for the converted
control. Capture phase differs between launches; decoder occupancy covers the
recorded interval, not an identical absolute position in the music event.

Reflection's three captures use 3.378–3.481 seconds of decode RPC time per
30 seconds. Recording FPS medians are 22.9, 23.0 and 22.7, against 23.0 for
converted audio. The corrected debug fixture enters boss-18 with the fight
track, but the player stands still and no boss attacks occur. Two preceding
converted-only attempts failed before readiness because the original fixture
omitted `OldStats`; both recovered and are excluded from audio results. The
replacement fixture passes the actual game's debug session entry method.

Farewell's final-room entry dialogue passes a separate **original-bank content
comparison**. The installed DLC bank is MPEG, verified by downloading it and
matching SHA-256 `5cef5477babb1914514878aa862a62b3aa50a1a6276969d1284e1f869f2689a1`.
Two native Vorbis captures match independent desktop FMOD playing the original
banks at correlations 0.9999999654 and 0.9999999593 across all 720,000 frames.
Both converted controls instead match desktop FMOD playing that MPEG bank above
0.99999996. Their cross-codec comparisons fail, reproducing the initial mismatch.
The original failed comparisons remain archived; their thresholds were not changed.

The desktop references use the actual room's authored progress 3, a 24 kHz
mixer and the selected 400/2000 ms buffers. Desktop original and virtual-bank
playback also match all 1,565,696 unshifted frames within two PCM16 steps.
The native recordings contain no detected repeated 400 ms blocks. These checks
validate recorded content, not event onset: the traced pair's inferred source
origins differ by about 215 ms (168 ms after matching each codec to its own
desktop reference), and the recording begins after the opening transition.
Those recordings did not establish onset; final-room traversal remains untested.

A subsequent event-triggered pair captures the opening transition. Recording
starts 6–13 ms after submission; the next Studio update occurs about 2.75 seconds
later in both modes, during level loading. The outgoing menu track remains
audible before a measured quiet gap. Comparing that entire mix with a reference
containing only the final-run track fails in both modes, and those results are
retained. After the gap, all 620,216 converted and 620,958 original frames pass
their matching-codec references at correlations 0.99999953 and 0.99999697.
The lowest audible one-second correlations are 0.99967 and 0.99891; the
thresholds are unchanged. Early dialogue ducking changes the gain.

At an eight-step PCM16 RMS threshold, the new track becomes audible on the
music bus 2.268 seconds after the Studio update in the converted control and
2.083 seconds afterward with original banks. Across the observed thresholds,
original playback starts 158–207 ms earlier, so this pair shows no added onset
delay from Vorbis. This is one stationary transition, not a general latency or
hardware-output guarantee. No audible repeated 400 ms blocks are detected;
both screenshots are reviewed and both runs recover with protected hashes intact.

The reusable library now builds with `VV_BUILD_TESTS=OFF`, without Celeste tools
or a Vita SDK. A separate consumer reproduces a complete independent PCM
fixture exactly. Its default test-enabled build and focused API/layout checks
also pass. The validated source has been copied into `src/venezia-vorbis`;
the installed production executable and audio assets have not changed.
The standalone source also builds the MeP image and Vita modules without
Celeste's probe tree. Their complete binaries match the selected image and
the tested provider without logging byte for byte. A separate Vita consumer
links against the client target with its public headers and dependencies.

## What is verified

The packet planner preserves serial packet order while selecting enough work
for the requested output from adjacent Vorbis block sizes. Its complete host
fixture suite passes ASan/UBSan and ThreadSanitizer with exact PCM. Its native
reopen and owner-exit tests complete with verified recovery.

Increasing the bounded PCM request limit from 16 to 64 KiB reduces delivery
overhead. The first music test exposed one final fragment whose decode time
exceeded its own duration: 226 frames, taking 14.263 ms for four streams. That
failed result is retained. Both adapters now finish a stream's tail in the
current buffer when all remaining frames fit. Memory limits are unchanged.

| Native capacity workload | 16 KiB delivery | 64 KiB with tail coalescing | Deadlines |
| --- | ---: | ---: | --- |
| Sixteen copies of the UI fixture | 3.119 s | 1.874 s | 7/7 met; previously 0/27 |
| Four copies of a 138-second music fixture | 56.745 s | 42.195 s | 791/791 met |

Both new runs reproduce the complete scalar-reference PCM exactly. Every
stream closes, the provider releases its resources, and recovery verifies the
seven protected player files. These are isolated capacity measurements,
including transport waits and diagnostic logging. They do not measure game FPS
or establish uninterrupted playback under game load.

The tail adapter passes all 194 host fixtures with both serial synthesis and
the exact packet planner, including retained history, seeks, unaligned reads,
end bounds and I/O errors. The capacity fixture adapter separately passes all
194 fixtures. Desktop Temple playback with 64 KiB PCM and file buffers produces
644,096 equal-length, unshifted frames within one PCM16 step of the original;
all seven banks release without callback errors or retained files/PCM.

## Earlier game integration candidates

The larger-buffer build passes three fresh City comparisons against a matched
converted-bank control. Music correlation is 0.999531–0.999534, with zero
relative timing spread between its three layers. All four runs close cleanly,
recover, and preserve the protected player files. Their screenshots show the
same room, camera and player position. Median reported standing FPS is
59.9–60.0; the retained loading/capture outliers and lack of movement make this
an audio test, not a gameplay performance benchmark.

Mirror Temple still fails. Its larger-buffer recording has 129,472 frames in
exact repeats at a 400 ms lag, down from 291,072 in the smaller-buffer SIMD
build, but its mix correlation is only 0.159. Both matched runs recover and show
the expected room. This remains insufficient for production migration.

The next isolated candidate sizes each FSB request from the Vorbis blocks it
contains, replacing the fixed 17-packet limit and topping up retained packets.
Short blocks often made that old limit return well below the 64 KiB PCM budget.
The candidate keeps the same memory and job limits, provider and 222 MHz clock.
All 194 host fixtures pass with the packet planner under ASan/UBSan. Desktop
Temple playback matches 644,096 unshifted frames within one PCM16 step at the
game's timing settings, with clean release. The portable defaults also pass
all 194 fixtures with serial synthesis, 16 KiB windows and one retained window.

Fresh native UI, City-loop and mixed-audio pairs all pass within one or two
PCM16 steps and recover. Against the preceding tail adapter:

| Native workload | Decoder jobs before | Jobs after | Total RPC time before | Time after |
| --- | ---: | ---: | ---: | ---: |
| UI | 14 | 9 | 0.181 s | 0.163 s |
| City loop | 542 | 359 | 6.221 s | 5.843 s |
| Music and UI | 603 | 398 | 6.895 s | 6.463 s |

These totals include startup and are not game FPS measurements. Three new City
comparisons pass with synchronized layers (correlation 0.999540–0.999541).
All four captures were reviewed and all runs recovered. The first candidate
has no detected repeated 400 ms blocks; its complete decode RPC count falls
from 579 to 358, with RPC time falling from 6.507 to 6.029 seconds.

Temple still fails with packet-sized requests. Its correlation improves to
0.387, and audible exact repeats fall from 129,472 to 57,216 frames in the
30-second capture. Complete decode RPCs fall from 1,832 to 1,094, occupying
17.763 seconds; the median gap between calls remains 9.104 ms. Both captures
show the expected room and both runs recover with protected files verified.
This is progress, not an accepted original-bank implementation.

A new isolated experiment doubles FMOD's file buffer from 64 to 128 KiB to
amortize delivery gaps. The adapter, 64 KiB PCM windows, coprocessor memory,
provider and clock are unchanged. Its desktop Temple comparison reproduces
644,096 unshifted frames within one PCM16 step, with matching timing readbacks
and clean seven-bank release. Seven additional desktop chapter pairs pass
within one or two steps. All six native UI, City-loop and mixed-audio cases
also pass and recover, with at most two steps after alignment.

Three City gameplay comparisons pass with zero relative stem timing spread
(correlation 0.999525–0.999568). All four captures were reviewed and all runs
recovered. Median standing FPS is 59.9–60.0; this remains an audio test, not a
movement benchmark. The Temple retest eliminates detected 400 ms repeats, but
fails the unchanged content threshold: correlation is 0.998932616 against the
required 0.999. Both runs recover and their captures show the expected room.
Complete decode RPCs occupy 18.816 seconds of the 30-second recording.

An independent fit to the original Temple stems identifies a relative timing
error: the candidate's whisper layer trails its main layer by 23,744 mixer
frames (989.333 ms); the converted control's layers are synchronized. The
candidate fits the two continuous source stems with a 0.421 PCM16 RMS residual,
but that diagnostic allows separate offsets and does not make playback pass.
The failed queue is retained. The fit alone cannot distinguish late preparation
from a playback interruption before recording began; startup tracing is next.

The subsequent instrumented pair reproduces a 1,026.667 ms layer offset. Its
trace shows that the whisper layer's first PCM read begins 141 ms after the
main layer's fitted bus origin, so its data misses that layer's start. Both
runs recover with protected files verified. The next isolated experiment tests
a 2,000 ms scheduling lead while retaining the same buffers and decoder.

At 2,000 ms, the full desktop Temple comparison passes within one PCM16 step,
with identical onset and duration. Seven other chapter pairs pass within two
steps. All six native UI, City-loop and mixed-audio controls/candidates pass and
recover. Three City gameplay comparisons also pass, with zero relative layer
spread, correlations of 0.999525–0.999533, and no detected 400 ms repeats.
All captures are reviewed and all runs recovered. The third candidate's
standing FPS fell to about 45 during recording, while the others remained
near 60. Its buffered log writes averaged 98–148 ms each, versus about 5 ms normally;
that is a possible contributor, not a proven full explanation. These audio
checks do not establish a performance pass. All three Temple recordings now
pass with synchronized audible layers and mix correlations of
0.99999760–0.99999771. None has detected 400 ms repeats. Complete decode RPCs
occupy 18.57–18.62 seconds per 30-second recording. Median reported FPS during
recording is 45.95–46.2, versus 47.3 in the matched converted control; these
remain stationary audio observations. All four captures were reviewed and
all runs recovered with the protected player files verified.
Additional desktop comparisons cover
Reflection's fight, glitch and acoustic events, each with identical onset and
644,096 unshifted frames within one to three PCM16 steps. Production remains
on converted audio.

The selected provider now passes an owner-exit test whose exit callback lands
inside a decode RPC, followed by exact playback from a second client. Earlier
attempts missed that timing window and remain failed. The successful test uses
a verified synthetic short-packet workload and closes probe files before
submitting the final request; the decoder and provider are unchanged.

Standalone JPEG, JPEG between requests, JPEG initialized before the worker,
and concurrent JPEG/Vorbis tests all pass and recover with exact outputs.
The concurrent case contains four overlapping calls. A matching foreground
control and an independently observed same-process LiveArea suspend/resume also
pass with exact PCM, clock restoration and cleanup. Full console sleep remains
untested. Wider chapter, movement and transition checks are still required.

The current provider wrapper is diagnostic: it flushes its packed trace if its
1 MiB buffer fills. Release integration must remove that synchronous logging
path before long-session performance acceptance. The reusable worker already
accepts a null logging callback.

One preceding
launch hit the known startup code-write lock stall before gameplay; it remains
failed and excluded from audio results, with verified recovery and cleanup.

The fresh native FMOD tests use the game's 400 ms decode buffer and 1,000 ms
scheduling lead. UI differs by at most one PCM16 step; City and mixed music/UI
differ by at most two. City includes 34.983 seconds of common audible content
and its authored loop. All six controls and candidates have verified recovery.
Earlier failed checks remain archived: one short-buffer control differed at
the loop seam, and a later matching pair fell below the 30-second duration
requirement. Neither acceptance threshold was relaxed.

Desktop comparisons of City, Old Site, Resort, Summit, Reflection, Farewell and
Farewell's final run all pass with both the tail and packet-sized adapters
and the 64 KiB file buffer.
Each pair contains 644,096 unshifted frames, within two PCM16 steps, with audible
output and clean release. These do not establish native gameplay throughput.

Concurrent synthesis at 333 MHz previously produced sparse PCM errors, including
with scalar transforms. The cause remains unproven. Current native experiments
require 222 MHz and verify clock restoration for every call.

## Evidence

All paths below are relative to `work/venezia-vorbis-20260925/`:

- Planner lifecycle and 16 KiB controls: `packet-batch-planned-native-20260926-145618/`.
- Initial 64 KiB result and terminal-fragment diagnosis:
  `pcm-window64-native-20260926-150347/` and
  `worker-capacity-20260926-150449/deadline-diagnostic.json`.
- Corrected native capacity: `pcm-tail-native-20260926-151341/`.
- Serial and parallel host adapter suites:
  `pcm-tail-asan-validation-20260926-1520/` and
  `pcm-tail-planned-asan-validation-20260926-1516/`.
- Capacity adapter suite: `bounded-tail-asan-20260926-151137/`.
- Desktop FMOD comparison: `temple-pcm-tail-host-v3/content-proof.json`.
- Additional chapter content: `chapter-audio-tail-host/results.json`.
- Native UI pass and City seam failure: `tail-banks-20260926-151808/`, with
  `bank-registry-city-20260926-152146/difference-locations.json`.
- Game-timing desktop comparison: `temple-pcm-tail-timing-host/content-proof.json`.
- Accepted native UI, City and mixed comparisons:
  `tail-timing-banks-20260926-153433/results.json`.
- Three accepted game City comparisons and reviewed captures:
  `shared-lookups-game-20260926-154625/`.
- Larger-buffer Temple failure: `temple-audio-20260926-160041/`.
- Packet-sized request candidate: `pcm-budget-tree/`,
  `pcm-budget-asan-validation-20260926-1608/`, and
  `temple-pcm-budget-timing-host/content-proof.json`.
- Candidate native results: `budget-timing-banks-20260926-161229/`.
- Candidate default configuration: `pcm-budget-default-asan-validation-20260926-1624/`.
- Candidate game comparisons: `shared-lookups-game-20260926-162226/`.
- Packet-sized Temple failure: `temple-audio-20260926-163809/`.
- 128 KiB file-buffer host check: `temple-pcm-file128-timing-host/`.
- Other 128 KiB host chapters: `chapter-audio-file128-host/`.
- Native 128 KiB comparisons: `file128-timing-banks-20260926-164902/`.
- Current City comparisons: `shared-lookups-game-20260926-170503/`.
- 128 KiB Temple failure and source-stem timing diagnosis:
  `temple-audio-20260926-171519/`, including `stem-fit.json` and
  `delivery-diagnostic.json`.
- Instrumented startup failure: `temple-file128trace-20260926-172607/` and
  `game-audio-20260926-172945/read-ahead-diagnostic.json`.
- Two-second-lead host checks: `temple-file128-lead2000-host/` and
  `chapter-audio-file128-lead2000-host/`.
- Two-second-lead native checks: `file128-timing-banks-20260926-173551/`.
- Two-second-lead City checks: `shared-lookups-game-20260926-174457/`, including
  `all-candidate-delivery.json` and `idle-render-observations.json`.
- Three accepted two-second-lead Temple comparisons: `temple-audio-20260926-175937/`.
- Three accepted Summit comparisons: `summit-audio-20260926-183110/`, including
  reviewed captures, delivery analysis and retained FPS observations.
- Additional Reflection host events: `reflection-extra-file128-lead2000-host/`.
- Corrected fight-track fixture and actual-game debug entry validation:
  `reflection-fight-fixture-v2/`. The invalid original remains archived in
  `reflection-fight-fixture/`.
- Three accepted stationary Reflection fight-track comparisons:
  `reflection-fight-audio-20260926-191938/`, including reviewed captures,
  delivery analysis and frame-rate observations.
- Farewell event-triggered opening captures and explicit menu/target separation:
  `farewell-onset-20260926-193528/`, including the retained whole-mix failures
  and `target-transition-analysis.json`.
- Portable tests-off consumer proof: `portable-library-build/result.json`;
  default-tests-on build and focused checks: `portable-tests-build/result.json`.
- Provider without diagnostic I/O: `quiet-worker-build/build-proof.json`.
- Failed exit timing attempts: `worker-20260926-181452/` and
  `worker-20260926-182315/`.
- Short-packet host proofs and derivation: `dense-exit-workload-source/`;
  native complete replay: `worker-20260926-182144/`.
- In-flight owner exit and second-client replay: `worker-20260926-182628/`.
- Native JPEG controls: `planned-jpeg-results.json`.
- Concurrent JPEG and matched LiveArea checks: `planned-coexistence-20260926-182743/`.
- Excluded startup stall: `game-audio-20260926-170236/`, including
  `stall-review.md` describing the limits of its phase diagnostics.
- New frozen builds: `game-audio-file128-source/` and
  `bank-registry-file128-timing-source/`.
- Frozen native sources: `pcm-tail-source/`, `bank-registry-tail-source/`,
  `game-audio-tail-source/`.

The `1520` host directory suffix was chosen before that clock time; the recorded
test results and file timestamps establish its chronology. Full chronological
notes remain in `PROGRESS.md` in the same work directory.

## Separate startup-lock candidate

The retained startup stall points to the static RGCTX trampoline emitter. A
source audit confirms a code-write/domain-lock inversion in it and three related
ARM emitters. An isolated candidate reserves code and obtains unwind metadata
before taking the writer lock, guards all stores and flushing, then releases the
lock before profiler callbacks and registration. It changes no audio code.

The actual cross-compiled emitters pass 256 ARM32 emulation cases: generated
bytes match the old emitters exactly, every code store and flush remains guarded,
and allocation/metadata runs outside the guard. The test mocks runtime calls;
it does not reproduce native VMDomain behavior or prove all startup stalls fixed.
Only one member changes in the 310-object Mono archive. The isolated
`file128guard` game builds and is frozen, but has not been deployed. Repeated
converted/original resident-provider launches are prepared after the audio suite.
Evidence: `trampoline-guard-source/`, `trampoline-guard-runtime/`, and
`game-audio-file128guard-source/`. The main Mono source and installed game are
unchanged.


## Native compressed decoder investigation (September 27)

An isolated observer wrapped the owned FMOD 1.10.19 module's internal FSB
Vorbis read callback. Its 215 calls still used FMOD's original CPU decoder.
The observed and unobserved recordings match bit-for-bit after onset alignment,
including every audible tail. Both probes released FMOD, recovered and restored
the private executable. The 138.667 ms absolute-onset difference means this is
an interface/content check, not a timing-neutrality result.

The state exposes the setup CRC, format, compressed length, file callbacks and
seek table needed to investigate a direct decoder adapter. Keeping the original
compressed residency could avoid the virtual PCM bank's effect-memory expansion.
No decoding replacement has been validated yet; mixer deadlines, seek behavior
and context lifetime remain open requirements. All findings are pinned to the
owned module hash and checked instruction bytes.

Evidence in `work/venezia-vorbis-20260925`: `codec-observer-source/`,
`codec-reader-20260927-002932/`, and `codec-reader-20260927-003102/`.


The first direct-reader replacement also passed, using the portable decoder on
ARM before involving MeP. For the pinned UI sample, it decoded all 109,600 frames
in 215 calls, with one decoder open/close, no CPU fallback and no surviving
context. The complete recording differs from native FMOD by at most one PCM16
step after onset alignment; neither recording has an unmatched audible tail.
Both runs recovered and restored the private executable.

This is deliberately a single-sample interface proof. The initial read takes
14.844 ms; later 16 KiB fills in the recorded first 64 calls take about 4.4–4.7 ms.
The absolute onset shifts by 106.667 ms, so neither startup latency nor mixer
voice capacity is accepted from this result. Seeks and multiple voices remain
untested. Evidence: `codec-direct-source/`, `codec-direct-20260927-003714/`, and
`codec-direct-20260927-003826/`. Production continues using converted banks.
