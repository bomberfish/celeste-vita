# Venezia seeking and suspend investigation — 2026-09-25

This continuation began after the [large-room performance build](perf-large-rooms-2026-09-25.md)
was installed and passed normal startup. Production audio still uses converted
banks and FMOD 1.10.19. The experimental backend now uses a resident kernel
worker with bounded submit/poll calls, copied requests and cached PCM. Native
UI and three-layer City playback match the original audio within one/two PCM16
steps respectively; native JPEG coexistence also passes. Early CDRAM reservation
now passes in a separate game build using the copied Summit session. Full system
sleep and actual gameplay audio integration remain open requirements.
Earlier original-bank playback results are recorded in the
[September 24 report](audio-venezia-2026-09-24.md).

A later read-only display capture shows the current no-media observer remaining
on the Vita's swipe-to-unlock screen after the host's display-on request.
Consequently the failed controls below do not establish a failure after process
resume. The automated unlock must be verified before drawing that conclusion.

## Narrower reproduction

The previous no-decoder control still acquired the media activity counter and
its process-local fast mutex. The probe now separates an ordinary bounded kernel
wait, the media counter, and the mutex through `VNZ_PROBE_LOCK_PHASE`.

The wait-only baseline completes two requests exactly once and returns through
the user shim. Both media operations, firmware reset/patching and MeP execution
are absent. A subsequent verified reboot removes the syscall provider and
confirms all seven current player/build/configuration hashes.

With display-off after five seconds and display-on after 45, the same wait-only
control fails to return. Its first request finishes after 30 seconds and releases
the session semaphore. The independent observer then records process status 3
and thread status `SCE_THREAD_SUSPENDED` (`0x100`), including after display-on.
The observer ends normally; the user caller never receives the result. Software
reboot recovery again verifies all seven current hashes without restoring files.

This reproduces the return problem without a decoder, media counter, or mutex.
It narrows the transport investigation; it does not validate decoder suspension.

| Control | Result |
| --- | --- |
| Kernel wait, normal display | Two requests complete and return once each |
| Kernel wait, display cycle | Body and semaphore cleanup complete; caller stays suspended |
| Preserved caller context, normal display | Two requests complete and return once each |
| Preserved caller context, display cycle | Wait receives cancellation; caller stays suspended |
| Preserved context and cancellation propagation, normal display | Two requests complete and return once each |
| Preserved context and cancellation propagation, display cycle | Body propagates cancellation; caller stays suspended |
| Delay moved to user space, normal display | Two requests and both user waits complete |
| Delay moved to user space, display cycle | First syscall returns successfully; subsequent ordinary user wait stays suspended |

Another comparison preserves the caller's context through the wait-only syscall.
The current probe wraps the whole call in VitaSDK's `ENTER_SYSCALL`/`EXIT_SYSCALL`
macros, which shift and restore TPIDRURO. VVNZRunner's public execution calls do
not use that wrapper. `VNZ_PROBE_PRESERVE_CALL_CONTEXT` tests this difference only
in the wait-only control; it cannot be enabled for decoding or reset probes.
Preserving this context changes the wait's behavior: it returns
`THREAD_SUSPENDED` (`8002802d`) during suspension instead of completing its full
30-second delay. Neither converting this result to success nor propagating the
error makes the caller resume after display-on. Both variants release their
session semaphore. This is not a suitable decoder transport change.

The local taiHEN documentation specifies a 4 KiB syscall stack. A compiler
stack-usage audit finds 48 bytes in the exported function, 304 in its control
body and 280 in its logging helper. These figures exclude imported kernel
functions, so they do not prove absence of overflow, but show no large local
allocation. A further control moves the delay into user space while retaining
the same caller, shim, module lifetime and return observer. Its baseline passes.
During the display cycle, its first custom syscall completes and returns to the
user caller before suspension. The subsequent ordinary `sceKernelDelayThread`
still does not resume after display-on. Thus a pending custom syscall is also
unnecessary to reproduce the failure. The earlier kernel-return explanation is
too narrow; the surrounding process/module setup and test conditions remain
under investigation.

A fresh run of the simpler lifecycle observer also fails to resume after
display-on. It loads no custom syscall provider or decoder, has no worker
thread, and uses ordinary user delays. A normal unlock gesture and an AppMgr
foreground request do not make it finish; the same process is retained. Earlier
versions of this control passed, so the current wake conditions must be
understood before attributing these results to the media transport. A visible
framebuffer comparison is prepared because these probes otherwise display no
app frame. No conclusion about a decoder suspend fix follows from these tests.

The visible comparison also fails after a successful native-resolution frame
submission. Two earlier presentation attempts returned `80290006` before loading
the observer; switching the initial submission to `NEXTFRAME` fixes presentation,
not resume. A bounded independent kernel timer subsequently refreshes all idle
timers from second 40 through 110. Its calls succeed, but the app still does not
resume after display-on. The simpler control's failure remains unexplained.
An AppUtil-initialized comparison also fails to resume, despite successful
initialization and presentation (`lifecycle-isolated-20260925-072456`). Its
verified recovery preserves all seven current files.

Repeating the previously successful 240-second passive observation with its
exact archived binaries also fails (`lifecycle-isolated-20260925-072759`). A
new bounded independent event watcher then records the full suspend sequence,
including event 17, but no subsequent event 16 after display-on. Process status
stays 3. This is evidence that this control has not reached process resume,
rather than a decoder or custom syscall failing after resume. The current
display/test conditions remain unresolved. Evidence: `lifecycle-isolated-20260925-073354`.

## Verified LiveArea suspend control

A synthetic PS-button control completes without any process suspend events
(`lifecycle-isolated-20260925-080851`), so its successful return is not a resume
test. The observer now has an optional normal AppMgr URI request:
`psgm:open?titleid=VNZP00001`. This requests its own LiveArea without issuing a
screen-off command. No system plugin or touch/button hook is changed.

The URI control passes in `lifecycle-isolated-20260925-081117`. The independent
observer records event 17, 11.294 seconds of process suspension, then event 16
after the host's foreground request. The same owner process resumes, finishes
its ordinary user wait, joins the watcher and unregisters its callback. All
seven current player/build files match. This establishes a working automated
process suspend/resume control; it does not yet validate the decoder transport
or a full device power-suspend cycle.

The first long-syscall URI control (`081353`) requested foreground before it
established suspension; its zero-result URI call does not make that a valid
resume test. The corrected control presents a real app frame, refreshes display
timers from its bounded kernel observer, and waits for observed process/thread
suspension before requesting foreground. With the outer TPIDRURO wrapper it
reaches suspension but fails to return (`081827`); verified reboot `082218`
preserves all seven files.

The preserved-context comparison (`082249`) passes. The first wait receives
`8002802d`, records its completed token, and is automatically re-entered once.
The cached completion prevents repeated work. Both user requests return exactly
once; the second wait completes normally. The same owner process is observed
suspended at host second 9.545 and is foregrounded at 17.252. Shim/worker cleanup
and recovery `082415` pass. This validates the no-media wait control, not a
general change to the decoder: its long mailbox loop currently ignores delay
cancellation, and replay would repeat session initialization without new state
handling. The counter/mutex comparisons below isolate the remaining no-reset phases.

The counter-only comparison (`082609`) also passes both requests, observed
suspension, exactly-once lock/unlock and return. Unlike the wait-only control,
its first wait runs the full 30 seconds before releasing the media counter;
suspension is observed at host second 36.216. Holding this counter for an entire
audio session therefore cannot provide prompt suspension. A bounded per-job
ownership design needs separate validation.

The counter-plus-mutex comparison (`082829`) also passes. Its first request
releases the media counter before the PLS mutex returns `8002802d`. Automatic
reentry retries only that mutex; both tokens complete with exactly one media
lock/unlock pair each. Three kernel invocations service two user calls.
Suspension is observed at host second 36.803 and foreground requested at 38.811.
Recovery `083011` verifies all seven files. Firmware reset and real decoder
state are not exercised by this control.

The counter control's captured display plane still contains the system lock
screen, even though the native records prove the same process resumed and
completed. These controls establish process execution and cleanup, not automated
screen unlock or confirmed physical foreground presentation. The earlier
screen-off controls remain insufficient to establish resume.

## Optional PCM conversion experiment

An opt-in IVC2 kernel converts two stereo frames per register, with four pairs
unrolled for scheduling. Arithmetic shifts and signed clipping preserve the
scalar PCM16 result; word shifts combine left/right halfwords without scalar
sample transfers. The decoder uses it only for aligned, sufficiently large
stereo reads, retaining scalar handling for short, unaligned and mono reads.

The host contract model passes clipping extremes, lane order and output-tail
guards, plus all 182 existing fixtures with exact scalar hashes under
ASan/UBSan (legacy fixed-point shift checks excluded as in the decoder build).
The MeP image compiles cleanly and passes the layout validator. Its initial job
performs the same edge/random self-check before decoding. The first hardware
test passes: all 438,400 bytes of the 109,600-frame stereo UI fixture match the
scalar reference. Its 27 output windows meet their deadlines, worker join and
both resets finish, and verified reboot `recovery-20260925-071557` confirms all
seven player/build hashes. Evidence: `mailbox-isolated-20260925-071525`.

The matched full-track comparison also passes exact PCM and cleanup. It runs
four independent copies of the same 138-second stereo track, rather than four
authored music layers. All 1,628 output windows meet their deadlines:

| Four-stream result | Scalar conversion | IVC2 conversion |
| --- | ---: | ---: |
| Total timed decode | 75,142,439 us | 73,301,693 us |
| Median window | 45,023 us | 43,865 us |
| 95th percentile window | 55,652 us | 54,506 us |
| Longest window | 67,486 us | 65,185 us |

This is a 2.45% reduction in measured decode time. Capture writes and hashes
are outside the timed windows; this is not a gameplay FPS or ARM CPU-usage
measurement. Both 26,528,136-byte captures match the scalar reference, and
both verified recoveries preserve all seven player/build hashes. Evidence:
`mailbox-isolated-20260925-071630` and `mailbox-isolated-20260925-072024`.
`VV_MEP_PCM` remains off by default, and neither production banks nor the
decoder transport have changed.

## Startup buffering controls

The shared FMOD probe now separates file buffering (`VV_STREAM_BUFFER_BYTES`)
from decode buffering (`VV_DECODE_BUFFER_MS`), verifies both through the public
getters, and retains default behavior when each option is zero. Native controls
read equivalent private configuration files; no game settings have changed.

