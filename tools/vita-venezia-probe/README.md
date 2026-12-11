# Independent Venezia probes

These executables run in the separate `VNZP00001` app. They are experimental
diagnostics, not a production media service. Keep Celeste's executable, banks,
saves and settings intact. An unresolved kernel call must retain its mappings
and process until recovery; never use app destruction as timeout cancellation.

## Process lifecycle observer

`lifecycle.self` loads `lifecycle.skprx`, waits, then unregisters the observer
and unloads it. It does not load custom MeP code, patch firmware or acquire media
resources. The process event callbacks append to a bounded in-memory log and
return immediately. They perform no file I/O and do not change event results.
The kernel log is written after unregistering the callbacks.

The private probe directory's `lifecycle.txt` contains two integers: duration
in seconds (1–240) and whether to tick all idle timers (0 or 1). Compare idle
runs with and without the tick to investigate screen-off/process suspension.
The user log records elapsed time and power/delay return codes. If an idle run
is suspended, turn the display on to let it finish; do not kill the process
while its observer is registered. Hardware controls pass registration and unload.
Both an explicit screen-off cycle and a longer idle observation recorded process
suspension despite VitaCompanion's standby inhibitor, then resumed cleanly.

`VNZ_PROBE_LIFECYCLE_TRACE=ON` additionally records the calling thread and process
state around reset preparation and media unlock in the existing smoke/mailbox
bridge. It leaves reset ordering and decoder behavior unchanged. A successful
build is not proof that the firmware lifecycle is safe.

The optional `mailbox-power-tick.txt` value `1` refreshes all idle timers during
the mailbox benchmark, outside timed decode windows. A complete four-voice run
passes exact PCM, deadlines and shutdown with it enabled. It does not implement
manual suspend handling or permit an active process to be killed.

`VNZ_PROBE_LOCK_CONTROL=ON` is a separate syscall diagnostic with no firmware
reset, patch or MeP execution. It holds/releases the process's media activity
count, then tests the same PLS fast mutex used by reset preparation. Its normal
30-second baseline passes. A controlled screen-off test reproduces
`THREAD_SUSPENDED` at the mutex, without any decoder or firmware changes. That
run then executes the syscall body twice despite one user invocation, so a
successful return alone cannot establish exactly-once execution. The control
requires the known wrapper fingerprint and must not use a clock override.

`VNZ_PROBE_LOCK_REENTRY=ON` adds two request tokens and a retained control phase.
The `repeats` descriptor field is a token in this mode; no decoder is run. After
a cancelled mutex attempt, reentry retries only that mutex. A completion word
in the control's user allocation distinguishes completion from a syscall that
returns before retry. A user timer thread keeps the baseline awake; explicit
display-off remains available. This is a diagnostic, not a decoder cleanup
implementation. The first variant, which returned a positive pending status,
did not resume and required a verified software reboot. Do not deploy it as a
media lifecycle fix.

`VNZ_PROBE_LOCK_PHASE` splits that tokenized control into `wait` (a bounded kernel
delay only), `counter` (the delay plus media lock/unlock), or `both` (the original
counter and PLS mutex sequence). `wait` and `counter` require the reentry control.
The log identifies the selected phase so the host can reject unexpected media
operations. These variants isolate suspension from decoding and firmware reset;
they do not change the decoder transport.

`VNZ_PROBE_PRESERVE_CALL_CONTEXT=ON` omits the outer TPIDRURO wrapper only in
the no-reset lock controls. Earlier display-on tests remained at the lock screen
and did not establish resume. The visible LiveArea URI wait control now passes
real suspension, automatic syscall reentry, exactly-once token completion and
cleanup with this option. The corresponding wrapped control fails to resume.
Counter/mutex variants are tested separately; the option is not enabled for the
decoder. Its mailbox loop and reset phases require explicit cancellation and
replay handling before the same change can be considered there.

