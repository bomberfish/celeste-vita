# Development history

This is the project README as it stood before the first public release: a running
log of measurements, hypotheses and fixes, kept verbatim for reference. Later
dated documents in this folder take precedence where they differ, and some
statements below were superseded by later work (for example, audio now uses
the native FMOD module rather than `src/fmodvita/`).



Celeste 1.4.0.0 on the PlayStation Vita, built entirely against the open
homebrew toolchain (vitasdk) — no leaked SDK, no proprietary libraries.

It runs the game's own managed assemblies on a Mono runtime ported to the
console, under a new FNA3D graphics driver written directly against sceGxm.

**This repository contains no game code and no game assets.** It ships a runtime.
You supply Celeste from your own copy. First-run setup converts the original
assets on the Vita; the original files are retained.

## State of the port

September 16–17 hardware comparisons reached **59.8–59.9 fps in stationary City
Crossing**, versus 47.8 fps for its control. A climbing/respawn soak measured
**57.7 fps**, and Temple Search improved from 33.0 to **36.7 fps**. These retain
Balanced effects, VSync and bloom/lighting at 50% render scale. The GXM fix
removes a redundant backbuffer pass caused by resolving the wrong target.
See the [City follow-up](perf-2026-09-16-city-60.md) for conditions and limits;
these results do not establish 60 fps throughout the game.

The [Huge Mess follow-up](perf-2026-09-17-resort.md) reaches **23.6 fps**
at the copied Celestial Resort `09-b` save position with Balanced effects;
the movement check recorded **21.5 fps**.
Offscreen clutter culling, cheaper component traversal and reduced repeated
FMOD logging improve the earlier 16–17 fps results; 30 fps is not yet sustained.

The [Old Site memory follow-up](oldsite-memory-2026-09-17.md) addresses an
out-of-memory exit while continuing a save. Directly aligned Mono allocations
and reusable tile-cache buffers raised minimum free RAM from 11 to 28 MiB in
the five-load chase test. The installed game already used `ATTRIBUTE2=12`.

Reflection's stationary boss scene previously improved from 12.8 to **22.6 fps**
with deferred tentacle geometry. The [Badeline fight follow-up](perf-reflection-boss-2026-09-24.md)
adds exact reuse of settled star headings: the late-room movement test improved
from **21.0 to 22.45 fps**, with bloom, lighting and every particle retained.
Dense fight rooms still fall short of 30 fps. Earlier
[checkpoint results](perf-2026-09-16-city.md) and
[renderer measurements](gxm-2026-09-16.md) document the prior comparisons.

The [large-room visibility follow-up](perf-room-scaling-2026-09-24.md)
improves the copied Summit `d-11` save from **14.7 to 24.2 fps** by simplifying
shared camera-edge calculations. Objects, physics, bloom and lighting remain
unchanged. Farewell's final room shows no meaningful gain from this change.

The [final-room follow-up](perf-2026-09-16-final-room.md) improved Farewell
`j-16` from 2.6 to **6.2 fps** at the entrance after skipping its dialogue.
Its movement/respawn test recorded 5.3 fps; these changes retain physics updates
and effects. **Farewell's final room remains unplayable.**

The file-by-file startup overlay is removed. City music playback was fixed by
reducing optional FMOD preloading, leaving room for its music streams.

The [September 23 Temple audio follow-up](audio-2026-09-23-temple.md) improves
the copied post-mirror `d-05` session from **44.35 to 51.4 fps** by converting
main music to FADPCM, retaining Balanced bloom/lighting. FMOD's streaming timing
falls about 87%; the heavier adjoining room still measures 35.6 fps in a longer
transition run. Large music waves stream to preserve audio-memory headroom.
The bank needs about 375 MiB more storage. DLC music remains MPEG.

The [September 23 performance and lifecycle pass](perf-and-lifecycle-2026-09-23.md)
removes recurring input/menu overhead and unused driver profiling work. Returning
from LiveArea now pauses gameplay, and cooperative game exits finish saving.
The stationary Temple native-build comparison moves from 47.4 to 48.35 fps with
profiling disabled; Seeker dash effects remain unchanged.
LiveArea force-close saving is not verified; use Save & Quit before closing it.

The [Seeker pathfinding follow-up](perf-seekers-2026-09-23.md) cuts mean
search time from 13.6 to 6.1 ms in matched on-device queries, with identical paths.
Bloom, lighting, attack timing and dash effects are retained. That search-time
reduction is not a whole-game FPS percentage; moving-room results are documented
separately in the report.

Audio still uses the owner's native FMOD 1.10.19. Skyfish's release module is
identical to the working release; its logging module has been extracted and used
to fix ATRAC9 FSB setup. ATRAC9 playback works in the native probe but did not
improve measured audio processing cost. See the earlier
[native FMOD findings](audio-2026-09-16.md).

The opt-in [Venezia audio runtime](venezia-integration.md) plays original
compressed banks through the media coprocessor. Setup validates and copies the
audio without transcoding, and the VPK packages the provider and client modules.
Integrated Temple and Reflection combat recordings pass complete thirty-second
digital-output checks; the playable build also passes saving and relaunch.
An isolated native setup fixture preserves original bank bytes and player-file
sentinels. Native and in-game full console sleep/wake also pass, including the
complete post-wake digital recording. This remains a beta pending broader
playthrough coverage; the default converted-bank build is retained.

The detailed development history below contains older measurements and hypotheses;
the dated documents above take precedence where they differ.

### On real hardware

Measured on a retail unit, from a build of this tree. This is the part that matters:
everything in the emulator section below was true there and repeatedly false on the
console (see `docs/emulator-vs-hardware.md`).

- **Boots to a rendered frame in 26 seconds**, plays the world-map ambience, and
  reaches all six of Celeste's load stages -- `GFX LOAD`, `MTN LOAD`, `AUDIO LOAD`,
  `GFX DATA`, `MTN DATA`, `DIA/FONT` -- on most runs (about **6 of 7** measured with
  `scripts/vita-loadtest.sh`), with no fatal error since the cooperative-suspend fix.
  An unexplained stall after two stages still accounts for the rest.
- Startup was 42 s before the container archive; texture loading turned out to be
  84% filesystem, and packing 1065 containers into one `Content/cvtx.pak` took
  `GFX LOAD` from 28.4 s to 15.4 s.