The largest 143,360-byte City read is metadata. Initial PCM reads are 75,776 bytes
per layer with FMOD's default 400 ms decode buffer. Selecting a 32 KiB file
buffer does not reduce those reads. Selecting a 100 ms decode buffer does:
the initial PCM reads become 18,432 bytes per layer.

The host City loop with 100 ms decode buffering, no paused priming and the
default 8,192-frame scheduling lead passes identical onset and duration and at
most two PCM16 steps of difference throughout the recording. This uses the ARM/host
adapter and paced non-real-time mixing; it is not native real-time validation.
Evidence: `work/venezia-vorbis-20260925/decode-buffer-city-host/comparison.json`.

The corresponding native original-decoder repeat does not yet give a stable
startup reference. Both runs complete their loop, but one music layer starts
differently: their unshifted difference reaches 727 PCM steps before the loop,
then becomes exactly zero from capture second 6 onward. First-audible-sample
alignment makes the comparison worse because it shifts the already synchronized
layers. This is not a Venezia result; the queue stops before running the candidate.
Evidence: `latency-original-error-windows.json` and native original runs
`20260925-074251` / `20260925-074325`. A shorter paused-priming control is prepared.

With 20 paused updates, repeated original native captures become bit-identical,
but Venezia has opened only one of the three streams at unpause. Its aligned
maximum difference is 2,978 PCM16 steps. With 50 paused updates, all three
streams are open and the first four seconds agree within two steps; the loop
then diverges by up to 4,133 steps. The corresponding ARM-decoded virtual-bank
control agrees within two steps throughout. These failures are recorded
separately from successful native execution and cleanup.

## Refined packet seeks

A bounded callback trace identifies 190–231 ms reads during the City loop.
The loop begins at 10.666 seconds, about 0.67 seconds after the preceding
FSB seek anchors. The adapter synthesizes that intervening audio only to
discard it; FMOD's backward reads can repeat the work.

The opt-in `VV_FAST_SEEK` path uses parsed Vorbis mode descriptors to scan
packet headers between the coarse anchor and the target. It advances frame
positions by `(previous_block + current_block) / 4`, keeps one complete
preroll packet, and rebases final trimming to the refined origin. Decoder
packets, PCM rounding, the MeP image and kernel transport are unchanged.
The FMOD probe prepares two shared setup/format descriptions for the 647
music samples before starting playback. No converted audio or generated
sidecar is needed.

All 182 original-bank fixtures pass byte-exact scalar comparisons under
ASan/UBSan, including indexed boundaries, backward/forward seeks, 64 randomized
unaligned reads per fixture, and malformed descriptor rejection. Host City
and three UI FMOD regressions also pass their existing two-step/one-step limits
with matching onset and duration.

The first native refined-seek run (`native-virtual-mep-bank-city-loop-realtime-20260925-080301`)
passes within two PCM16 steps over 646,144 onset-aligned common frames, including
the authored three-layer loop. The longest loop-opening read falls from
230,818 to 67,891 us. The full run's longest read is 86,942 us during startup.
These are traced callback measurements, not a game FPS or ARM CPU measurement.

Both sides use the default 8,192-frame scheduling lead, a 100 ms core decode
buffer and 50 paused updates. Audible onset is 350.688 ms after unpause on
both sides, measured with 512-frame timestamp granularity. The candidate's
raw recording starts earlier and has 1,536 extra non-silent tail frames;
the comparison excludes and reports that tail. This is an improvement over
the previous 500 ms scheduling-lead diagnostic, not zero-latency playback.
Worker shutdown, both resets and recovery `20260925-080349` pass, preserving
all seven current player/build files.

The longer untraced confirmation also passes. Two original controls are
bit-identical over all 1,547,776 recorded frames. Venezia agrees within two
steps over 1,531,392 aligned common frames, including 30.433 seconds of audible
music and the loop. Both have onset exactly 16,833 captured frames after
unpause (350.688 ms); the candidate has 4,608 additional non-silent tail frames.
RMS difference is 0.628 PCM16 steps. Runs: original `20260925-080446` /
`20260925-080557`, Venezia `20260925-080704`. Verified recovery `20260925-080812`
preserves all seven files. Production audio remains unchanged.

## Bounded-call transport experiment

A separate opt-in `VNZ_PROBE_SHORT_CALLS` target now retains the decoder arena
across short OPEN/JOB/CLOSE syscalls. Each RPC owns the media counter only while
executing. Monotonic sequence numbers, cached replies and retained reset phases
prevent automatic syscall replay from repeating decoder work or cleanup. The
existing validated mailbox bridge and production audio are unchanged.

The portable phase engine passes cancellation and fatal-error injection at every
phase under ASan/UBSan, including stale/future tokens, duplicate requests and
reopening a closed session. Native fixture and FMOD probe targets compile with
`-Werror`. These checks do not establish Vita lifecycle correctness.

The first hardware fixture (`mailbox-isolated-20260925-083749`) reports 109,600
stereo frames with the expected FNV checksum, zero late windows, a completed
close and shim unload. Every request was deliberately duplicated. However, FTP
retrieval of the kernel log timed out before the full PCM capture and cleanup
evidence could be collected. The run is recorded as failed/incomplete evidence,
not a hardware validation pass. That bridge kept its log descriptor open across
process exit; the revised code closes it at syscall boundaries and avoids file
I/O on ordinary jobs. The cause of the network timeout remains unconfirmed.

The device subsequently returned. Late retrieval recovered that run's complete
byte-exact PCM and successful kernel cleanup; its original failed live collection
is still recorded separately. Verified recovery `134519` restored test access
without restoring player files. The revised bridge then passed a fresh baseline
(`134642`): all 438,400 PCM bytes match, 31 new requests execute 31 RPCs, and
deliberate duplicates return cached replies. Both resets, firmware restoration,
range release, unmap and reboot verification pass.

Two real decoder suspension controls now pass:

| Control | Same-process suspension | Result |
| --- | ---: | --- |
| Between jobs (`134913`) | 4.765 s | Exact full PCM after resume and complete cleanup |
| Pending during a held call (`135550`) | 4.550 s | Exact full PCM, 31 requests/31 RPCs, complete cleanup |

The second control holds the media count for five seconds after a real decode
while a timer thread requests LiveArea. The host waits for actual process status
3 before foregrounding. Native events 17 and 16 establish the transition. This
tests suspension at media unlock and the syscall return boundary; it does not
establish cancellation inside reset preparation or a full power-suspend cycle.
Its deliberately delayed window is excluded from performance conclusions.

The first held-call attempt (`135209`) overflowed its 256-record observer while
the system polled for process stop. It remains a failed lifecycle observation,
despite correct audio and cleanup. The repeat uses 2,048 bounded records and
captures all 792 events without overflow. Recovery `135705` verifies the seven
current player/build files.

A separate 333 MHz bridge overrides the execution clock only while holding
media for each RPC, then restores the preceding value before unlock. Two
consecutive fixture sessions (`135833`) pass exact PCM, cached duplicate requests,
reopen/close, all reset phases and restoration to 166 MHz. Recovery `135922`
verifies the seven files. This does not change the established mailbox bridge.

The short transport's four-copy, 138-second track run (`140004`) also passes
byte-exact full PCM and all 1,628 deadlines. Median/p95/maximum windows are
41,914/52,570/63,836 us; total decode time is 70,121,872 us, versus 73,301,693 us
in the earlier 333 MHz mailbox/IVC2-conversion run. RPC time is effectively
unchanged (68.106 versus 68.099 seconds), so the measured gain comes from
transport overhead. These are single isolated runs with duplicate requests
enabled in the short transport, not a gameplay or eight-voice capacity claim.
Recovery `140352` verifies all seven files.

The eight-copy run (`143209`) produces byte-exact full PCM and completes all
cleanup, but **fails real-time capacity**: 720 of 1,628 windows miss their
deadlines. Median/p95/maximum windows are 83,553/104,819/140,161 us, with
139,826,193 us of timed decode. Its runner's `passed` status describes audio
correctness and cleanup only. Recovery `143742` verifies all seven files.

Real-time FMOD validation now passes as well. Two fresh original City recordings
(`140433`, `140606`) match exactly over 1,554,432 common frames. The short-call
candidate (`140721`) matches within two PCM16 steps, RMS 0.628, over 1,534,464
onset-aligned common frames, including the authored three-layer loop. The
reference has 1,024 unmatched trailing frames after alignment. This comparison
retains the 100 ms decode buffer, default scheduling lead, refined seeks and
50 paused updates. Both measured onsets are 361.354 ms after unpause, with
512-frame timestamp granularity.
All 1,300 requests execute exactly once, with diagnostic duplicates disabled;
clock restoration, reset phases, close and recovery `140845` pass.

Owner hard-exit handling and provider unloading remain unresolved. The image also
requires the first 4 MiB of physical CDRAM; integration needs early reservation
or image relocation. These experiments remain confined to the independent probe.

## Provider and owner-exit observations

A metadata-only provider control (`provider-lifetime-20260925-141103`) loads the
short-call module without invoking a session. Its syscall library has one import
while the shim is bound and zero after unbinding, but ordinary unload still
returns `8002d002` (in use). Both raw export entries remain intact. This reproduces
the lifetime problem without decoder memory, firmware patches or RPCs. The first
inspector attempt failed to load a firmware-specific module-management library;
using taiHEN's existing lookup/bounds helpers resolves that diagnostic issue.

A separate kernel-thread unload attempt also returns in use. Private read-only
inspection identifies a firmware rule for syscall libraries: after system status
exceeds `0xff`, releasing them requires development mode. The relevant imports
are `SysrootGetStatus` and `IsDevelopmentMode2`, rather than caller access level.
The live read-only control reports status `0x1000`, development mode zero. No
firmware state or library flags were changed. A reusable implementation should
therefore treat the syscall provider as resident and support validated ownership
transfer after a clean close, rather than relying on unload after each launch.
An independent no-media resident control now passes three successive processes
(`143846`), with generations 1/2/3, cached attach/detach replies, stale-request
rejection and clean shim unloading. Recovery `143919` verifies all seven files.