`VNZ_PROBE_USER_WAIT=ON` moves the two 30-second delays to the user caller after
each short syscall returns. It retains the same module, shim, tokens and return
observer, isolating the long kernel wait from the surrounding probe. It requires
the tokenized wait-only control and cannot propagate a kernel wait cancellation.
This control also remains suspended after display-on, after its first custom
syscall has already returned. A fresh lifecycle-only observer has the same
problem. These findings invalidate attributing the current failures specifically
to a pending custom syscall; wake conditions remain under investigation.

`lifecycle-visible.self` presents a static native-resolution frame before loading
the observer. The first framebuffer must use `SCE_DISPLAY_SETBUF_NEXTFRAME`;
immediate submission is rejected before observer registration. This visible
control still fails to resume in the current display-cycle tests.

`VNZ_PROBE_WAKE_TICK=ON` adds a bounded kernel timer to the lifecycle observer.
It leaves the first 40 seconds untouched, then refreshes all idle timers once
per second through second 110, or until normal module shutdown joins it. The
host requests display-on around second 45 and collects `lifecycle-wake.log`.
This tests whether an expired display timer immediately resuspends the process;
it does not implement decoder suspend handling or hold the media activity count.

`VNZ_PROBE_EVENT_WATCH=ON` periodically copies published process events and
queries the owner's status from an independent kernel thread. Its separate
`lifecycle-watch.log` remains observable while the user process is suspended.
The thread stops after 320 seconds or joins during normal unload. It does not
change event results, power state, thread flags or media ownership. Process
callbacks still only append records; the watcher performs the file I/O.

`VNZ_PROBE_CAPTURE_DISPLAY=ON` optionally captures the two display planes at
second 55 of that observation. It queries the current owners and uses checked
process-aware row copies, without changing power, display ownership or buffers.
Each `lifecycle-planeN.rgba` begins with four little-endian 32-bit words: width,
height, pixel format and packed row width, followed by RGBA pixels. A missing or
partial image is not evidence of a blank screen; inspect the logged copy results.

`suspend-user.self` is a prepared module-lifetime comparison, configured through
`suspend-control.txt` (stage, duration, idle-tick flag). Stages 0–4 add an observer,
the wait-only provider, its user shim, a completed short call, and shim unloading
before the user wait. It requires the no-wait bridge and has not yet been tested
on hardware. Never use the real decoder bridge with this control.

`VNZ_PROBE_RETURN_WATCH=ON` records the caller's process/thread status from a
bounded, read-only kernel thread after the syscall body returns. It blocks
module stop until the observer finishes and never modifies suspension flags.
`VNZ_PROBE_PROPAGATE_SUSPEND=ON` preserves the actual mutex cancellation error
for the reentry control. That variant also remained suspended after display-on,
a normal PS-button press and an AppMgr foreground request. Its body returned
`8002802d` and released the semaphore; the failed control was recovered through
a verified reboot. No deferred decoder-cleanup implementation is validated.

Build the observer separately:

```sh
cmake -S tools/vita-venezia-probe -B work/vnz-lifecycle
cmake --build work/vnz-lifecycle \
    --target lifecycle.self-self lifecycle.skprx-self
```
## LiveArea control

`VNZ_PROBE_LIVEAREA_URI=ON` makes the lifecycle observer request its own LiveArea
after five seconds through the normal AppMgr URI. The tokenized no-reset lock
control can use the same option from its timer thread while the main thread
waits in the custom syscall. A host must foreground the same app afterward and
verify actual process suspension/resumption; a successful launch command alone
is insufficient. The option is off by default and changes no system plugins.


## Experimental bounded-call transport

`VNZ_PROBE_SHORT_CALLS=ON` builds separate `short-bridge.skprx` and
`short-user.self` targets. They require the dynamic syscall shim. They are
**not interchangeable with the mailbox bridge/client**, and do not replace
Celeste's transport. The fixture harness is reused to compare identical PCM.

The provider retains a mapped arena between short OPEN/JOB/CLOSE syscalls and
holds the media counter only during each RPC. Sequence numbers and retained
phases prevent duplicate requests or syscall replay from repeating decoder work,
mapping, reset or cleanup. The only retryable native failures are suspension
before acquiring the media counter or the reset preparation mutex. Ambiguous
hardware errors keep the allocation alive for the established reboot recovery.
`short_state_test.c` injects cancellation and fatal errors into the portable
phase engine under host sanitizers. Real hardware lifecycle validation is separate.