- **Finishes loading.** `DONE LOADING (in 55172ms)`, with every load stage complete,
  all of Celeste's maps decoded, and no allocation refusals. Getting there took six
  separate memory reductions, the largest being render targets moved to a 26 MiB
  physically-contiguous pool nothing had ever used; `docs/mono-port.md` lists them.
- **Reaches the title screen, and it renders correctly** -- verified by capturing the
  composed frame off the device: mountain, logo, stars, reflection, version string.
  What was blocking it was depth buffers. Celeste asks for depth on exactly two of its
  render targets, and the driver was fabricating a private depth/stencil plane for
  every *other* target -- about 50 MiB, 10.1 MiB apiece for the two 1922x1082 ones --
  purely because GXM will not accept a disabled depth surface. They now share one
  plane, sized to the largest, which is safe because nothing reads those planes and
  nothing writes them either (the driver suppresses depth writes and depth/stencil
  clears while the shared plane is bound, exactly as XNA does for a target with no
  depth buffer).
- **Frame rate roughly tripled where it was measured**: the title screen went from
  **4.2 fps to 15.2 fps**, and loading screens from ~10 fps to 30-50 fps. The reason was
  not what it looked like. The driver was blocking the CPU in `sceGxmFinish` five times a frame to
  order render-target writes, which cost 158 ms of a 238 ms frame at the title screen;
  removing those left the GPU as the limit, and the GPU turned out to be spending its
  time on roughly **40 MiB per frame of depth/stencil load and store traffic for depth
  values no pass reads**. Disabling load and store for the shared scratch plane collapsed
  it. `docs/mono-port.md` has the per-frame profile, the three failed attempts at using
  GXM's scene-dependency flags, and why the unexplained `0xAA` priming survives the
  change intact.
- **Load reliability measured, not guessed.** `scripts/vita-loadtest.sh` now reports
  **3 of 3 runs reaching all six load stages** (previously about 6 of 7). Two of those
  three then died on a *byte-identical* crash -- the same thread, state and message both
  times -- which turned out to be the already-known cooperative-suspend weakness at a
  call site that had never been patched: `mono_thread_info_get_suspend_state` aborts on
  `ASYNC_SUSPEND_REQUESTED`, a state its own comment calls "legitimate" and says the
  thread leaves at its next poll point. It now waits for that poll point, bounded, like
  the sibling fix in `suspend_sync_nolock`. The waits it logs are 1-25 ms, nowhere near
  the 2 s bound: the process was aborting rather than waiting a few milliseconds for a
  thread that was about to poll anyway. Repeating the harness afterwards gives **3 of 3
  runs completing loading**, against 1 of 3 before.
- **Explained the port's last unexplained failure: why a stalled run never recovered.**
  The code-write bracket can be leaked (Mono unwinds with `longjmp`, which skips the GCC
  cleanup handler that releases it), and there was a detector that declared it abandoned
  after five seconds and forced it open. Three stalled runs show the detector firing and
  the waiter *still waiting afterwards, forever*. The recovery could never have worked:
  **a Vita mutex can only be unlocked by its owner**, and the thread doing the forcing is
  by definition not the owner -- so `sceKernelUnlockMutex` was a no-op that reported
  success. Ownership is now an atomic word, so a takeover is a store any thread can do.
  The *leak* is fixed too, and at source rather than by timeout: `mono_restore_context` is
  the single funnel for Mono's jump to an exception handler (it never returns, hence the
  `g_assert_not_reached` after it), so that is exactly where the C frames and their cleanup
  handlers are discarded -- and where the bracket is now released. The five-second takeover
  stays as a backstop, and doubles as a signal: if it fires again, there is a leak path that
  does not go through that funnel.

  Before that fix, the takeover was the only thing standing between a leak and a hang -- and
  a harness run hit the leak and
  **recovered**: the takeover fired right after `MTN LOAD`, where such runs used to wedge
  forever, and the run went on through all six stages to `DONE LOADING (in 94394ms)`
  against a usual 73 s. A permanent hang became a 21 second delay and a log line naming
  the thread responsible.
- **A LEVEL RENDERS AND IS PLAYABLE, and gameplay now reaches the 30 fps step.** Reached
  unattended with the port's scripted-input harness, confirmed by the gameplay buffer chain
  appearing in the trace (`tex=320x180 (rt)` composited, 5 scenes, ~24 draws).
- **A crash during a save can zero the live save file; the backup survives.** Celeste writes
  `Backups/<name>.celeste`, verifies it parses, then `File.Copy`s it over the live file -- and
  that copy truncates the destination first and is not atomic. A crash caught mid-copy left
  both `Saves/settings.celeste` and `Saves/0.celeste` at 0 bytes while the verified backups
  were intact (4866 and 14718 bytes) and restorable. **If a save looks lost, check
  `ux0:data/Celeste/Backups/` before anything else.** Closing the window properly means making
  Mono's `CopyFile` replace atomically (temp name + rename); not yet done.
- **A log line costs 18-45 ms on this hardware, which was 24% of the load and all of the
  stutter.** Every line was an `sceIoOpen` + write + `sceIoClose` on the memory card, and the
  port was written as though logging were free. The GXM frame trace described every scene and
  draw of one frame (~40 lines) on a `frameIndex % 120` schedule -- every 2 s at 60 fps, with
  no gate -- so a traced frame stalled about a second. Gating it, buffering output, and
  aggregating the per-4KiB-block `vita_munmap` line took loading from **72.5 s to 55.2 s**.
  Buffering is bounded to 500 ms and flushed before any deliberate fault, because a crash
  otherwise eats the part of the log that says what happened -- which it did once. Switches:
  `gxm-trace.txt`, `log-threads.txt`, `fv-log-audio.txt`, `prof-symbols.txt`.
- **Audio skipped because the audio thread was writing to the log.** The mixer's grain is
  1024 frames at 48 kHz (21.3 ms) and a log line costs 18-45 ms, so a single `FV_LOG` from
  `mix_thread` missed the output deadline and the hardware ran dry. Because the mixer logs
  when the mix is *loud*, the skipping tracked scene activity -- fine standing still, worst
  on a busy screen. A realtime-priority caller may now append to the log buffer but never
  flush, and a line that does not fit is dropped and counted. The mixer's own
  `g_underruns` had reported **zero** throughout, because it counts a voice running out of
  source data, not the output missing its deadline; there is now a real late-block counter.