The separate `VNZ_PROBE_RESIDENT_DECODER` target then passes the real decoder
handoff (`144332`). Three native processes share one provider without reloading
it. Each produces all 109,600 stereo frames byte-exactly, executes 31 RPCs for
31 requests despite 30 deliberate duplicates, and completes both resets,
clock restoration, firmware restoration, range release and unmap before detach.
An attempted detach while the decoder is open returns busy; wrong generations
and calls after detach are rejected. Recovery `144428` verifies all seven files.
The 64-byte request uses a distinct versioned syscall library; the original
mailbox transport is unchanged. This establishes explicit close and handoff,
not decoder hard-exit reclamation. There is no native owner-exit callback in
this experimental resident decoder yet.

Separate no-media exit controls pass normal `ExitProcess` (`141233`) and forced
app destruction (`141408`). Both record 23 events without overflow. The exit/kill
callback can still read the owner's sentinel, but runs in kernel process
`00010005` with TPIDRURO zero, rather than in the owner's calling context. The
observer unregisters and unloads from a subsequent collector process. This rules
out simply invoking the existing user-context close routine from that callback.

Additional normal-exit (`141644`) and forced-close (`141856`) controls map and
retain a 256 KiB CDRAM allocation, then release it using the explicit owner PID
and unmap it in the callback. Both calls succeed exactly once in each control,
followed by observer unload and verified recoveries `141728` / `141946`.
They access no codec or firmware; they validate memory teardown only.
Actual decoder exit also requires proven hardware quiescence and reset ordering.
The revised observer registers its callback before mapping and retains ownership
if startup cleanup fails. Its fresh forced-exit repeat (`144129`) again releases
and unmaps exactly once, with 23 events and no overflow. Recovery `144209` passes.

## Kernel-owned worker controls

Read-only process-storage observations (`151736`) establish that the codec
wrapper already has initialized kernel storage. It stays idle through all 24
recorded events while the exiting app's separate storage enters preparation.
The first run (`151605`) hit a host log-parser error; its native observer had
unloaded cleanly. The corrected parser and fresh repeat both pass recovery.

An independent kernel worker (`151857`) then completes two preparation,
readiness, reset and resume sequences using that existing storage. No decoder,
mapping or firmware patch is involved. Both sequences verify their flags and
finish with clean thread deletion and module unload; recovery `151913` passes.

The kernel arena lifetime test (`152236`) retains 4 MiB across forced app exit.
The entire deterministic pattern survives; both ends of all 1,024 pages still
translate contiguously from `0x20000000`, and the block frees cleanly. Recovery
`152300` verifies all seven player files. The initial collector treated positive
address-translation success as failure, retained its allocation, and was safely
recovered before this corrected repeat.

The existing user mapper rejects the kernel allocation (`152343`, `80024b0e`).
An isolated follow-up (`152619`) locates that rejection in permission-based range
retention. The PID-specific retain/release pair works; physical-vector translation
returns one contiguous 4 MiB range, with full contents and free passing over two
allocations. Recovery `152650` passes. The CDRAM branch of the fingerprinted mapper
only retains and translates memory; it does not install a separate hardware map.

The kernel decoder control therefore uses PID-specific retention on its own
allocation. Bootstrap and close (`152920`) pass two real RPCs, native SIMD checks,
both resets, per-call restoration from 333 to 166 MHz, firmware restoration,
range release, free and worker unload. Recovery `152953` passes. An initial
host assertion misidentified the saved firmware stack pointer as a boolean;
its corrected diagnostic and fresh repeat preserve the actual field semantics.

Full UI replay (`153210`) matches all 29 scalar-recorded replies and all 438,400
PCM bytes through the kernel worker; recovery `153240` passes. The app-exit
control (`153503`) destroys the launching app while the service is open between
jobs and media is unlocked. The callback records one forced exit in kernel
context. The independent worker then produces the same exact PCM, closes,
restores firmware/clock, releases/frees its arena and unregisters the callback.
A second app unloads it cleanly; recovery `153542` verifies all seven files.

The long replay (`153725`) then passes all 1,630 jobs and all 26,528,136 PCM bytes,
with recovery `154001`. Its first app-close run (`154149`) also passes full PCM
and cleanup, but the final kill callback falls between RPCs. It is not counted
as an in-flight exit proof.

A larger-window scalar recording reduces this track to 795 jobs without changing
any PCM. Its native control (`154738`) passes with recovery `154951`. The next
app-close run (`155154`) records the final kill callback at 165,304,421 us inside
decoder RPC index 37. All 795 jobs and the complete PCM still match, followed by
paired reset, clock/firmware restoration, range release, free, callback removal
and independent module unload. Recovery `155410` verifies all seven files.
The bounded process-event trace has no overflow. These diagnostics include file
I/O and tracing; their wall time is not a decoder capacity measurement.

This establishes a kernel-owned decoder continuing through app closure during
a real RPC. Full power suspend, a resident submission/poll API, and coexistence
with other native media clients still require validation.

## Small-transform and stereo-residue measurements

The opt-in `VV_MEP_MDCT32` kernel keeps sixteen sample pairs and constants in
IVC2 registers for the 8/16/32-point butterflies. Its revised schedule uses 222
instruction bundles, down from 318 in the first version. A scalar full-transform
comparison passes 512 randomized trials across sizes 64–8192. The independent
stereo-residue specialization removes per-value channel bookkeeping for paired
stereo books; 30,240 boundary/fallback cases pass. All 182 fixtures match the
scalar PCM under sanitizers with both options enabled.

Matched native runs use the same 138-second track, four simultaneous copies,
333 MHz short-call bridge and full PCM comparison:

| Image | Decode time | Window p95 / maximum | Late windows |
| --- | ---: | ---: | ---: |
| Control (`150126`) | 70.096 s | 52.543 / 63.819 ms | 0 / 1,628 |
| Small MDCT (`150552`) | 68.854 s | 51.670 / 62.890 ms | 0 / 1,628 |
| Small MDCT + stereo residue (`151100`) | 67.396 s | 50.534 / 61.751 ms | 0 / 1,628 |

The measured reductions are 1.77% and 3.85% respectively. All three pass exact
PCM, reset, clock/firmware restoration and verified reboot recovery. These are
single matched fixture runs; they do not establish gameplay voice capacity.
Both new options remain off by default and production banks are unchanged.

## Resident asynchronous worker

The reusable backend in `src/venezia-vorbis/vita` now has a versioned resident
submit/poll API. Kernel-owned buffers hold the request and cached PCM; no app
pointer survives a syscall. A single kernel thread performs every engine
operation, including eventual owner-exit reclamation.

Native run `worker-20260925-162328` passes two separate clients through one
provider. Both reproduce the entire 438,400-byte UI reference exactly. Their
34 requests each produce exactly 34 RPCs, despite deliberately repeated
submissions. Changed duplicates, stale generations and premature detach are
rejected. Insufficient output space and bad output/reply pointers preserve the
cached result; retry returns the same complete PCM. Ordinary codec errors do
not poison the engine. Four full open/close sessions restore firmware and clocks,
release the retained ranges and free their arenas. Maximum measured syscall
times are 162 and 153 microseconds; these are fixture results, not gameplay
timing. Recovery `162405` verifies all seven protected player files.

Initial runs stopped because the client did not recognize a translated busy
return: Vita maps the small negative syscall return -2 to `bffffffe`. Its error
message showed the preceding reply, which initially looked like a duplicate
comparison failure. Capturing the raw return resolved that ambiguity. Native
syscall errors now use explicit error values, separate from copied portable
statuses; each call also requires an echoed receipt ID. The failed evidence and
verified recoveries remain archived.

Normal owner exit with an open engine (`162526`) reclaims its resources and then
passes a full UI replay in generation 2; recovery `162559` verifies the player
baseline. Forced closure during music playback (`162718`) preserves an exact
2,791,424-byte written PCM prefix, finishes cleanup, and also hands off correctly.
Its final kill callback occurs between RPCs, so this is not a new in-flight
callback proof. Recovery `162817` passes. A probe-only one-second delay before
the worker takes its first request then proves queued cancellation (`163053`):
the exiting client's OPEN performs zero jobs, allocations or RPCs. The next
process replays normally; recovery `163130` passes. The delay holds no media lock
and is disabled in the ordinary build.

Long replay `163331` passes two further processes, each with 795 recorded music
jobs and all 26,528,136 PCM bytes exact. There are exactly 1,600 RPCs across both
clients, including their error/open/close controls. Maximum measured syscall
times are 303 and 333 microseconds. Recovery `163748` verifies all seven files.
Full power suspend and gameplay capacity remain unproven. Later JPEG
coexistence checks are recorded below.

## FMOD through the resident worker

The reusable convenience client now plays the UI streaming event through native
FMOD (`worker-fmod-ui-20260925-164034`). Against fresh original control `163928`,
both captures start at frame 41,984 and agree within one PCM16 step across
181,248 common frames (RMS 0.288). The candidate's extra 1,024 frames are silent.
All 36 jobs, 38 RPCs, engine cleanup and recovery `164105` pass. The original
control was separately recovered in `163955`.

The first three-layer City comparison (`worker-fmod-city-20260925-164411`) fails
audio equivalence despite successful native execution and cleanup. Against
original `164205`, the onset-aligned difference reaches 14,406 PCM16 steps.
Only two of three streams have opened at unpause. RPC execution totals 7.09 s
for the 876 decode jobs, but median time between RPCs is another 26.219 ms.
This is not a passing playback result. Recovery `164543` verifies all seven
protected files.

The probe wrapper can now buffer its full diagnostic trace in a bounded 1 MiB
buffer and flush at lifecycle boundaries. This isolates per-RPC SD writes from
playback timing; the reusable worker and decoder are unchanged. The option is
off by default. Buffered-provider normal clients (`164700`) pass full PCM and
protocol checks; forced closure (`164816`) reclaims its resources and passes
the next client's replay. That exit callback is between RPCs. Recoveries
`164733` and `164910` verify all seven files.

With buffering, City run `164951` agrees within two PCM16 steps (RMS 0.628)
over 1,530,880 onset-aligned common frames, including approximately 30.4 seconds
of audible music and the three-layer loop. All three streams are ready at
unpause. Both captures start audio 16,833 frames after unpause (350.688 ms).
Their raw recording origins differ by 17,408 frames; the candidate also has
3,072 unmatched non-silent tail frames, excluded from the content comparison.
Median sampled PCM read time falls from approximately 33 ms to 10.740 ms;
the buffered run's p95/max are 22.504/85.651 ms. These are isolated traced
playback results, not gameplay capacity or CPU-utilization measurements.
All 1,299 jobs and 1,301 RPCs complete with clock/firmware restoration and
resource release. Recovery `165129` verifies all seven protected files.

## Native JPEG coexistence