The user client reads private `short-replay.txt` (0/1; default 1) to deliberately
repeat every completed syscall and compare its cached reply. `short-suspend.txt`
contains a job threshold and mode (default `0 0`). Mode 0 requests LiveArea
between jobs; mode 1 uses a timer thread during a diagnostic held call. Mode 1
requires a bridge built with the matching `VNZ_PROBE_SHORT_HOLD_SEQUENCE`.
Both use a separate lifecycle observer. The host must observe real suspension before asking
for foreground and must compare the complete PCM after resume. Display storage
remains owned until process exit. A normal close joins no worker because this
transport has no kernel idle loop. The idle syscall provider still needs reboot
cleanup. **Owner hard-exit cleanup is not implemented; never destroy an active
short-call session.**

The baseline and both LiveArea controls pass complete byte-exact stereo PCM,
one RPC per new sequence despite deliberate duplicates, reset/patch restoration,
unmap and verified reboot. The held-call observer needs a larger bounded event
buffer (`VNZ_PROBE_EVENT_CAPACITY=2048`) because process-stop polls fill the default
256 records. Overflow invalidates lifecycle evidence. These controls do not
establish full device power suspend, reset cancellation or owner-exit cleanup.

`VNZ_PROBE_MEP_CLOCK=333` on the short bridge saves and overrides the execution
clock per RPC, restoring it before media unlock. Two consecutive hardware fixture
sessions pass exact PCM and restoration. Keep this build separate from default
clock and diagnostic-delay controls. Allocate the decoder arena before any
framebuffer: the current image is linked to the start of physical CDRAM.

## Ownership diagnostics

`provider-lifetime.self` loads an idle short-call provider and reads its metadata
before and after shim binding, unbinding and ordinary unload. It makes no session
request. `provider-inspect.skprx` only queries tables and checks their bounds;
it does not unregister libraries or patch module state.

`owner-exit.self` is a separate no-media process-exit control. Its private
`owner-exit-mode.txt` selects normal exit (0) or a wait for host destruction (1).
The bounded observer records process/thread context and checks a four-byte user
sentinel in exit/kill callbacks, without changing callback results. It keeps no
file descriptor across exit. A subsequent `owner-exit-collect.self` launch
unregisters and unloads the observer, collecting its records. This establishes
context and memory ordering only; it is not decoder hard-exit cleanup.

`VNZ_PROBE_OWNER_MAP=ON` extends only this exit control with a 256 KiB retained
CDRAM mapping. It releases the owner's range through the PID-specific API and
unmaps it in the exit callback. Trace overflow cannot suppress cleanup. Normal
exit passes both releases exactly once; hardware quiescence and decoder reset
ordering remain separate requirements.

`VNZ_PROBE_OWNER_PLS=ON` adds a read-only process-storage observation to the
unmapped exit control. It fingerprints the codec wrapper, reads its storage key,
and queries existing owner/kernel storage without requesting creation. Snapshots
record selected fields at startup and process events. This control has no codec
or reset calls, and cannot establish safe decoder teardown by itself.

`VNZ_PROBE_KERNEL_RESET=ON` builds a separate kernel worker that uses only the
existing kernel codec storage. It pairs preparation, readiness polling, reset
and resume twice, checking the storage flags throughout. Both sequences pass
on hardware, followed by clean thread deletion and module unload. It does not
run a decoder or allocate media memory.

`VNZ_PROBE_OWNER_KERNEL_ARENA=ON` retains 4 MiB of explicitly kernel-owned CDRAM
across forced user-process exit. It checks both endpoints of all 1,024 pages and
every stored word before freeing the block. The native lifetime test passes at
physical address `0x20000000`. Address translation can return a positive success
value; the collector accepts all nonnegative results and logs the raw value.