- **Frame rate here is a staircase, not a curve.** Presentation waits for vblank, so only
  60/N is achievable: 60, 30, 20, 15, 12 fps. Milliseconds therefore only matter when they
  cross a 16.67 ms boundary -- shaving 5 ms off a 48 ms frame changes nothing, shaving
  1 ms off a 34 ms frame is a 50% gain. The driver reports the deciding number directly:
  `work 33758us/frame -> 60/3 = 20fps step (cut 424us for 60/2 = 30fps)`.
- **The median gameplay frame moved from the 20 fps step to the 30 fps step**, 46.9 ms to
  32.4 ms of work, and windows on the 30 fps step went from 1 of 11 to 7 of 10. That came
  entirely from stopping the profile report costing 5-26 ms of the frame it was measuring
  -- not from any change to rendering or to the game. The remaining spread is real: the
  worst gameplay windows are still 36-58 ms (20 and 15 fps steps).
- **The remaining frame-time spread is texture allocation under memory exhaustion.** Best
  gameplay windows are 25 ms of work, worst 62 ms, with occasional 200-260 ms frames. Those
  frames are `create 109ms (3 textures)`, and the cost is the kernel allocation -- not the
  copy, swizzle or zero-fill, all separately instrumented and ruled out. The same successful
  `sceKernelAllocMemBlock` costs 4-8 ms during loading and **36-76 ms during gameplay**,
  because by then `free USER_RW 7168K CDRAM 0K` -- both pools are nearly full. Failing
  allocations are *not* involved (`FAILED attempts 0us x0` in every hitch window), which
  killed the obvious fix before it was written. The fix the data supports is pre-warming the
  slab pool during loading; it is not implemented, because allocation-layout changes on this
  port have a history of causing OOM deaths and wants a session with a memory trace either
  side.
- **Cutting render passes is possible, and bought nothing measurable.** `cut-effects.txt`
  turns a chosen `void` effect method into an immediate return (`bx lr` in its prologue),
  which is the answer to "can game code be patched for performance": yes, and a *no-op*
  needs no reference to any game type, so it is legal under the port's no-reference rule.
  No-oping `BloomRenderer.Apply` and `DisplacementRenderer.BeforeRender` moved the median
  gameplay frame from 32.4 ms to 31.7 ms and then 33.1 ms -- flat, within run-to-run
  noise, with 7/10, 7/10 and 6/11 windows on the 30 fps step. The mechanism works and is
  kept; these particular passes are simply not the bottleneck.
- **An earlier decomposition here was wrong and is worth flagging.** This README used to
  read "27-30 ms of Celeste and Mono against 14-18 ms of GPU and 5-8 ms of driver". The
  driver's share was mostly the *profile report's own log writes* -- `sceIoOpen`/write/
  `sceIoClose` per line, inside `SwapBuffers`, costing 5-26 ms per frame with no gate at
  all. Gating and folding the report cut that bucket to ~900 us and took loading from
  ~72.5 s to **64.0 s**. See `docs/mono-port.md`; the rule earned is that an instrument
  running inside the region it measures must measure itself.
- **Level entry needed two fixes to get there.** It was dying with `out of memory
  allocating a stencil buffer`: the two targets that ask for *real* depth (`mountain-a`,
  `WaveDash-Buffer`) still get private planes, 10.6 MiB apiece at 1922x1082 -- and
  `GenDepthStencilRenderbuffer` was the one allocator in the driver with **no pool
  fallback**, giving up on main RAM while phycont's separate 26 MiB went unconsulted. It
  now tries main RAM, phycont, then CDRAM -- necessary but **not sufficient**. A clean A/B
  (same build, one marker) settles it: with `hires-half.txt` a level renders; without it the
  same run dies with zero level frames. **That switch is currently load-bearing, not
  cosmetic.**
- **The driver now holds ONE depth/stencil plane for the whole game**, not two. The two
  targets that ask for real depth borrow the same plane the depth-less ones use, which is
  only safe because those bind it with force-load *and* force-store disabled -- so the GPU
  never touches that memory and its contents are irrelevant to them. The earlier
  optimisation and this memory fix turned out to be one idea applied twice.
- **`hires-half` is the correct configuration, not a workaround.** Two 1922x1082 interface
  surfaces are **16.2 MiB of the 26 MiB pool** render targets come from, before the gameplay
  buffers, mirrors or light buffer ask for anything; at panel size they are 4.0 MiB. The
  device cannot afford to render a 1080p interface it then scales onto a 544p panel, and no
  allocator change fixes that.
- **It took three attributions to get there, and the first two were wrong.** With the plane
  shared away, full-resolution level entry still failed -- on `GXM: could not create a
  384x244 render target`, i.e. GXM's own per-target internal memory, which every target
  reserves for `scenesPerFrame = 8` while the big ones actually use 1-2. A size-dependent
  value **has now been done, with the user present**: large targets get 3 scenes instead of 8
  (the traces show them using 1-2), and -- first -- the overrun check was made *preventive*,
  refusing the scene rather than warning and opening it anyway, so a wrong estimate costs a
  dropped pass instead of a console that needs a physical power cycle. It removed the
  render-target creation failures and the guard never fired, but it did **not** unlock full
  resolution: the wall is raw colour-surface memory (16.2 MiB of a 26 MiB pool for two
  surfaces the panel cannot display), which no scene-count change can affect.
- **Menus run at 51-58 fps with the GPU idle**, so the port is not uniformly slow -- the
  title screen's 15.7 fps is specifically its 77,650-triangle mountain. Measured with the
  port's own scripted-input harness (`scripts/autoinput/hw-prologue.txt`), which also
  corrects a claim these notes made more than once: gameplay does **not** need a person
  present. The pre-existing scripts were emulator-timed and could never work on hardware
  (their taps land 20 s before the title screen exists). Reaching actual play still needs
  the title-to-level menu sequence pinned down against the state probe.
- **Texture upload was calling a function per block: `GFX LOAD` 12.7 s -> 11.4 s**, total
  load ~73 s -> 71.1 s, swizzle CPU 2.5 s -> 0.72 s with the generic path eliminated
  entirely. Took four wrong guesses to find, all plausible, and what settled it
  was adding four counters rather than a fifth guess -- including that the obvious suspect,
  zeroing 95 MB of texture memory into CDRAM, is 172 ms. Verified by placement checks against
  `GXM_SwizzleOffset`, which stays the definition of the layout.