An independent synthetic 320×240 YCbCr 4:2:0 JPEG exercises SceJpeg, the native
media decoder, rather than the ARM libjpeg implementation. The local import
declaration corrects VitaSDK's decode argument order using the matching
libvita2d_sys and Vita3K definitions. Standalone control
`worker-media-20260925-165226` confirms that ABI on hardware:
31 decodes produce identical 115,200-byte YUV output, preserve allocation
guards, return the expected pitch, and survive finish/reinitialize. Recovery
`165247` verifies the protected player baseline.

Sequential coexistence `worker-media-20260925-165328` then decodes that JPEG
between every one of the 29 UI Vorbis jobs. All 438,400 PCM bytes and every
reply match their scalar reference; all JPEG outputs match the standalone
control exactly. JPEG still works after closing and resetting the worker.
All 31 Vorbis RPCs, clock restoration, paired resets, range release and free
pass. Recovery `165353` verifies all seven player files.

A fresh control for the concurrent-thread executable (`165456`, recovery
`165514`) passes the same 31 JPEG checks. Concurrent UI run `165602` passes
eight JPEG decodes and all 29 Vorbis jobs with exact image/audio output. Four
JPEG API call intervals overlap decoder RPC intervals. This demonstrates
concurrent callers, not simultaneous execution on a particular hardware core.
Cleanup and recovery `165629` pass.

The longer concurrent music run `165709` **fails to finish**. Its log stops
after JPEG 128; the buffered kernel trace has not reached a flush boundary.
Reboot recovery `170048` succeeds and verifies all seven files. Recovered PCM
is empty, so no music-prefix correctness claim is possible for that run.
A low-rate observer records the two user
threads' phases and wait states through raw I/O to distinguish media stalls
from harness/stdio waits. The decoder/provider are unchanged. The separate
native-first open/close ordering test was still pending at this point.

The instrumented repeat `170553` also stops all three user threads together
after roughly 15 seconds of progress. Its last snapshot shows audio job 383
and JPEG 125; the JPEG log reaches 128. The captured 14,661,632-byte audio
prefix is exact. This points to application suspension rather than a decoder
thread alone getting stuck. Companion's source confirms that `nosleep on`
only refreshes `DISABLE_AUTO_SUSPEND`, while this new harness omitted the
`POWER_TICK_DEFAULT` calls present in the older long replays. The media loops
and observer now refresh all idle timers, and the runner refreshes the display
immediately before launch.

The corrected executable first passes standalone control `171422` (recovery
`171453`). Long concurrent run `171559` then passes all 795 recorded jobs and
797 RPCs, reproducing all 26,528,136 PCM bytes exactly. All 238 JPEG outputs
match the native control; 235 JPEG API intervals overlap Vorbis RPC intervals.
The observer continues beyond the previous stop time. Clock restoration,
paired resets, range release, arena free, and JPEG decoding after worker close
all pass. Recovery `171914` verifies all seven protected files. The earlier
timeouts do not demonstrate a codec deadlock. This is bulk recorded-job replay,
not a real-time gameplay capacity test or proof of simultaneous hardware
execution.

Native-first run `172009` initializes JPEG before opening the worker and keeps
JPEG initialized through worker close. All 32 JPEG outputs and the full
438,400-byte UI PCM reference match exactly, including JPEG decoding after
worker close and after finish/reinitialize. Its 31 Vorbis RPCs and complete
cleanup pass; recovery `172049` verifies the seven protected files. These
results cover both tested initialization orders, not every native media API.

## Resident-worker capacity controls

The new `worker-capacity.self` harness measures complete 16 KiB PCM windows
through the reusable convenience client. It includes submit/poll, waits and
diagnostic logging, while keeping fixture I/O, PCM comparisons and capture
writes outside the timed window. Each stream is checked against the others,
and the complete first stream is checked against the independent scalar
reference. Deadline misses are reported separately from decoder correctness.

Short UI control `worker-capacity-20260925-172610` passes all 438,400 PCM bytes,
31 RPCs and cleanup. Its 27 windows take 273,626 us total, with p50/p95/max
10.256/10.656/13.233 ms and no missed deadlines. Recovery `172717` ultimately
verifies all seven protected files. The first verification attempt exposed a
host-side download bug: curl's internal retry appended a 173,760-byte failed
prefix to a complete executable download. Both portions matched the baseline;
fresh-capture retries verified the actual file. The recovery script now uses
a separate stdout capture for each retry. No player file was rewritten.

Four-copy full-track run `173016` produces all 26,528,136 PCM bytes exactly and
passes all 6,522 RPCs and cleanup. Its original live collection timed out while
downloading the capture; `late-collection.json` separately records successful
retrieval and complete validation. Recovery `173902` verifies all seven files.
The 1,628 windows take 72.040 seconds, or 52.14% of the track's playback time;
p50/p95/max are 43.022/52.520/157.200 ms. **One window misses its deadline.**
That window straddles the diagnostic trace's 1 MiB flush boundary: individual
decode RPCs remain approximately 7.6 ms, but the next begins about 132 ms later.
Larger 8 and 2 MiB static trace buffers fail before decoder execution with
`SCE_KERNEL_ERROR_NO_FREE_PHYSICAL_PAGE` (`174018` and `174258`); recoveries
`174149` and `174534` verify the protected files. A probe-only lossless token
dictionary instead reduces this trace from 1,829,739 to 453,451 stored bytes,
within the original 1 MiB allocation. Flushes reconstruct the original text
in 4 KiB writes. Host sanitizer checks cover the complete trace, 10,000 arbitrary
byte strings, malformed records and capacity bounds.

The packed-log provider passes fresh normal clients (`174729`, recovery
`174815`) and forced closure during playback (`174857`, recovery `175121`).
The latter preserves an exact 2,421,760-byte PCM prefix and reclaims the engine
before the next client's full replay; its exit callback occurs between RPCs.

Full four-copy run `175158` then passes every PCM byte, all 6,522 RPCs, cleanup,
and **all 1,628 window deadlines**. Total delivery time is 72.198 seconds,
52.25% of the track's playback duration; p50/p95/max are
43.058/52.664/64.658 ms. The frozen decoder image is unchanged, so this removes
the diagnostic write stall rather than demonstrating a faster codec. Recovery
`175626` verifies all seven protected files. These repeated-track tests still
do not establish gameplay capacity, CPU utilization, or a supported voice limit.

## Resident worker across LiveArea

The separate lifecycle harness opens the decoder before allocating its real
2 MiB CDRAM display frame. Baseline `175711` passes complete UI PCM, all 31
RPCs and observer/worker cleanup; recovery `175744` verifies the seven files.

LiveArea run `175817` requests its own LiveArea between recorded decode jobs.
The independent kernel observer confirms process status 3 and event 17 before
the host foregrounds that same process. Event 16 arrives 4,653,469 us later.
The complete 438,400-byte PCM reference, exactly 31 RPCs, firmware/clock
restoration, range release and arena free all pass. Recovery `175900` verifies
all seven protected files. This validates a between-job process suspension,
not full device sleep or suspension during an executing RPC.

## GXM coexistence

A separate graphics thread renders 120 textured quads per frame through GXM
after the decoder reserves its first 4 MiB of CDRAM. It checks 480 sample
pixels in every frame and saves the entire last framebuffer for an independent
byte comparison. Ten additional frames follow worker close, exercising graphics
after the decoder's firmware reset and memory release. Graphics-only control
`181135` passes 313 frames and recovery `181220`.

UI capacity `181310` passes all 438,400 PCM bytes, 27 deadlines, sampled pixels
in 42 frames and the full final framebuffer. Twenty-two recorded frame-call
intervals overlap decode RPC intervals. Recovery `181417` verifies the seven
protected player files.

Four-copy full-track run `181508` passes all 26,528,136 PCM bytes, 6,522 RPCs,
all 1,628 deadlines, sampled pixels in 5,050 frames and the full final
2,088,960-byte framebuffer. Of those frames, 4,902 call intervals overlap
decode RPC intervals. Delivery takes 72.456 seconds (52.44% of playback), with
p50/p95/max 43.319/53.053/66.422 ms. The earlier resident control without graphics
takes 72.198 seconds. Recovery `182042` verifies the protected files.

These are concurrent caller intervals and a deterministic synthetic graphics
workload. They do not measure GPU utilization or establish actual FNA gameplay
capacity. The provider, shim and embedded decoder are unchanged from the prior
normal/forced-close proofs.

## Packed Huffman lookup comparison

The optional packed lookup stores direct codeword lengths inside their existing
table entries, avoiding a dependent length-array read. Host correctness passes
all 182 fixture hashes, 520 short/long/truncated-code cases and 30,240 residue
boundary cases under sanitizers. Native UI run `180008` passes exact full PCM,
all deadlines and recovery `180111`.

The matched full-track four-copy controls use the same 333 MHz short-call
transport. Control `180145` and candidate `180648` both pass all 26,528,136 PCM
bytes, all 6,522 RPCs, cleanup and all 1,628 delivery deadlines. Recoveries
`180611` and `181042` verify the seven protected player files.

| Measurement | Prior image | Packed lookup |
| --- | ---: | ---: |
| Complete window delivery | 67.369 s | 67.236 s |
| RPC total | 65.407 s | 65.226 s |
| Window p50 / p95 / max | 40.183 / 50.535 / 61.692 ms | 40.125 / 50.370 / 61.584 ms |

The RPC difference is only 0.28%, and this older harness does not explicitly
pin/log ARM frequency. A single pair does not establish a useful speed gain.
The option stays off by default; the resident provider retains the prior image.

Separate mixed-stream host checks now keep different mono/stereo fixtures alive
together in the MeP-sized arena. All 182 fixtures pass across 25 groups, each
with two complete replays; one group uses eight distinct full tracks. The
largest measured arena peak is 489,504 bytes. The owned fixtures contain two
exact header sets, so this is not a memory guarantee for other encoders.

## Portable file cursor and loop-read history

The reusable `vnz_vorbis_view.h` cursor maps generated bank metadata, padding and
PCM callbacks without FMOD or Vita dependencies. Native UI run `182604` preserves
onset and agrees within one PCM16 step; the original's extra 512 frames are
silent. Recovery `183006` verifies all seven protected files.

City run `183359` times out during its post-playback callback dump, after FMOD
release and WAV capture. Later collection finds 30.519 seconds of common audible
music within two steps, but no worker cleanup proof. The failed result remains
failed. Recovery `184034` verifies the player files. Batched diagnostic writes
and power ticks address that dump's many small writes; six sanitizer checks
preserve complete trace serialization, including capacity and boundary values.