`VNZ_PROBE_KERNEL_MEMORY=ON` separately tests allocation, the MeP address mapper,
PID-specific range release and free from a kernel worker, without RPCs or reset.
The user mapper rejects kernel CDRAM with `80024b0e`. Adding
`VNZ_PROBE_KERNEL_DIRECT=ON` isolates its underlying operations: permission-based
retention fails, while PID-specific retention/release and physical-vector
translation pass twice, as do full data verification and freeing the block.

`VNZ_PROBE_KERNEL_DECODE=ON` tests service bootstrap and close using the validated
PID-specific kernel range reference. Its runner requires successful direct-memory
and reset controls; it fingerprints firmware and retains ambiguous ownership for
reboot. Native bootstrap, SIMD self-checks, close, paired resets, clock/firmware
restoration, range release, free and worker unload pass.

`VNZ_PROBE_KERNEL_REPLAY=ON` adds complete packet-job replay. The host
`vv_record_jobs` tool records requests and expected replies from the scalar
decoder, plus an independent PCM file. The native worker validates every reply
and complete PCM, keeping all buffers and file handles in the kernel process.
The UI fixture passes all 29 jobs and all 109,600 stereo frames byte-for-byte.

`VNZ_PROBE_KERNEL_OWNER_EXIT=ON` waits between jobs with media unlocked until
the launching app exits. Its callback records the event without waiting for
hardware or accessing app memory. The kernel worker then completes the replay
and cleanup; a second app collects and unloads it. This native test passes.
`VNZ_PROBE_KERNEL_ACTIVE_EXIT=ON` instead permits exit during replay and records
callback/RPC timestamps; only actual overlap establishes an in-flight exit test.
A 795-job long-track run now records the final kill callback inside a decode RPC,
with full exact PCM and cleanup passing. The 64-entry process-event trace also
records the preceding stop stages without logging inside those callbacks.
These are isolated controls, not a native client transport or power-suspend proof.

The portable `worker_queue` core is preparatory work for that transport. Host
sanitizer checks cover lost submit/result replies, changed duplicates, owner
loss before and after worker take, stale completion across 10,000 generations,
transport failure and counter exhaustion. Its reusable implementation now lives
under `src/venezia-vorbis/vita` and is connected to the asynchronous worker below.
Hardware quiescence remains an independent prerequisite for queue release.

`VNZ_PROBE_RESIDENT_CONTROL=ON` builds a no-media ownership control with a
distinct versioned syscall library. Its portable `resident_lease` core requires
an observed generation plus nonce to attach, caches duplicate attach/detach,
rejects stale generations, and refuses to reclaim unresolved owner resources.
The native control passes three separate processes sharing one provider.

`VNZ_PROBE_RESIDENT_DECODER=ON` adds `resident-decoder.skprx`,
`resident-decoder-client.suprx` and `resident-decoder-user.self`. It requires
short calls with no diagnostic hold. Its separate library wraps the existing
bounded-call engine in a 64-byte versioned request. It accepts detach only after
the real transport is idle: no open/failed/incomplete request, mapping, locked
range, firmware patch or media lock. Only a new lease resets replay sequences.
Three consecutive hardware processes pass complete exact PCM, cached replies,
stale-generation checks, rejected premature detach and complete close before
handoff. `resident-existing.txt` selects initial provider loading (0) or binding
the existing provider (1). Never mix these binaries with the older session shim.
**No decoder hard-exit reclamation is implemented.** Keep an unresolved owner
alive for reboot recovery; process death alone is not proof of hardware quiescence.

`VNZ_PROBE_WORKER=ON`, with `VNZ_WORKER_IMAGE` pointing to a validated MeP ELF,
builds the separate resident `VvWorkerV1` provider, dynamic client shim and replay
client. The image is validated and embedded at build time. Packet requests and
PCM are copied through bounded submit/poll syscalls; only the kernel worker
owns decoder resources. See [the backend contract](../../src/venezia-vorbis/vita/README.md).
`worker-config.txt` contains `existing mode`: mode 0 replays and closes, mode 1
exits with the engine open, mode 2 replays until the host closes the app, and
mode 3 exits immediately after submitting OPEN. Exit modes require prior proof
of the underlying kernel ownership and successful ordinary client replay.