- **The driver is no longer where the time goes.** Timing every entry point separately
  puts this driver's own CPU cost at **4-8 ms of a 65 ms frame (~9%)**, against ~34 ms of
  GPU and ~25 ms of Celeste-and-Mono. Further driver optimisation has almost no headroom;
  the remaining levers are the game's CPU work and the 77,650-triangle mountain.
- **Fixed the "stuck on one frame" freeze.** Celeste starts its asset loader at
  `ThreadPriority.Highest`, and the Vita's scheduler is strict-priority, so a CPU-bound
  loader starved the render thread completely: the I/O-bound load stages ran at 28-50 fps
  while `LEVELS LOAD`, which is pure CPU, presented **zero** frames for 28 seconds. Mono
  now declines managed `Thread.Priority` changes on this platform. Frames run at ~30 fps
  through that phase and loading is no slower (27992 ms against 27692 ms). Stop-the-world
  collection was the other suspect and was ruled out by measurement, not argument --
  `ux0:data/Celeste/gc-log.txt` showed two major collections totalling 450 ms in a whole
  run, and no minor ones.
- Superseded note, kept because the reasoning was published: **loading used to fail on
  memory rather than speed.** A
  25-minute run showed `AreaData.Load` exhausting all three pools -- main RAM
  over-subscribed, CDRAM empty, phycont down to 8 of 26 MiB -- and exiting. Celeste
  holds a `MapData` for every area and mode, up to 27 maps, and the sum of the C
  heap, the graphics driver and a managed heap large enough for that exceeds the
  241 MiB partition. `docs/mono-port.md` sets out the arithmetic and the three ways
  out, one of which is a decision about scope rather than a fix. This is the current
  blocker and the reason there is nothing here yet about gameplay or frame rate.
- Known-weak by measurement, all documented in `docs/mono-port.md`: the JIT's VM
  domain has a single owner thread; CDRAM allocations round to 256 KiB; the port's
  own state probe destabilises the runs it observes and is off by default.

### Under the Vita3K emulator

Useful for functional work only. The emulator is systematically more permissive than
the console -- it granted allocations the kernel refuses, permitted JIT writes the
MMU faults, and scheduled threads more forgivingly -- so treat every timing and
memory figure here as fiction and read `docs/emulator-vs-hardware.md` before
concluding anything from it:

- Boots and puts a frame on screen in about two seconds (`GAME DISPLAYED (in
  1907ms)`), reaching the title screen shortly after. An earlier version of this
  file claimed eleven seconds; that was a stale figure from before the content
  hook, and nothing measured since supports it.
- Title screen, menus and file select render correctly, with the DualShock button
  legend (✕/○/□/△).
- Saves and reloads: progress is written to `ux0:data/Celeste/Saves` as valid
  XML, and the file-select slot reads it back — name, chapter, death count and
  play time all matching the file.
- Survives real deaths and respawns. A scripted run walks and climbs out of the
  Prologue's first room, changes room, and dies twelve times on actual hazards:
  no driver error, no managed exception, audio playing throughout, and the GPU
  pools showing the same two readings they show at rest — so twelve respawns cause
  no render-target churn. The death counter accumulates there and resets in the
  first room, which is Celeste's own rule rather than an inconsistency (`Level.Reload`
  clears the timer and count only on the first level with no checkpoint reached).
- Survives death and respawn by the deterministic route too. Three deaths triggered through
  Celeste's own `Player.Die` (`src/contenthook/DeathTest.cs`): the level kept
  running at 60 FPS, no driver error and no managed exception, the character
  respawned at the spawn point and stayed controllable, and the death registered
  in the game's own counter. The level's timer and death count then reset to
  zero, which looked wrong and is not: Celeste's `Level.Reload` deliberately
  clears both when the player dies on the first level of a run with no
  checkpoint reached and nothing collected, so the attempt restarts clean. The
  Prologue's opening room is exactly that case, and the session object itself is
  reused rather than replaced. Note what this does *not* cover: `Die` is the
  entry point a real death goes through, so everything downstream of it is
  exercised, but no hazard collision or fall detection is. And the call is made
  from a background thread, which Celeste's entity code does not expect, so a
  failure seen during that test wants confirming by another route before it is
  blamed on the port.
- Reaches and plays a level — Prologue, at 60 FPS: tilesets, parallax, lighting
  and the gameplay composite all correct, the camera following the character under
  scripted input, and Celeste's spotlight wipe rendering cleanly through the second
  hires target.