The next City run `184408` completes all 1,303 RPCs, its entire trace and clean
worker shutdown, but fails audio equivalence. It matches until audible frame
192,007, immediately after the authored loop, then diverges by up to 7,514 PCM16
steps. Fresh original `184156` is bit-identical to original `183054` after onset
alignment. Both successful and failing worker captures show backward reads
repeating 77–80 ms of work on one layer and about 67 ms on another. The final
layer's opening read finishes only about 9 ms before the loop. Recovery `184634`
verifies the seven files. This is a timing failure to fix, not a passing result.

Opt-in `VV_FSB_PCM_WINDOWS=2` retains the current and previous 16 KiB PCM windows
without copying between them. Cache hits preserve pending decoder packets and
overlap state; real seeks invalidate both windows. Both one- and two-window
builds pass all 182 refined-seek fixtures under ASan/UBSan. All 182 two-window
coarse-seek checks also pass, as do desktop FMOD UI and City comparisons.
The additional 16 KiB per stream is ARM memory; MeP and provider are unchanged.
Native UI `185127` passes at most one step of difference after alignment,
using 33 jobs instead of 36. Its raw capture starts audio 512 frames earlier
than the original; these recordings do not have identical onset. City `185303`
and repeat `185605` both pass more
than 30 seconds of audible music within two steps, including the authored loop,
complete traces and clean worker shutdown. Recoveries verify all seven files.
Peak PCM is 196,608 bytes across six overlapping streams, with zero remaining
at close. The two previously expensive backward reads fall to 29 and 26–27 us.
The final layer's fourth opening read now ends at 3.863 seconds after onset,
about 137 ms before the loop, instead of 3.991 seconds. This measures retained
PCM reuse, not faster MeP arithmetic. The generic library still defaults to one
window; the native FMOD candidate explicitly selects two.

## FMOD playback with concurrent GXM rendering

The combined probe passes fresh original/worker UI and City comparisons, with
the same deterministic graphics workload described above. UI worker `190104`
matches within one PCM16 step after alignment. Its unpause-to-audio delay is
192 ms versus 181.333 ms for the original: one additional 512-frame mixer block.
The raw recording onset is 512 frames earlier; recording onset and event latency
are separate measurements.

City worker `190711` matches within two steps over 30.476 seconds of common
audible music, including the authored loop. Both versions take 350.688 ms from
unpause to audible output. The worker recording begins audio 17,408 frames
earlier and has a non-silent, unmatched 4,096-frame tail after alignment; the
comparison does not assert equal recording boundaries. All 1,289 RPCs and
worker cleanup pass, with 196,608 bytes of peak PCM cache and none left at close.

Sampled pixels pass in all 2,073 worker City frames, and the complete final
framebuffer matches independently generated pixels. Of those frames, 1,594
caller intervals overlap decoder RPCs. Ten frames follow decoder close.
All four runs recover and verify the seven protected player files. Evidence is
in `history-graphics-results.json` and `history-graphics-analysis.json` under
the current work directory. These results cover native FMOD with synthetic GXM
rendering; actual game capacity remains unproven.

## Real-game memory reservation

The default-off `CV_VNZ_RESERVE_PROBE` builds a separate `VNZG00001` app. It
opens the worker before SDL/GXM and keeps it idle while the normal game runs
with converted-bank FMOD audio. Control `192431` and reserved run `192804`
load a copy of the saved Summit `g-01` session in debug slot 4, render the
expected room, save that debug session and exit normally. Both screenshots
were inspected. Recoveries `192712` and `193039` verify all seven protected files.

The worker reserves exactly 4 MiB of CDRAM without changing reported free
USER_RW at that early point. Later, the renderer puts about 4 MiB more texture
memory in LPDDR: its reported LPDDR/CDRAM allocation changes from
63,608/90,112 KiB in the control to 67,704/86,016 KiB with the worker. Thus the
reservation has a real RAM tradeoff despite successful startup. This is a
short compatibility observation with frame capture, not a performance benchmark.

Normal exit stops game audio and rendering before the idle worker closes.
Both open/close RPCs, clock restoration, firmware restoration and CDRAM release
pass. The worker remains loaded until verified reboot. No production executable,
normal saves, settings or converted banks were replaced.

An earlier control `192111` reached the room but failed the host's screenshot
request readback: the renderer had already consumed that temporary file. It
remains failed and recovered. The runner now verifies the completed frame and
its game-log record instead of reading back the consumed trigger.

## Fixture decoding beside the real game

The separate game probe now also decodes four copies of a short Vorbis fixture
for eight complete passes while FNA renders the copied Summit session. Run
`194118` passes all 3,507,200 recorded PCM bytes against the independent reference,
all 928 jobs / 930 RPCs, and all 216 decode-window deadlines. Window delivery
totals 8,657,728 us, with a maximum of 56,867 us. The game continues to play
converted-bank FMOD audio; diagnostic decoded PCM is written to a file.

The replay thread joins before worker close. Normal game save and native exit
status 0 pass; recovery `194501` verifies all seven protected files. The frame
capture precedes replay, and game logs show rendered-frame progress during it.
This is not an exact pixel comparison during FNA decoding or an FPS benchmark.

Earlier run `193516` remains failed because its host checker incorrectly counted
stream opens and closes as decode opcodes. A preserved post-recovery audit finds
exact PCM, all 216 deadlines met, and complete cleanup. The corrected repeat
above uses the same executable and validates the actual opcode sequence.

A local 2 MiB layout investigation reduces the decoder heap by only 128 KiB
and replaces the fixture transport's oversized input/output regions with the
service's actual 64 KiB bounds. All 182 owned fixtures pass in 25 mixed groups,
with two full replays each and a peak arena use of 489,504 bytes under host
sanitizers. Another 169 short fixtures pass two cycles each through the actual
compact service body under sanitizers. Compact native shared-engine run `194752`
passes exact UI PCM, rejection of a corrupted descriptor before media access,
ordinary codec errors, close and reopen. It retains exactly 2,097,152 bytes;
recovery `194835` verifies all protected files. Compact normal clients `194959`
and external closures `195140`/`195506` pass cleanup and verified recovery.
Both external process-exit callbacks occur between RPCs. A client that exits
after observing a running decode also receives its process-exit callback later;
run `195816` remains failed for missing overlap, with verified recovery `200023`.
Actual callback/RPC overlap is still unconfirmed for the compact candidate.

Compact capacity run `200127` passes all 26,528,136 PCM bytes, 6,522 RPCs and
1,628 four-copy deadlines. Delivery totals 72.093 seconds versus 72.198 seconds
for earlier 4 MiB control `175158`, using the identical client executable.
The 0.15% difference does not establish a speed gain. Window p95/max are
52.583/65.515 ms, versus 52.664/64.658 ms in that control. Recovery `200544`
verifies all seven files. Compact game idle run `200708` also passes, with
recovery `200936`. The room renders correctly and exits normally. Its driver
LPDDR/CDRAM allocation is 65,656/88,064 KiB, recovering 2 MiB of graphics data
in CDRAM compared with the 4 MiB worker. This is a memory observation, not an
FPS benchmark. Compact replay `201018` passes the complete 3,507,200-byte PCM
comparison, all 930 RPCs and all 216 deadlines beside the game. Delivery totals
8,687,546 us, with a maximum of 56,582 us. Save, native exit and cleanup pass;
recovery `201317` verifies all seven files. The screenshot still precedes replay;
exact pixel comparison during FNA decoding remains outside this coverage.
The selected backend still reserves 4 MiB while lifecycle validation continues.

## Reusable file ownership

`vnz_vorbis_file.h` owns one bounded stream per open virtual file and delegates
sample lookup to the container. Layouts remain immutable; decoder, cursor and
callback state are per file. The adapter closes streams on sample changes,
preserves partial-read progress, and rejects further reads after failed close.
It contains no FMOD, filesystem or Vita dependencies.

Host sanitizer tests compare four interleaved files across two banks against
complete mono/stereo PCM, including a full track, seeks and error handling.
The one-window MeP-arena case and two-window host case pass. An optional native
FMOD probe builds with `VNZ_VIRTUAL_FILE=ON`; its default-off executable remains
byte-identical to the previously validated history probe. Desktop FMOD tests
pass three UI sounds within one PCM16 step and the authored City loop within
two, with matching onset/duration and no unmatched tails. Native reader UI
`201615` and City `202014` pass within one/two PCM16 steps after onset alignment.
The UI starts one 512-frame mixer block later; City starts 416 ms earlier. These
are audio-content comparisons, not equal-latency claims. City covers more than
30 seconds of common audible PCM, including its authored loop. Recoveries
`201714` and `202220` verify the protected player files. Game registration
remains pending.

A host inventory reads metadata from all seven owned original bank files:
six contain 4,969 samples, and the strings bank has no sample payload. Every
generated virtual file fits FMOD's 32-bit limit. Their combined prefix/suffix
metadata occupies 4,716,544 bytes; source indices, seekpoints, file caches and
FMOD's own allocations add to that. This must be budgeted before integrating
all banks into the game. No audio was converted for this inventory.

`vnz_vorbis_bank.h` now owns an immutable index, virtual layout and parsed packet
modes for each distinct setup/format. Setup lookup happens during preparation;
each playback file keeps its own decoder and position. A host sanitizer test
opens original music/SFX banks without reading compressed payloads, then checks
four interleaved readers against complete PCM and indexed seeks. Shared sources
must support absolute concurrent reads; the experimental FMOD binding uses
`pread`/`sceIoPread` and exact registered paths. Strings use ordinary reads.

The separate `VNZ_BANK_REGISTRY` probe loads all seven original banks. Desktop
UI, City loop and simultaneous City/UI comparisons pass within one/two PCM16
steps with matching onset/duration and no live readers after release. Those
first results preserve authored preload flags. They do not establish a viable
Vita memory budget: original City music reports non-streaming, which would
materialize whole PCM tracks. A subsequent candidate forces streaming only in
the virtual music-bank metadata, preserving compressed source files and SFX
preload behavior. Desktop UI, City and mixed-bank comparisons pass with this
streaming policy. A second mixed test defers UI sample loading until the music
is already streaming; that also passes within two PCM16 steps under sanitizers.