Run `162328` passes two normal clients, four full engine open/close sessions,
68 RPCs and complete exact PCM in each process. It checks changed duplicates,
stale generations, ordinary codec errors, insufficient output capacity and
failed output/reply copies. Recovery `162405` verifies all seven player files.
The initial client failure was a native error-code mismatch: the Vita delivers
a syscall return of -2 as `bffffffe`. Native boundary errors now use explicit
error values; copied job statuses remain portable. A per-call receipt ID also
guards reply delivery. Normal exit with the engine open (`162526`), forced
closure during playback (`162718`) and cancellation before queued work starts
(`163053`) each pass cleanup and a complete replay in the next process. The
forced-closure callback occurred between RPCs; the earlier kernel ownership
control `155154` is the separate proof of closure during an actual RPC.

`VNZ_WORKER_BUFFER_LOG=ON` buffers diagnostic output in the probe
wrapper and flushes it at lifecycle/error boundaries. It avoids per-RPC SD
writes during real-time audio tests. A missing or truncated trace still fails
the host's exact RPC accounting. This changes only the logger; it remains off
by default and requires fresh native validation for the resulting provider.
`VNZ_WORKER_LOG_BYTES` defaults to 1 MiB and accepts 2, 4 or 8 MiB for long capacity
tests. Filling the buffer forces an SD write, so choose enough diagnostic
storage to hold the whole measured interval when isolating decoder capacity.
On the current console, 2 and 8 MiB static buffers fail module loading with
`SCE_KERNEL_ERROR_NO_FREE_PHYSICAL_PAGE`. `VNZ_WORKER_PACK_LOG=ON` instead uses a
small lossless dictionary within the original 1 MiB buffer. It expands the
original text in 4 KiB write batches at flush boundaries, so existing trace
validators remain unchanged. Host sanitizer checks round-trip all 19,578 lines
of the four-stream trace (1,829,739 to 453,451 bytes), exercise 10,000 arbitrary
byte strings, and check malformed records and buffer limits.

`worker-capacity.self` decodes one to eight copies of `decoder.vvp` through the
reusable resident client. `capacity-config.txt` specifies the copy count. It
times complete 16 KiB PCM windows, including transport and waits, compares all
voices, and writes one full PCM capture plus the per-window timing records.
Fixture reads, cross-voice comparisons and capture writes are outside those
windows. Clock settings are ARM 444 MHz and MeP 333 MHz. Deadline results are
reported separately from PCM correctness; repeated fixtures do not establish
gameplay capacity.

`VNZ_CAPACITY_GRAPHICS=ON` adds a concurrent GXM thread after the worker reserves
its arena, plus a separate `graphics-control.self`. The thread draws 120
textured quads per frame, checks 480 pixels per frame, and captures the entire
last framebuffer for independent comparison. It continues for ten frames after
worker close. Recorded frame intervals can be compared with decoder RPC times;
overlap denotes concurrent callers, not measured GPU utilization.

Graphics-only control `181135`, UI capacity `181310`, and full four-copy music
`181508` pass with verified recovery. The long run passes all PCM bytes, all
1,628 deadlines, sampled pixels in 5,050 frames and the full final framebuffer.
Its delivery time is 72.456 seconds (52.44% of playback), versus 72.198 seconds
in the earlier no-graphics resident control. This synthetic workload is not
the FNA renderer or a gameplay benchmark.

`worker-lifecycle.self` is a separate resident-worker suspension probe.
`worker-lifecycle-config.txt` contains `worker mode`: worker is 0 or 1, while
mode is baseline (0), LiveArea (1), or full standby (2). A kernel observer must
independently confirm the same process suspends and resumes. Worker modes
compare a complete recorded replay, with the transition between decode jobs.
Full standby needs a person to wake the console; it has no automatic wake path
and is not exposed by the unattended runner. Baseline `175711` and LiveArea
run `175817` pass complete UI PCM and cleanup. The latter records a 4.65-second
suspension in the same process between jobs. Full device sleep remains untested.