- Holds up over a five-minute session. A full run of
  `scripts/autoinput/prologue-soak.txt` — 145 scripted presses, the last at
  t=303s, so the character is moving throughout — finished at 61 FPS with no
  driver error, no managed exception and no guest memory fault. Both memory traces
  are flat: the GPU pools show two distinct readings across 36 samples spanning
  frames 600 to 21600 (before and after the level's render targets exist), and the
  managed heap is byte-identical across its last five once-a-minute samples. This
  took two attempts — the first was killed at ~165s by the suspend race below,
  which is also how that race was finally attributed.

One known instability, on the emulator as well as anywhere else: occasionally a
run dies during loading with

```
FATAL Cannot read suspend state when target 0x… is in the ASYNC_SUSPEND_REQUESTED state
```

a race in the port's cooperative-suspend machinery. Three occurrences in about
twenty-eight runs — two short, one long, with three of four five-minute runs
clean. No dependence on run length or workload has been established; earlier
versions of this file claimed one and each was overturned by the next batch, so
the honest summary is the totals. It is
the first entry in `docs/mono-port.md`'s known weaknesses, it has resisted a
deliberate hunt, and it is the reason none of the above should be read as "this
runs reliably" — a run that reaches gameplay reaches it properly, but not every
run gets there.

It is attributed to Celeste's `FILE_LOADING` thread, which is running managed code
rather than blocked in a syscall when it fails to suspend, and instrumentation has
since established that the thread is *not* inside the port's own texture decoding
at the time. So the fix cannot be in the content hook and has to be in the
runtime — the useful half of that answer being that it closes off a set of changes
that would otherwise have looked worth trying.

Not yet verified **on hardware**. Several of the fixes that got this far are
about GPU memory footprints and thread timing, which is exactly where an emulator
and a console differ, so treat the above as "the port is correct enough that the
emulator is happy" and see `docs/graphics-gxm.md` for what specifically wants
re-testing on a device.

Audio plays. There is no FMOD build for this toolchain, so `src/fmodvita/` is a
reimplementation of the parts of FMOD Core and Studio that Celeste calls, on a
sceAudioOut mixer: all seven banks parse (4,969 samples, 1,134 events), and a
Prologue run mixed up to seven concurrent voices. What it is not is FMOD — there
is no DSP graph, no distance attenuation and no virtual-voice system; the audit
in `src/fmodvita/test/audit-disclosure.py` lists every no-op and every degraded
behaviour, and `docs/fmod-abi.md` explains the costs.

The volume sliders work: with music set to 3 of 10, music events are mixed at
0.300 while UI and ambience events stay at 1.000, so the VCA routing is selective
and not merely present. That needed checking deliberately — at the default 10 of
10 a working chain and a silently broken one produce the same number.

One rough edge, and not a port defect: the mix clips. A 55-second run clipped in 48 of its 81 active
seconds, at up to 258 samples per second out of 96,000 — audible on transients
rather than constant. Calling it a defect goes further than the evidence: a music
stem on its own decodes to a peak above full scale (1.0080), so any player that
clamps at unity will clip this material, and desktop Celeste has never been
measured for comparison. The narrower question is whether the *amount* exceeds
what the game normally produces. Measured: the mix runs 1% to 50% over full scale
(up to ~3.5 dB) on under a quarter of one percent of samples — too much for a
couple of percent of headroom to absorb, nowhere near a gross gain error. Surveying 3,614 samples settles why: 20% of them
already peak at or above full scale on their own, clustered just over unity — the
signature of audio mastered to 0 dBFS and decoded through a lossy codec. So a
player clamping at unity clips before any summing, and three near-unity sounds
reach 1.5 by addition. Nothing in the port is losing an authored level. What is
missing is headroom before the master clamp, which is a trade rather than a bug: a
0.67 master gain removes the clipping and costs 3.5 dB of loudness everywhere, a
limiter costs less loudness and more code. Left undecided rather than papered
over. Every voice starts at exactly unity gain — a music bed and a
menu click alike — but measuring the banks shows that is what was authored: the
one dB-shaped field in `INST` is 0 for 10201 of 10232 instruments, and bus
properties turn out to be references to automation objects rather than inline
faders. So the cause is not per-voice gain and is still open; `docs/fmod-abi.md`
records what has been ruled out. No master gain has been applied — it would lower
everything equally, leave the balance untouched, and hide the evidence.

One known visual cost: a render target whose width is not a multiple of the GPU's
32-pixel tile has to be sampled as a linear *strided* texture, which GXM will not
filter, so Celeste's 1922x1082 hires layer — menus, HUD text, wipes — is
point-sampled when scaled down to 960x540. Aliasing, not absence; see
`docs/graphics-gxm.md` for why the padding it comes from is not optional.

## Where this stands, and what to do next

Written at the end of a long hardware session so the next one starts from evidence rather
than from re-deriving it. `docs/mono-port.md` has the full account including every wrong turn.

**Working:** loads in **55.2 s** (from 72.5 s), reaches the title screen, menus and the
mountain, enters a level, and is playable. Save data survives a crash if you know to look in
`Backups/`.

**Fixed this session, confirmed on hardware by a player:** audio skipping (three causes; the
decisive one was decoupling decode from output), saving (`fchmod` on a filesystem with no
permission bits aborted `File.Copy` *before* writing, so every save left 0 bytes), the major
stutters (the port's own logging at 18-45 ms per line), the code-write deadlock (a thread
blocked in `sceKernelLockMutex` while holding the JIT write bracket made stop-the-world
undeadlockable; the 5-second takeover then corrupted the code being emitted), and load time
**72.5 s -> 55 s**.

**Frame rate is mapped and the driver is exonerated:** GXM driver CPU is **270 us** per frame;
`SwapBuffers` looks like 9.4 ms but 9.15 ms of that is the legitimate vsync wait. Typical work
is 28-35 ms against the 33.3 ms boundary (so mostly the 30 fps step), and the tail is a single
~72 ms slab creation. Six attempts at that tail are measured and rejected -- see the table in
`docs/mono-port.md`; both shapes of "allocate it earlier" fail because the allocation is slow
*only when the partition is nearly full* (0.48 ms during loading, 72 ms in a level). The lever
is residency: 15 textures hold 63 MB of the 93 MB, and two 4096x4096 atlases are 32 MB of it.
Halving them frees 24 MB but visibly halves sprite resolution, because Celeste draws 1:1 into
its 320x180 buffer -- a quality trade for the port's owner to decide.

**Top open items, in the order they deserve attention:**

1. **Heap corruption.** Three hardware failures in one session, all consistent with it: a
   fault in a kernel call on a bad handle after `LEVELS LOAD`, a garbage TLS key
   (`r4 = 0x8ccd89a5`) inside a TLS chain walk reached from `mono_class_setup_vtable`, and a
   freeze in `mono_arch_build_imt_trampoline` waiting on the code-write lock. A crash outranks
   a frame rate. The page-rounding use-after-free theory was tested and is **dead** (0 hits
   with a corrected check); `gc-verify.txt` found nothing in a partial run and is worth a
   complete one.
2. **Audio skipping.** Cause measured: the output thread runs at 57-80% of its 21.3 ms
   deadline *and* loses ~20 ms to preemption. Two fixes landed (no log I/O on the audio
   thread; card reads 88-96/s down to 3-6/s) and neither was the main cause. A decode/output
   split with a 6-slot ring is deployed but **unverified** -- the metric that would judge it
   (`ring empty N, min fill N/6`) is built and waiting for the device.
3. **Frame-time tail.** Median gameplay work is 32.4 ms against a 33.3 ms vsync boundary, but
   the worst windows are 62 ms. Needs lower texture residency (905 live textures, 93 MB of
   pixels, `free USER_RW 4096K` in a level), not smarter allocation -- pre-warming slabs was
   measured and did nothing.
4. **Save-write atomicity.** Celeste verifies its backup then `File.Copy`s it over the live
   file; that copy is not atomic, so a crash mid-copy zeroes the save. Making Mono's
   `CopyFile` do temp-name-then-rename would close it.
5. **The 1.6 mix sum.** Undiagnosed. Two explanations were guessed and both disproven (buses
   and VCAs *are* implemented; the pan law deliberately never boosts; Celeste's defaults are
   volume 1.0). Needs a per-voice peak reading, which is built and waiting.

**Do not re-try these -- measured and rejected:** read-ahead under `mono_w32file_read` (three
attempts, nothing); cutting bloom and displacement passes; JIT `abcrem`; pre-warming texture
slabs; doubling the audio grain (actively worse on every axis). The noise floor for a
single-run frame-cost comparison is **~1.4 ms of median work** -- differences smaller than
that are not results.

**The recurring failure mode worth internalising:** four instruments in this port reported
zero or wrong, each for a different reason -- a counter nothing incremented, a profiler billed
to the region it measured, a non-atomic shared counter that drifted negative, and an underrun
counter watching voice starvation instead of output starvation. A fifth was created during the
session by moving code out from under a counter that was still watching the old thread. Every
one produced a confident wrong answer before it was caught.

## Runtime switches

The in-game **VITA GRAPHICS → Detail** toggle currently controls water distortion.
It applies immediately, stays editable under every quality preset, and is saved
as `detail=1` or `detail=0` in `graphics.cfg`. It defaults to On, including when an
older config has no `detail` entry. Turning it off keeps water surfaces, rays,
swimming, bloom and lighting intact. Its visible, editable state under Balanced
was checked on the Vita; see the [Reflection follow-up](perf-reflection-boss-2026-09-24.md).

The console has no shell, so optional behaviour is gated on files in
`ux0:data/Celeste/`. First-run setup and the `ship` configuration create the selected
play defaults. Most switches use an empty file; value-based switches are described
below. Delete a file to disable its override. No rebuild is needed.

These are the ones worth knowing about as a player. There are further debugging switches
(deliberate faults, input replay, SGen self-verification); `docs/mono-port.md` lists them.

| File | Effect |
|---|---|
| `flag-fast.txt` | Shares wind calculations across each decorative flag's segments, preserving their animation. Selected by setup and the play configuration; Ridge Cliff Face measured 34.3 → 37.6 fps on Balanced with bloom and lighting enabled |
| `shader-opt.txt` | `precision` selects optimized fragment precision with a separate shader cache. City Crossing measured 39.1 → 48.0 fps; Temple did not improve. Vertex precision stays unchanged |
| `resolve-order.txt` | Resolves the outgoing render target without flushing the newly bound surface. Selected by setup and the play configuration; City Crossing measured 47.8 → 59.8 fps, with a 59.9 fps repeat |
| `mmap-aligned-off.txt` | Diagnostic control for the old padded Mono heap allocations. Direct kernel alignment is enabled by default; changing this marker requires a restart |
| `rt-names.txt` | Classifies render targets by name so light/bloom scaling survives chapter reloads |
| `camera-edges.txt` | Evaluate camera edges without copying matrices, preserving rotation, zoom and visibility results. Selected by setup and the play configuration; Summit `d-11` measured 14.7 → 24.2 fps |
| `dialogue-voice.txt` | Wait asynchronously for cold voice samples before revealing the first words. Warm voices proceed immediately; enabled by setup and the play configuration. [Hardware notes](audio-dialogue-2026-09-25.md) |
| `tentacle-math.txt`, `tentacle-mesh.txt` | Cache exact segment powers and build tentacle geometry once when rendered, preserving simulation updates. Reflection boss idle measured 10.4 → 12.8 fps for the math change, then 12.8 → 22.6 fps for mesh deferral in separate controlled comparisons |
| `boss-starfield-math.txt` | Reuse exact settled boss-starfield headings while preserving all particles, position updates and turns; selected by setup and the play configuration. Late Reflection fight movement measured 21.0 → 22.45 fps |
| `water-mesh.txt` | Build the water mesh when drawn and reuse exact calculations; ordered ripple lookup preserves the full mesh. The copied Reflection lake measured 1.1 → 28.9 fps; see [water measurements](perf-water-2026-09-23.md) |
| `crystal-debris-budget.txt` | Use six fragments instead of eight during Reflection’s falling cutscene; ordinary and boss bursts, smash timing and sound remain intact |
| `barrier-cull.txt` | Pauses decorative barrier particles when the entire barrier is outside the camera plus a margin. Collision, flashing and solidification updates remain active |
| `starfield-pause.txt` | Pauses invisible star animation while retaining room/flag visibility updates. Animation resumes when the backdrop becomes visible |
| `rider-list.txt`, `update-lists.txt` | Use indexed actor/entity/component loops while retaining virtual callbacks, update order, membership changes and mutation failures. Selected play defaults |
| `blackhole-mesh.txt` | Generate black-hole stream/spiral geometry before drawing from the latest update's snapshot. Particle simulation and random-number consumption remain active. Selected play default |
| `clutter-cull.txt`, `clutter-contact.txt` | Cull offscreen clutter decoration and skip contact searches on enclosed pieces. Collision solids and recursive weight response remain active. Selected play defaults |
| `component-idle.txt`, `render-lists.txt` | Skip empty/inactive component updates and use indexed rendering loops, preserving callbacks, ordering and lock behavior. Selected play defaults |
| `crystal-fillers.txt` | Cull offscreen crystal connector artwork. Content `idle` also omits the render-only children's empty updates; hazards keep their original simulation and collision |
| `static-clouds.txt` | Omit empty updates on verified static Summit and Farewell cloud decals; original parallax rendering remains active |
| `crystal-neighbors.txt` | With crystal filler idle mode, skip square roots for distant connector pairs when creating artwork; nearby decisions retain the exact calculation |
| `crystal-geometry.txt` | With crystal fillers enabled, capture their fixed local shape after construction. Movement and camera changes remain live; Core replacements capture new shapes |
| `sprite-angles.txt` | With `sprite-fast.txt`, reuse the runtime's exact quarter-turn trigonometry in vector-scale draws used by crystal images; scalar draws keep their original rotation path |
| `pathfinder-grid.txt` | `native` enables the verified native Seeker search and managed grid improvements; empty uses managed improvements only. Remove to restore original searches on the next launch |
| `fmod-log-limit.txt` | Throttle repeated missing layer-parameter diagnostics while still issuing every audio command. Selected play default |
| `component-locks.txt`, `clutter-math.txt`, `clutter-wave.txt`, `tile-empty.txt` | Optional experiments; disabled in the play configuration. See the Huge Mess report for measurements and pending hardware checks |
| `fast-rle.txt` | Replace Celeste's `RunLengthEncoding.Decode` with the port's two-pass decoder (verified against the game's own implementation by 4010 cases). Measured at about **1 second of 73** -- map loading turns out not to be dominated by RLE decoding, so this is opt-in on its merits rather than out of caution |
| `defer-ending-art.txt` | **Effectively required, despite its own source calling it a measurement.** Stubs the ending vignettes and credits art, worth about 24 MiB of texture residency. Removing it takes `free USER_RW` **negative** and the game exits during loading with repeated `sceKernelAllocMemBlock FAILED 0x80024302`. The stubbed scenes render wrong (there is no reload path), so this is a known-bad trade the port currently depends on -- the honest fix is lower residency, not deleting the marker |
| `state-probe.txt` | Managed scene/progress probe. Off by default because it measurably destabilises the runs it observes |
| `gc-log.txt` | Have SGen report every collection and its pause time -- for testing whether stop-the-world is what freezes the main thread during `LEVELS LOAD` |
| `safe-composite.txt` | Restore a CPU wait before the frame's composite pass. Costs roughly 80 ms a frame; only needed if render-target artefacts ever appear |
| `hires-half.txt` | **Currently required to enter a level.** Renders targets larger than the panel (the 1922x1082 HUD, the 1610x1000 journal pages, the mountain) at 960x544. Without it, building a level runs out of memory on a 10.6 MiB depth+stencil plane. It also buys +36% at the title screen and gets the HUD *filtered* on composite rather than point-sampled, since 960x544 is tile-aligned and 1922x1082 is not; the cost is interface render resolution |
| `jit-opt.txt` | Add Mono JIT optimisations to the default set: a comma-separated list, e.g. `abcrem,sched`. `abcrem` (array bound checks removal), `sched` (instruction scheduling) and `leaf` are safe; `unsafe` removes bounds *and* null checks, which turns an out-of-range index into memory corruption instead of an exception. Names are validated against Mono's own list first, because an unrecognised one makes Mono call `exit(1)` -- a silent clean exit with no fault and no message. Prefix a name with `-` to remove it. Mono's embedding default already includes `inline`, `loop`, `intrins`, `float32`, `simd` and `alias-analysis`, so those are not worth adding |
| `prof-symbols.txt` | Let the safepoint sampler resolve IPs to managed method names. **Off by default for a reason**: it calls `mono_jit_info_table_find`, which takes Mono's locks, from the watchdog thread -- the thread meant to notice that Mono has deadlocked. A coredump showed both freezes going undetected this way. Without it the sampler prints raw IPs, which cannot block |
| `prewarm-slabs.txt` | Contains a count (e.g. `2`). Reserves that many 4 MiB texture slabs during graphics-device creation, before content loading. A successful slab allocation costs ~4 ms during loading and **72-76 ms during gameplay**, because by then `free USER_RW 7168K CDRAM 0K` -- and that 72 ms lands inside a frame as a 200-260 ms hitch. The point is not that reserving is cheaper but *when* it is paid: a stall on the loading screen is invisible. Opt-in and deliberately small, because a reserved slab that never gets used wastes 4 MiB and runs have ended with 7 MiB free |
| `atomic-copy.txt` | Make `File.Copy` with overwrite replace atomically (write a sibling temp file, then rename) instead of truncating the destination first. Closes a real data-loss window: Celeste's `UserIO.Save` ends in that call, and a crash during it left a player's `Saves/settings.celeste` and `Saves/0.celeste` at **0 bytes** (recovered from `Backups/`). **Off by default because it is untested on hardware** -- written while the console was unreachable, and `rename` over an existing name is not guaranteed here. Any failure falls back to the original truncating path, so enabling it cannot be worse than not enabling it, but a save path is the wrong place to trust untested code |
| `gxm-trace.txt` | Per-scene and per-draw tracing of one frame every 600. **Costs about a second of stall on each traced frame** -- ~40 log lines at 18-45 ms each -- so it is off by default. This fired every 120 frames with no gate at all until a player reported the resulting stutter |
| `log-threads.txt` | Watchdog thread-state snapshot every 2 s. One memory-card write per tick; useful when hunting a freeze, a periodic stutter otherwise |
| `fv-log-audio.txt` | The mixer's healthy "N voice(s), peak" line once a second. Clipping and underruns always log regardless -- those are real events; this one reports that nothing happened |
| (sampler note) | The safepoint sampler's `prof: last 10s -- N samples` line is not a useful profiler on this port -- it reports `no samples` for every healthy run, because safepoint polls only happen when a suspend is pending. It is however a good freeze alarm: every sample ever collected here came from a run that was wedging |
| `cut-effects.txt` | Cut render passes by turning the game's own effect methods into immediate returns. Contents are a comma-separated list of `bloom`, `displacement`, `lighting`. `bloom` removes a two-pass 9-tap gaussian blur plus an additive redraw at 320x180; `displacement` removes the heat-wave pass. **`lighting` is visible** -- Celeste uses that pass for the darkness around the player, so levels built around darkness will look wrong. Works because these are `void` methods: a no-op never touches its arguments, so the patch needs no reference to any game type |
| `capture.txt` | Contains a frame number; that frame is written to `frame.bmp` as a 960x544 BMP for inspection off-device |

## What is here

| Path | What it is |
| --- | --- |
| `src/fna3d_gxm/` | FNA3D's 72-entry device vtable implemented on sceGxm. A real driver, not a shim over vitaGL: it owns the GXM context, the display queue and the shader patcher. See `docs/graphics-gxm.md`. |
| `src/monovita/` | Mono 6.12 brought up on the Vita — mmap, code manager, threads, the static P/Invoke table, and the platform pieces newlib does not have. See `docs/mono-port.md`. |
| `src/launcher/` | The app: sets up logging, starts the runtime, holds the console awake. |
| `src/contenthook/` | Managed code loaded into the game to replace `Monocle.VirtualTexture::Reload`, so atlases can be block-compressed rather than expanded to RGBA (1010 MiB against an app partition measured at ~241 MiB on hardware — see `docs/mono-port.md`). |
| `src/assetprep/` | On-device first-run setup: texture and audio conversion, verification, and resumable checkpoints. |
| `src/smoketest/` | A standalone graphics test with numbered modes, for isolating one GPU behaviour at a time without the game. |
| `tools/atlasconv/` | Desktop texture converter and reference checks for the on-device CVTX compressor. |
| `src/fmodvita/` | FMOD Core and Studio reimplemented on sceAudioOut, because no FMOD build exists for this toolchain. Bank and FSB5 parsing, Vorbis, and a 24-voice mixer. See `docs/fmod-abi.md`. |
| `tools/package.py` | Optional desktop asset preparation, reading the original installation without modifying it. |
| `patches/mono/` | Every change to Mono, as numbered patches with the reasoning in each header. |

## Building

Needs [vitasdk](https://vitasdk.org) with `VITASDK` set, CMake, Ninja, Python 3,
and a C# compiler (`mcs` or `csc`) for the port's own managed stubs.

```sh
./scripts/build.sh
```

That fetches the pinned dependencies (FNA3D `dba98a7`, MojoShader `c9037d9`, Mono
6.12.0.199 — the exact versions Celeste 1.4.0.0's FNA build expects), runs the
host-side tests — the shader translation, and the runtime's memory-interval
algebra, which is the one part of the mmap layer whose mistakes would be silent —
then builds the Vita targets. The result is
`build/src/launcher/celeste-vita.vpk`.

## Setting up your copy of the game

Install the VPK, place your supported release Vita FMOD module at
`ux0:data/Celeste/fmod/libfmodstudio.suprx`, and copy the original `Celeste.exe`,
`FNA.dll`, `gamecontrollerdb.txt`, and complete `Content/` folder into
**`ux0:data/Celeste/source/`**. Launch Celeste to prepare the assets on the Vita.

The default setup application converts textures and audio, checks its output, and resumes
completed work after interruption. It preserves saves and existing settings.
Press Triangle to pause; hold R at launch to recheck prepared files. No computer
conversion tools are needed. See [on-device setup](on-device-setup.md) for
the exact layout, FMOD prerequisite, storage requirements and recovery steps.

The opt-in [original-bank build](venezia-integration.md) keeps texture
preparation but copies audio unchanged, removing the audio conversion step.

The older desktop preparation route remains available for development:

```sh
tools/package.py --celeste-dir /path/to/Celeste --out dist/
```

The packager identifies the install (it refuses, with instructions, on an Everest
install whose assembly has been rewritten in a way the port cannot run), checks
the versions the port was built against, stages `Celeste.exe`, `FNA.dll`,
`gamecontrollerdb.txt` and `Content/`, and transcodes the 1065 atlases to CVTX
across all cores. Nothing is written back into the install.

That script also extracts a Vorbis setup sidecar for the earlier software audio
backend. The current native FMOD setup path does not need that sidecar and also
performs the FADPCM/MPEG audio conversion itself.

Then, on the device:

- Install `celeste-vita.vpk` (title `CELE00001`).
- Copy the packager's `Celeste/` directory to `ux0:data/`, so the game's files end
  up at `ux0:data/Celeste/`.

`docs/packaging.md` has the full on-device layout and the CVTX container spec.

## Testing without a console

Everything here was developed against Vita3K, because a fault on the device leaves
nothing behind but a power cycle.

```sh
scripts/vita3k-test.sh [seconds] [screenshot interval] [extra Vita3K args…]
```

Deploys the current build into Vita3K's install, launches it, photographs the
emulator's window at intervals, and prints a summary of each shot (with the
emulator's own FPS, read out of the window title) plus the startup, game-state,
runtime and error lines from the run's log.

The window it photographs is chosen by owner pid *and* title, and both halves
matter. Vita3K owns two windows — its library and the game's — and the library is
the larger of the two, so choosing by size picks the wrong one; the game's title
carries the title id, and only once a game is running, so matching it is also how
the harness waits for the run to start. The pid comes from the runner's pidfile
and keeps the harness off any other Vita3K on the machine. Get this wrong and
nothing errors: you get a screenshot of something else and conclusions drawn from
it. Anything after the interval goes to the
emulator, so `scripts/vita3k-test.sh 60 10 -B OpenGL` compares the two renderer
backends — note that Vita3K writes such flags back into its own config, so put it
back afterwards. `scripts/vita3k-shots.py` is the screenshot half on its own;
`scripts/vita3k-run.sh` only ever kills instances it started itself, so it is safe
to use while you have your own Vita3K running.

Two things make a headless run legible:

- **Scripted input** — `ux0:data/Celeste/autoinput.txt`, replayed by the port
  through the managed side's controller polling. Nothing past the title screen is
  reachable without a button press, and synthetic key events do not reach the
  emulated pad, so this is how the gameplay path gets exercised at all:

  ```
  # <at seconds, from the game's first input poll> <button> <hold seconds>
  18  a  0.15      # confirm; "a" is the position, drawn as cross
  21  dpdown 0.15
  ```

  Delete the file and the port behaves as if the feature were not there. The
  scripts themselves are in `scripts/autoinput/` — they are the gameplay tests,
  so every result here that involved a level being played came from one of them,
  and keeping them only in the emulator's data directory meant a reinstall lost
  the ability to reproduce any of it. The port logs how many presses it loaded
  and warns when a script is longer than it can hold; a truncated run is an idle
  game after the last held press, which is worth knowing before drawing a
  conclusion from one.

- **A state probe** — the content hook runs a thread that prints what Monocle
  thinks is on screen (scene, current menu, screen matrix, pad state) into
  `ux0:data/Celeste/launcher.log`. "The title screen draws nothing" and "the
  driver loses the title screen's draws" look identical from outside, and this
  separates them. It also reports, once, the two things that have each cost a
  device run: which base path the game resolved its content from and whether an
  asset actually opens there, and whether `Process.Start` survives — the call
  Celeste makes to show you its own crash report, which used to take the runtime
  down with it.

On hardware, `scripts/devloop.sh --ip <addr>` does the same loop over Wi-Fi
(needs vitacompanion), and `scripts/vita-crash.py` symbolises a coredump.

## Licensing and scope

The port's own code is in this repository. Celeste, FNA and FMOD are not: no game
binary, asset, or third-party runtime is redistributed here, and the packaging
step is deliberately the only code with a path to your install — read-only.