All seven private original-bank files on the Vita now match the clean Steam
install by byte length and SHA256. A read-only native hash helper passed three
standard vectors and independently matched five earlier FTP readbacks before
checking the complete set. Evidence is `registry-native-hash-20260925-205035`;
the protected player files were verified before and after it.

Native all-bank UI control `210534` and worker `210657` pass, with at most one
PCM16 step after onset alignment and clean callback/worker shutdown. Recoveries
`210614` and `210759` verify the protected files. Recording begins before bank
loading, so the raw onset shift does not measure event startup latency. UI's
unpause-to-audio interval is 10.8125 ms in both runs. Native City worker `211100`
passes 30.4866 seconds of common audible music, including the authored loop,
within two PCM16 steps. Its unpause-to-audio interval is 361.354 ms versus
350.688 ms in control `210841`, one additional mixer block. Peak PCM cache is
196,608 bytes; all 1,285 RPCs, callback cleanup and recovery pass.

Real-time mixed worker `211602` remains failed: a single onset alignment leaves
a peak difference of 8,424 PCM16 steps. Its 1,340 RPCs, seven banks and callback
cleanup pass, and recovery `211746` verifies the player files. Diagnostic
subtraction of the separately captured City music locates the first UI sound
458.667 ms later relative to music in the worker run. The first 200 ms of those
isolated UI residuals agree within three steps. That identifies a scheduling
difference, but does not validate the full combined recording. The test waits
for cold UI sample loading on its main thread while the real-time mixer keeps
advancing, so counting main-loop updates does not give equal event timing.

A separate controlled comparison advances the mixer from `System_Update`,
keeps asynchronous stream reads, and waits for audible music before counting
UI triggers. It is a content check, not a real-time performance measurement.
Desktop original/worker captures have identical onset and duration and differ
by at most two PCM16 steps under ASan/UBSan. Desktop FMOD's asynchronous thread
stacks were raised to 1 MiB for sanitizer overhead after its original-bank
control overflowed a default stack; native stack sizes are unchanged. The
failed host evidence remains in `bank-registry-paced-host-stack-failed`.
Native controlled original `212250` and worker `212523` also have identical
onset and duration, with at most two PCM16 steps across all 1,582,592 frames
(32.012 seconds after audible onset). All 1,381 RPCs and callback cleanup pass.
The mixer runs on the update thread in this test; this does not replace a
real-time multi-bank latency measurement. Both native executables and source
snapshots are preserved separately from the earlier real-time runs.

The separate `CV_VNZ_BANKS_PROBE` game build prepares the immutable bank registry
before FMOD initializes and redirects only seven known bank names. It releases
FMOD before closing the worker, including early managed failures. The copied
debug session uses title `VNZG00001`; the production title and converted banks
remain unchanged. Converted control `211851` reaches Summit `g-01`, captures a
frame, saves its copied debug session and exits normally. Its run remains
failed because the runner expected an obsolete memory-reservation log label;
the actual trace records the required 4 MiB range and clean open/close RPCs.
Recovery `212138` verifies all seven protected files and journaled cleanup is
complete.

Corrected converted control `212817` and original-bank game run `213146` both
pass in the same frozen executable. They render the copied Summit `g-01`
session, produce nonzero stereo music output, save debug slot 4 and exit
normally. Both screenshots were inspected. The original-bank run loads all
seven files through the registry, completes 2,111 worker RPCs, and reports no
callback errors or live readers at release. Peak PCM cache is 262,144 bytes.
Recoveries `213102` and `213433` verify the seven protected player files.

At the final memory sample, C heap use is 17,472 KiB for original banks versus
11,851 KiB for the converted control. Driver allocation is identical; both
report 22 MiB free USER_RW and 8 MiB free CDRAM. FMOD pool peaks are 12,579 KiB
and 12,950 KiB respectively. These are short, instrumented compatibility
observations, not FPS or continuous audio-quality comparisons. Music meters
prove audible output; they cannot exclude brief dropouts. Longer sessions,
chapter changes and normal reuse of the resident provider remain to validate.

## Chapter-route diagnostics and provider discovery

The first five-load route (`213922`) reached City, Old Site, Resort, Summit and
City again, but its renderer only honored the first capture request. It remains
failed. Recovery `214408` verified every protected player file and cleared the
owned test markers. The isolated bank probe now enables `CV_GXM_CAPTURE_REPEAT`
to permit repeated captures; production renderer behavior is unchanged.

The repeat (`214753`) captured all five expected scenes, saved debug slot 4 and
exited normally. Every image was inspected. It remains failed because the trace
reported no music output for the final City visit. Celeste reused its cached
City event description, while the trace still followed the last newly resolved
Summit event. This diagnoses missing evidence, not silent or successful City
audio. Recovery `215218` verified the player baseline and marker cleanup. The
trace now resolves a created instance's description path, including cached
descriptions. A fresh matched chapter pair is required with that change.

Automatic resident-provider discovery passes separately in
`worker-20260925-215321`. The first shim lookup returns the SDK's missing-library
error `8002d003`, after which the loader starts the provider. The second process
binds the same provider directly, without loading it again. Both UI replays are
byte-identical to the complete scalar reference, with generations 1 and 2,
68 RPCs, four clean engine sessions, and normal shim unload. Recovery `215401`
verifies all seven protected files. The new `vita/modules.[ch]` accepts caller
paths and has no game, FMOD or filesystem policy dependencies beyond module
loading. The selected backend remains the previously validated 4 MiB provider
`f1b760d8...`; the newly rebuilt provider was not used by this test.

The optional `CV_VNZ_AUDIO_CAPTURE_PROBE` adds a bounded music-bus recorder to
the isolated game. Its callback copies PCM and timestamps into preallocated
memory, then the game thread writes them after the requested capture completes.
It is built but has not yet been validated on hardware. Captured bus samples
will not directly prove delivery through the hardware output port.

The corrected converted-bank route `215452` passes all five chapter visits,
including nonzero stereo meters on the return to City. Its captures were
inspected, it saves and exits normally, and recovery `215919` verifies the
protected files. The original-bank candidate `215956` loses network access
just after launch. The last retrieved game log ends during assembly startup;
it does not establish that the reservation or decoder ran. This attempt stays
failed. As of 22:18, the device's two service ports refuse connections and
verified recovery is still pending. The retry queue waits for recovery and
journaled marker cleanup before launching the same frozen candidate.

Recovery now distinguishes an actual reboot request from a refused connection.
An initially offline device must first accept a reboot command, then complete
an observed offline/online cycle. Losing the command acknowledgement after
send is supported. Local simulated tests cover both cases and a device that
stays offline; a network outage alone cannot clear the recovery marker.

The watcher later sees both ports return at 22:20:31. Recovery `222031`
acknowledges a reboot and observes the device go offline, but times out before
it returns. No audio retry launches. At 23:11 the user initiates a power cycle.
Recovery now persists partial observations and supports continuing an already
requested reboot without issuing another. For `222031`, those partial facts
are imported from its preserved console with matching run/baseline and a log
hash. Completion still requires the device to return and every protected file
to verify. Host tests confirm resumed recovery never sends another reboot and
rejects mismatched ownership, absent requests and an online-only observation.

The user subsequently identifies a DHCP address change to `192.168.87.11`.
The active FTP and Companion runners now share `device.HOST`, with an optional
`VITA_HOST` override. Recovery resumes at the new address, verifies all seven
protected hashes and completes marker cleanup without another reboot.

Late logs retrieved before cleanup materially change the outage diagnosis:
the original-bank game had reached all five route scenes and produced nonzero
stereo meters in every scene, then continued running in City. The preserved
kernel log contains 60,541 completed RPCs spanning about 1,133 seconds, with no
reported transport or codec errors. There is no normal-exit record, so the
interrupted run remains failed. These logs are evidence of continued execution
after the connection was lost, not a completed content/lifecycle comparison.
Full files, hashes and analysis are in `dhcp-return-20260925-232118/`.

Fresh original-bank route `232319` passes all five visits, nonzero stereo music
in each scene, 10,981 worker RPCs, callback cleanup, debug-slot save and normal
exit. All five screenshots were inspected. Recovery `232728` verifies all
seven protected files. Instrumented FPS medians are similar or a little lower
than the converted control, depending on the room; this run does not establish
an audio-performance improvement. Continuous music recording is the next
validation step.

## Codec status and additional chapter music

The FSB stream adapter previously checked transport errors but could overlook
a delivered nonzero `vv_job_reply.status`. OPEN, DECODE, RESTART and CLOSE now
reject codec failures even when the transport call succeeds. Injected failure
tests reproduce the old bug and pass after the fix, alongside complete UI and
music PCM, interleaved readers and seeks under arm64 and x86_64 ASan/UBSan.
Evidence: `codec-status-proof.json`. The frozen chapter-route executable
predates this fix; successful-path native coverage of the revised adapter is
still required.

Additional desktop FMOD comparisons pass for City (including its loop),
Old Site, Resort, Summit and Reflection, with peak differences of one or two
PCM16 steps. The initial Farewell tests remain failed: the opening event needs
its authored `progress=1` parameter, and near-silent quantization differences
made a first-nonzero-sample detector misalign the final-room capture.

The host bank probe now accepts optional `VV_EVENT_PROGRESS`; native probe
behavior is unchanged. Fresh Farewell tests use the checkpoint parameters
(`part01`: 1, `final_run`: 3), 50 paused warm-up updates and exactly 1,200
playback updates, without audible-onset priming. Both original/virtual pairs
contain exactly 644,096 frames and agree within two PCM16 steps over the
**entire unshifted recording**, with no unmatched tails. All four captures
contain substantial audible output. Evidence and frozen host source are in
`chapter-audio-progress-host/`. These are desktop content checks, not native
performance or hardware-output measurements.

The `game-audio-rate-build` includes the codec-status fix and a 30-second
music-bus recorder using a dedicated USER_RW allocation. It records callback
timestamps without allocation or file I/O in the mixer callback. Its
City/Summit runner requires a passed, recovered original-bank chapter route.
The recorder locks the Studio bus channel group and flushes commands before
attaching its DSP. It uses the reported mixer rate: this game's native mixer
runs at 24,000 Hz, with 512-frame blocks and four buffers. No mixer setting is
changed to accommodate the recorder.

Three earlier recorder controls failed at initialization and were recovered;
their evidence remains preserved. Converted City control `234158` then passes:
720,000 stereo frames, 1,407 contiguous callbacks and successful release of its
3 MiB recording allocation. Callback gaps are 21,307 us median, 22,273 us p95
and 25,627 us maximum. Recovery `234459` verifies all seven protected hashes.
The original-bank comparison is pending. Bus capture alone does not establish
that hardware output was dropout-free. The analyzer uses each recording's
reported rate; synthetic offset and silence checks pass at 24, 44.1 and 48 kHz.