`media-user.self` is a separate native JPEG coexistence control. Configuration
`media-config.txt` selects standalone JPEG (0), JPEG between Vorbis jobs (1),
concurrent JPEG/Vorbis callers (2), or JPEG initialized before worker open and
kept initialized through worker close (3).
It checks deterministic output, allocation guards, every recorded audio reply,
complete PCM, and JPEG decoding after worker close. Run the standalone control
before the worker variant. The local export declaration corrects VitaSDK's
JPEG decode argument order, following libvita2d_sys and Vita3K. All four modes
pass on hardware. Long concurrent run `171559` checks all 26,528,136 reference
PCM bytes and 238 exact JPEG outputs; native-first run `172009` checks 32 JPEGs
and the complete UI reference. Both pass cleanup and verified reboot recovery.
Concurrency here means overlapping API calls, not proven simultaneous hardware
execution. `VNZ_MEDIA_OBSERVER=ON` adds low-rate diagnostic thread snapshots.
These long probes refresh `POWER_TICK_DEFAULT`: Companion's no-sleep lock alone
does not prevent display-idle application suspension.

## Real-game reservation probe

The root project's optional `CV_VNZ_RESERVE_PROBE=ON` builds the launcher as
the separate `VNZG00001` title. `game_reserve.c` reads
`venezia-probe/game-reserve-enable.txt`: `0` runs the game control, and `1`
opens the validated worker before SDL/GXM initialization. Free memory is logged
before reservation, after reservation, after SDL and at decoder close.

Game audio continues through the existing FMOD callbacks and converted banks.

`CV_VNZ_BANKS_PROBE=ON` is a separate, default-off original-bank game experiment.
It requires the reservation probe and excludes the fixture replay. Its wrappers
register independent bank readers before official FMOD initializes, redirect
only the seven known bank names into the private probe directory, and force
streaming in virtual music metadata. The original compressed files stay intact.
`venezia-probe/game-banks-enable.txt` explicitly selects converted control (0)
or original-bank candidate (1). The reservation must also be enabled for the
candidate. Shutdown releases FMOD before closing the decoder worker, including
early managed failures. Short hardware control `212817` and original-bank run
`213146` pass in copied Summit `g-01`, including nonzero stereo music meters,
frame capture, saving and normal exit. The original run completes 2,111 RPCs
without callback errors. Its C heap grows by about 5.5 MiB, with the same final
free system RAM as the control. This is not a continuous audio-quality or FPS
comparison; the production title still uses converted banks.

The probe's private `game-banks-stop.txt`, containing `exit` plus a newline,
requests normal SDL quit from the update thread for longer debug routes. That
poll also refreshes the display-idle power tick. Route validation is ongoing.
Normal shutdown stops game audio before closing
the worker. The probe's earlier atexit registration also leaves the launcher's
audio cleanup first on CRT exit. Forced closure uses kernel owner reclamation.
The setting defaults off and the production title remains `CELE00001`.

`CV_VNZ_REPLAY_PROBE=ON` additionally links an optional fixture thread. Its
private `game-replay-enable.txt` selects idle (0) or replay (1). In replay mode
the thread waits for `game-replay-start.txt`; the host supplies that only after
the copied debug level and framebuffer are confirmed. It decodes four copies
of a short fixture for eight passes, compares all copies, and records one full
PCM stream per pass. It then queues SDL_QUIT for the game thread's normal exit.
The worker is closed only after the replay thread joins.

Hardware run `194118` passes eight complete PCM streams (3,507,200 bytes),
928 jobs / 930 RPCs and all 216 window deadlines beside FNA. The game saves the
copied debug session and exits normally; reboot recovery verifies the seven
protected player files. The screenshot precedes decoding, so this does not
establish exact rendered pixels during the replay or gameplay FPS.
Host sanitizer checks cover exact full PCM, codec failure cleanup, cancellation
during replay, and cancellation before the trigger. Game audio still uses FMOD's
converted banks. Decode-window timings exclude PCM comparison and file writes,
although those diagnostics remain additional work beside the game.