`game-autoload-build` and `run-game-autoload.py` test two complete game processes
sharing one resident provider. Converted control `235740` passes generations
1/2, first-load versus resident binding, music meters, save/exit, per-launch RPC
cleanup and the 4 MiB reservation. Original run `20260926-000344` completes its
first process and binds generation 2, but then fails during managed startup with
`FATAL mono_coop_mutex_lock ... STATE_BLOCKING with DO_BLOCKING`. Both tests
recover with all seven protected files verified. The original relaunch remains
unvalidated; successful provider binding does not establish a complete launch.

Local inspection finds a concrete GC boundary hazard in the following startup
hook: resolving `Water+Surface` used `mono_class_get_nested_types`, which does
not enter GC-unsafe mode before taking metadata locks. These hooks can run from
P/Invoke. The local candidate uses the documented slash separator with
`mono_class_from_name`, whose implementation establishes the required state.
`game-autoload-lookup-build` contains this change. Converted control
`20260926-003832` and original-bank run `20260926-004357` both pass two complete
launches with the same resident provider, including stereo music, rendering,
save/exit and cleanup. Recoveries `004307` and `004835` verify all seven
protected files. The prior fatal's exact caller has not been captured in a
native stack; these results validate the corrected launch sequence.

## Evidence and player files

### Continuous City audio and layered-stream capacity

Original-bank City capture `234651` completes 720,000 frames, 1,407 callbacks,
4,048 RPCs, normal exit and verified recovery `234943`. Its maximum callback
gap is 26,211 us versus 25,627 us for the converted control. No 10 ms silent
gaps occur. Nevertheless, the aligned mixes correlate only 0.7262, so capture
completion is not an audio-content pass. A second converted recording `235106`
matches the first exactly over their aligned overlap and recovers in `235357`.

Desktop original/FADPCM comparisons at both 48 and 24 kHz correlate above
0.9995. At 24 kHz, the packet-decoder adapter also matches original playback
closely with no alignment shift. Comparing each source stem against the native
game recordings isolates the discrepancy: the Venezia piano is 1,024 mixer
frames (42.667 ms) behind the synth and percussion. A fit with that individual
offset has only 0.441 PCM16 RMS residual. This is diagnostic evidence of layer
startup timing, not approval of a shifted mix. The converted stems all align
at the same frame. Evidence is in `city-stem-diagnostics/`, with the complete
source fixtures, decoded PCM and fitting script.

The matched 500 ms scheduling-lead experiment also fails synchronization.
Converted control `20260926-000838` has all three stems aligned. Original run
`20260926-001309` puts piano and percussion 2,304 mixer frames (96 ms) behind
the synth. The fitted residual is 0.446 PCM16 steps, but the uncorrected mixes
correlate only 0.7927. Thus a longer lead alone is not a validated fix. Recording,
normal exit, recovery and protected-file checks pass in both runs.

An optional isolated-game trace now buffers file callback timestamps, virtual
sample positions, and event starts. It writes only after FMOD release joins its
producers. Its first converted run `20260926-002117` failed because the one-shot
recording trigger was rejected before any FMOD capture setup; FTP can expose
an empty destination during upload. The runner now publishes verified temporary
files with FTP rename, journaling both names. Converted retry `20260926-002428`
passes recording, 27 event traces, normal exit, cleanup and recovery `002755`.
Original traces `20260926-002842` and `20260926-003424` both complete and recover,
with all three City stems aligned and correlation above 0.99952 against the
converted recording. These are two content passes with instrumentation, not a
fix for the preceding uninstrumented failure. Their initial music reads overlap
318/329 ms sound-effect reads. The first three music reads take about 95–118 ms
each, including waiting for the shared decoder. Both runs finish preparation
before the estimated common music origin. A shorter scheduling-lead comparison
is being prepared to reproduce missed preparation deadlines. No production
audio policy has changed.

The deliberately short 50 ms lead reproduces the timing failure with tracing.
Converted `20260926-004939` completes/recoveries in `005250`; original
`20260926-005342` completes/recoveries in `005643`. The original piano, synth
and percussion differ by up to 6,144 mixer frames (256 ms), with only 0.432
PCM16 residual after fitting each stem individually. That fit diagnoses the
error; it does not correct live playback. The converted control also has a
336-frame (14 ms) percussion offset. Thus neither 50 ms mix is an accepted
playback setting. Original initial reads take 83–120 ms and overlap a 332 ms
sound-effect read. These observations support the preparation-deadline
hypothesis. Evidence is in `city-short-lead-diagnostic.json` and both traces.

A separate host test finds a concrete capacity failure: Mirror Temple's main
event opens twelve music streams, but the default worker has eight slots.
Four music reads fail. `VV_JOB_STREAMS` is now configurable, retaining eight
by default and enforcing the one-byte handle-slot limit. A 16-stream host
candidate passes all reads, matches the complete 644,096-frame original-FMOD
reference within one PCM16 step, and leaves no live files or PCM caches. This
reference uses desktop FMOD; it is not a Vita throughput measurement. With the
MeP arena allocator, sixteen interleaved copies of a short UI sample and a full
138-second stereo track also pass two complete replays and reject an extra
stream without damaging the existing decoders. The selected hardware provider
is unchanged. Native capacity, memory and timing validation remain required.

### Shared decoder lookup candidate

File traces show decoder OPEN calls taking 20–33 ms during City music
preparation. Codebooks were already shared, but every decoder rebuilt its
mapping, floor and residue lookup tables. `VV_SHARED_LOOKUPS` (host) and
`VV_MEP_SHARED_LOOKUPS` (MeP) now optionally retain those immutable tables in
the setup. Both options default off. Table destruction precedes the metadata
they reference; PCM, overlap and packet scratch remain private to each DSP.

Both host variants pass all 182 fixtures byte-for-byte against the frozen
scalar reference, plus sixteen-stream interleaving, resets and setup-lifetime
tests. The arena variant also exercises the selected SIMD call-site models.
AddressSanitizer and UndefinedBehaviorSanitizer pass; Darwin does not provide
LeakSanitizer. Evidence is in `shared-lookups-validation-20260926-004610/`.

A matched arm64 arena benchmark averages 1,159.848 us per repeated decoder
open before sharing and 9.844 us afterward. For sixteen concurrent decoders,
peak arena payload falls from 474,272 to 363,584 bytes. These are host-only
measurements. The eight-slot MeP image and provider are archived in
`shared-lookups-source/`.

Native repeated-open control `20260926-005940` and candidate `010100` each pass
sixteen complete scalar-matched UI replays across two probe processes, then
recover with all protected files verified. Cached OPEN median falls from
8,138.5 to 1,527.5 us (5.33 times faster); cold OPEN falls from 39,625 to
33,055.5 us. These measure native RPC execution for the same repeated fixture,
excluding client wait and file I/O. App-exit test `010217` also passes resource
cleanup and a subsequent client; exit occurs between RPCs. It does not add
evidence for exit during a decoder call or power suspend. Native FMOD UI, City
loop and mixed-paced runs `010345`, `010443` and `010608` pass and recover.
UI/City onset-aligned maximum differences are one/two PCM16 steps; their capture
onsets differ. Mixed-paced matches the reference's onset and duration with a
maximum difference of two PCM16 steps over the full unshifted recording.
The uninstrumented default-lead City queue `shared-lookups-game-20260926-010756`
passes capture and recovery for its converted control and all three original
recordings. Content passes on the first two original launches (correlation
above 0.999536, zero layer spread), but fails on the third (`011836`): the piano
source position is 2,304 mixer frames ahead of the other layers, a 96 ms offset.
Global mix correlation is 0.8336785. The 0.441 PCM16 individual-stem fit only
diagnoses the offset; it is not a playback pass. All seven protected hashes
match after recovery `012146`. Shared lookups improve OPEN latency, but do not
resolve synchronization. A new traced executable retains the safe Mono lookup
and the same decoder provider to investigate the intermittent failure.

The traced comparison `012600` / `012953` passes execution and recovery
(`012906` / `013255`), but original-bank content fails despite zero sustained
layer spread. At capture frames 181504–181760, the piano repeats samples from
2,304 mixer frames (96 ms) earlier. At 183040–183296, the synth and percussion
do the same. Substituting those earlier samples explains each bad block within
0.458 / 0.422 PCM16 RMS. This is diagnostic evidence, not an accepted correction.
The unmodified recording has 26.975 PCM16 stem-fit residual.

The faults overlap a 302 ms sound-effect read (sample 1393) and slower music
refills. They establish that the 100 ms decode buffer can also fail during
playback; startup scheduling alone does not cover the problem. Evidence:
`city-stale-buffer-proof.json` and the trace/PCM in `game-audio-20260926-012953`.
The isolated game now has an optional, getter-verified decode-buffer override.
The next matched experiment uses 200 ms in both modes with the normal lead.
The production executable and its audio configuration remain unchanged.

The fresh baseline is
`work/venezia-vorbis-20260925/player-baseline-20260925-062145`.
It includes the current executable, managed DLL, setup helper, saves 0/1,
settings and graphics configuration. Probe runners use this baseline instead
of an executable from an older audio experiment. No player files are restored.

Passing wait baseline: `lock-isolated-20260925-062441`.
Failed display cycle: `lock-isolated-20260925-062735`.
Verified recoveries: `recovery-20260925-062615` and
`recovery-20260925-063157`, under `work/venezia-vorbis-20260924/`.
New builds, console logs and continuation notes are under
`work/venezia-vorbis-20260925/`. Probes run in the separate `VNZP00001` app and
serialize all device operations with `work/vita-native-probe.lock`.

The matched 200 ms City experiment also fails repeated validation. The first two
original launches (`013900`, `014224`) have aligned layers and sub-one-PCM16
source-fit residuals. The third (`014550`) has percussion 4,736 mixer frames
(197.333 ms) behind piano/synths, with mix correlation 0.959249. All three
recordings complete and recover; those execution passes do not establish correct
playback. The 200 ms configuration remains experimental. A fresh traced build
preserves the buffer override to distinguish preparation delay from interruption
during playback. Production audio still uses the converted banks.

The traced 200 ms comparison (`015109` / `015444`) reproduces a 197.333 ms
layer offset: piano is ahead of synth and percussion. The shifted source fit has
0.442 PCM16 residual, so the offset persists throughout the recording without
the short faulty spans seen in the 100 ms traced run. The initial music reads
take 62–113 ms and overlap a 250 ms sound-effect load. This does not distinguish
startup failure from an interruption before recording starts. The largest
522 ms music read occurs after recording and is excluded from that diagnosis.
Recovery `015742` verifies all protected files. The next matched experiment
uses 400 ms decode buffering and a 1,000 ms Studio scheduling lead.

A separate desktop FMOD test enables `FMOD_INIT_VOL0_BECOMES_VIRTUAL` for Mirror
Temple's twelve-layer event. It does not reduce work: both settings produce
thirteen music file opens and 2,562 reads. Each mode's full recording is
byte-identical across the flag change; the virtual decoder differs from the
original by at most one PCM16 step over 644,096 frames, with identical onset.
The flag remains an optional host-only diagnostic and is not a performance win.

### Repeated City playback at 400 ms

The matched 400 ms decode buffer / 1,000 ms scheduling lead comparison passes
three fresh original-bank launches (`020242`, `020636`, `021011`) against the
converted control `015842`. All three have zero relative layer spread, global
mix correlation above 0.9995 and original-source residual below 0.445 PCM16.
Each run completes normal shutdown and verified reboot recovery, preserving all
seven protected player files. Screenshots confirm the requested City room.
This covers three 30-second music-bus recordings, not hardware output or all
chapters. Summit is now testing the same getter-verified settings.

A local generic MDCT prototype interleaves two independent butterflies across
IVC2 lanes. It passes 512 randomized full transforms and all 182 complete sample
fixtures byte-for-byte under ASan/UBSan, including sixteen-stream reset checks.
The frozen `interleaved16-source` candidate has not run on hardware. Its
17.5–18 static instruction bundles per butterfly are an assembly observation,
not a speed measurement. Native comparison will use the identical client and
full 138-second track as the sixteen-slot shared-lookup baseline.

Summit comparison `021438` / `021826` also passes at 400/1,000 ms. The shared
697,472 frames (29.061 seconds at 24 kHz) correlate 0.9998487; every audible
one-second window exceeds 0.9997139, with no detected silent gaps. Both requested
room screenshots and all seven protected hashes pass inspection/verification.
This is a matched music-bus comparison without an independent Summit stem fit
or hardware-output recording. Recoveries are `021745` and `022153`.

### Sixteen-slot native baseline

The frozen `worker-shared-lookups16-build` provider passes repeated decoder
opens across two processes (`022231`, recovery `022316`), plus owner-exit cleanup
and a subsequent client (`022353`, recovery `022443`). The exit callback occurs
between RPCs; it does not establish a new in-flight-exit result.

| Workload | Complete PCM | Decode delivery | Late windows |
| --- | --- | ---: | ---: |
| Sixteen UI copies (`022514`) | 438,400 bytes exact | 4.357 s / 190.8% of playback | 27 / 27 |
| Four full-track copies (`022609`) | 26,528,136 bytes exact | 71.949 s / 52.1% of playback | 0 / 1,628 |

The full-track window p50/p95/maximum is 42.975/52.525/61.382 ms. Decoder RPCs
account for 65.124 seconds; the delivery figure includes transport waits and
logging. Both runs reclaim resources and recover with all seven protected
hashes verified (`022538`, `022833`). Sixteen slots are correct, but these
measurements do not support sixteen simultaneous real-time copies.

Native FMOD UI (`022917`) and City (`023014`) match within one/two PCM16 steps
after onset alignment. The mixed-paced test (`023146`) has identical onset and
duration and differs by at most two steps across the unshifted recording. All
three recover. The first actual Temple comparison is now testing the baseline
with the accepted 400/1,000 ms game settings.

Additional overlapping 512-frame audio diagnostics find no window below 0.99
correlation in the three accepted City captures or Summit. Their minima are
0.997926 and 0.998768 respectively. The known 100 ms stale-block failure has
four windows below 0.98, reaching 0.843144. This adds sensitivity to short faults;
it is not a hardware-output recording or a new threshold for untested chapters.

### Temple exposes sustained underruns

Mirror Temple fails the matched original-bank comparison at 400 ms buffering
and a 1,000 ms scheduling lead. The untraced pair (`023337` / `023711`) has only
0.05963 mix correlation. A fresh converted repeat (`024151`) is byte-identical
over 576,640 aligned frames, ruling out ordinary variation in the control.
The converted mix fits the original lightreverse and whispers stems at one
shared source position. The original-bank recording does not fit a continuous
source: short spans match, but source position falls behind in 9,600-frame
(400 ms) steps. It contains 313,792 frames in exact stereo repeats of at least
256 frames at that lag. These fits diagnose the failure; they do not correct
or validate playback.

The traced repeat (`024617` / `025211`) reproduces the mismatch, with correlation
0.05668. Its twelve Temple streams deliver only 8.19–10.15 seconds of source
audio during a 30.001-second recording. Music read callbacks occupy 19.150
seconds; decoder RPCs wholly inside the recording occupy 13.213 seconds. This
is a sustained throughput failure, so scheduling lead alone cannot fix it.
There are no bank callback errors. Both screenshots show the requested room,
and recovery `025456` verifies all seven protected player files. An earlier
trace attempt (`024939`) hit the known startup code-lock stall and was excluded
after verified recovery `025109`.

The frozen interleaved MDCT candidate is now undergoing native correctness,
exit and capacity comparisons. A separate, locally built VThread arithmetic
probe tests the published dispatch wrapper and private-memory handoff before
any attempt to run the decoder concurrently. Neither experiment changes
production audio.

The native interleaved MDCT comparison completes with exact PCM, normal recovery
and identical clients. Four full-track streams take 71.048 seconds versus the
71.949-second baseline (1.25% less delivery time; 1.47% less RPC time). All 1,628
deadlines pass in both. Sixteen UI streams improve 2.67% in delivery time but
still miss all 27 deadlines. These single pairs do not establish repeatability,
and the small change does not solve Temple's capacity deficit. The candidate
remains an optional experiment rather than the selected decoder.

The first VThread probe checks four serial child transformations exactly, then
fails its context-delete return-value check. The sample does not specify a zero
success result for that function, and firmware inspection finds no normalized
return. A revised probe records the raw return without interpreting it, while
retaining the full arithmetic and guard checks. The first run's recovery is
now verified. The revised probe (`125914`, recovery `125948`) passes 48 child
executions and both exact PCM replays, with normal resource release and reopen.
Its raw context-delete return is consistently `0x1c0`.

A second probe (`130254`, recovery `130323`) passes 48 protected-source/private-
destination handoffs, including a retained parent protected reader on alternate
passes. Every input word remains unchanged; output and guards match exactly.
The source maps to `0x203e0000` in both tasks and both access modes. These are
observations for the tested mapping, not permission to borrow another task's
private pointers. Both runs verify all seven protected player files afterward.
Grouped dispatch and concurrent decoding remain unvalidated.

Separately, a host prototype synthesizes packets with six workers and commits
their overlap in order. All 194 complete fixtures, including Temple's twelve
stems, match the scalar reference across two replays under both ASan/UBSan and
ThreadSanitizer. Each task receives a fixed 64 KiB scratch allocation; none grows
it or adds an allocation chain during synthesis, and observed use peaks at
16,896 bytes. This supports a bounded scratch design for these assets. Native
mapping, grouped dispatch, job boundaries and throughput remain unvalidated.

September 26 update: the one-, two- and six-child firmware probes now pass,
including protected input, disjoint private output, individual completion waits
and a private/firmware stack round-trip. The bounded-job host prototype also
passes all 194 fixtures under ASan/UBSan with eight streams and varied output
windows. Its complete ThreadSanitizer run also passes all 194 fixtures, covering
5,022,339 packet syntheses. These are separate from native decoder acceptance.

The first native packet-parallel decoder exposes sparse PCM mismatches during
longer replay and stream-reuse tests. They also occur with every SIMD kernel
disabled. Diagnostics confirm matching compressed input but occasional
differences between child synthesis and owner recomputation. Task guards and
normal cleanup pass; production files remain unchanged after verified recovery.
The parallel implementation remains isolated under `work/` until these
correctness failures are understood. Investigation and exact evidence paths are
recorded in `work/venezia-vorbis-20260925/parallel-decode-investigation.md`.

A matched lower-clock control is promising: the exact same scalar MeP image
passes both long replays at 222 MHz, including 2,144 packet-by-packet owner
comparisons. Sequential child dispatch also passes at 333 MHz. The cause of the
concurrent 333 MHz discrepancies is unresolved; neither a speedup nor reliable
SIMD decoding at 222 MHz has been established yet.

The subsequent 222 MHz SIMD runs pass both long UI replays (`141403`), active
owner exit followed by another exact client (`141537`), sixteen UI voices
(`141707`), and four complete music voices (`141813`). Every run completes
reboot recovery and verifies the seven protected player files. The exit callback
occurs between RPCs, so it is not a new in-flight interruption result.

| Workload | Serial delivery | Parallel delivery | Parallel late windows |
| --- | ---: | ---: | ---: |
| Sixteen UI voices | 4.357 s | 3.135 s | 27 / 27 |
| Four full music voices | 71.949 s | 63.717 s | 1 / 1,628 |

The clients are byte-identical and all PCM matches the scalar references. These
single comparisons show 28.0% and 11.4% less delivery time respectively, but do
not establish sufficient capacity for Temple. The lone music miss takes 2.669 s;
its decoder RPCs account for only 45.655 ms. Replaying the diagnostic packing
rules identifies a full 1 MiB trace buffer at that exact window. The new batch
messages caused a synchronous flush during decoding.

An isolated logging correction adds dictionary entries for those messages.
The unchanged full trace occupies 603,586 packed bytes. ASan/UBSan round trips
all 26,101 real trace lines and 10,000 arbitrary-byte cases, including bounds
and malformed records. The MeP image and all clients remain byte-identical;
hardware revalidation of this provider passes. The repeated full music run
(`142601`) matches all PCM, meets all 1,628 deadlines, and takes 61.007 s, with
a maximum window of 66.863 ms. Decoder RPC time remains 53.913 s, effectively
unchanged from before the logging fix. The sixteen-UI repeat (`142510`) takes
3.119 s with exact PCM but still misses all 27 deadlines. All recoveries verify
the protected files. Native FMOD validation is now in progress; no production
audio migration follows from these isolated results.
