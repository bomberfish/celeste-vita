# Where a gameplay frame goes, and what actually moves it

## 2026-09-15 audit: read raw logs before using the historical conclusions

The latest handoff and the final section below say that all earlier gameplay
measurements used the full-sized HUD. The archived logs contradict that claim:
`work/autoperf-defertex.log` explicitly enables `hires-half.txt` and allocates both
1922x1082 targets at 960x544. Its 22 gameplay windows have a 32.2 fps median.
`work/autoperf-defertex_light50_bloom50.log` also enables it; its 10 windows have a
36.4 fps median. The 25.5 fps `autoperf-none.log` likewise has the marker enabled.
Those are historical observations, not new benchmarks or an isolated measurement
of the HUD change. The old harness did not clear or validate this marker.

Also, CPU work exceeding the *present wait* does not establish a CPU bottleneck.
The wait is backpressure from the queued GPU/display pipeline, not total GPU
execution time. Work plus wait partitions the main thread's elapsed time; it does
not prove that CPU and GPU execution cannot overlap. The measured absence of a
60/N vsync staircase described below still applies. The later title-screen claim
that saving 2.4 ms guarantees a locked 30 fps should not be used.

The harness now explicitly sets, reads back and restores its configuration,
including `graphics.cfg`, profiling, input replay and HUD resolution. Use
`defertex` versus `defertex,hireshalf` for an isolated HUD comparison. Set
`AUTOPERF_SCENE=menu` for idle title-screen windows after `DONE LOADING`; otherwise
it measures tagged gameplay windows. Hardware results from new changes must be
recorded separately from the historical data below.

## READ THIS FIRST: the port was running at half GPU clock

Found at the very end of the work below, and it invalidates the absolute figures
in every section that precedes it.

**The port never set a clock frequency.** The Vita boots its cores below maximum
and raises them only when an application asks; retail games ask in their startup
path. This one never did, so it ran at whatever the governor happened to be
doing. Measured on the first run that asks:

```
clocks: arm 333->444 MHz, bus 222->222, gpu 111->222 (rc arm=0 bus=0 gpu=0 xbar=0)
```

**The GPU was at 111 MHz against a 222 MHz maximum -- half speed** -- and the CPU
at 333 of 444. All four calls returned success.

And it is not a fixed offset. The next launch reported:

```
clocks: arm 333->444 MHz, bus 222->222, gpu 41->222
```

**41 MHz.** So across runs the governor placed the GPU anywhere from 41 to 111 MHz
against a 222 MHz maximum -- a 5x spread on the one frequency that dominates a
GPU-bound frame. That is the real indictment: not that the port was slow, but that
nothing about its frame rate was reproducible, and the noise was being attributed
to level position and measurement error.

What it is worth, measured with the same harness and the same cut specs:

| configuration | before pinning | after pinning |
|---|---|---|
| stock | 18.8 fps, 32466 us work | **25.5 fps, 24411 us** |
| four cuts | 20.0 fps, 24696 us work | **39.2 fps, 17833 us** |

CPU work fell to 0.72-0.75x in both, matching the 333->444 MHz ratio, which is a
useful independent check that the pin took effect rather than something else
changing. GPU wait fell from 26158 us to 7300-7900 us. **The clock pin is worth
more than every effect cut in this document combined.**

### How this was found, and the lesson

Not by looking for it. The same four-cut configuration measured 29.0 fps across
three separate phases, then measured 20.0 fps -- identical draws, passes,
Mpix/frame and driver call counts, with the entire 14.5 ms difference sitting in
the wait for the GPU. The only event in between was a console reboot, which reset
the governor. Chasing that discrepancy instead of averaging it away is what
surfaced the clock.

**A drifting clock also makes A/B testing unsound**: two arms measured minutes
apart can differ by 45% for reasons unrelated to the arm. Every relative
comparison below was taken within a single phase, so the rankings stand -- but the
absolute numbers, including the 29.9 fps vsync figure, were taken at an unknown
frequency and are being re-measured.

### What this does to the 60 fps target

It moves it much closer, and it changes which half is the problem:

| | pinned, four cuts | needed for a displayed 60 fps |
|---|---|---|
| CPU work | 17.8 ms | <=16.67 ms -- 1.2 ms short |
| GPU wait on top | 7.7 ms | — |
| **total frame** | **25.5 ms** | **<=16.67 ms -- 8.8 ms short** |

**Be careful with the 1.2 ms figure: it is necessary, not sufficient.** A displayed
60 fps needs the *whole* frame inside 16.67 ms, and the frame is 25.5 ms because
CPU work and GPU wait add rather than overlap. So the honest gap is **8.8 ms**, of
which 1.2 ms has to come from CPU work regardless.

The driver's own `work -> 60/N step` line only considers CPU work, so it will claim
a 60 fps step as soon as work drops under 16.67 ms. That claim is about the
staircase the CPU alone would land on, not about what the display shows, and it
should not be quoted as a frame rate.

What has genuinely changed is which half binds and by how much: an hour ago the
estimate was a 2x fragment reduction plus 4 ms of CPU, and a good part of that "2x"
turns out to have been this clock. The earlier fragment-bound finding still holds
structurally -- the probe result was real and was taken at 111 MHz.

---

## Short version

**A gameplay frame runs at ~43 fps, measured with vsync on, against 18.8 stock.**
Apply it:

```
scripts/vita-perf-config.sh <ip> ship
```

```
in-level windows, vsync on:  n=23  median=42.9  min=29.7  max=43.4
22 of 23 windows fall BETWEEN the 30 and 60 steps -- not quantised
```

That is with three changes, in order of value:

1. **Pinning the clocks** (now unconditional, no marker). The port never asked for
   a clock frequency, so it ran wherever the governor left it -- the GPU was
   observed at 41 MHz and at 111 MHz against a 222 MHz maximum. Worth more than
   every effect cut combined.
2. **Cutting four effects** -- bloom, lighting, displacement, backdrops -- which
   removes render passes, the frame's dominant GPU cost.
3. **Deferring texture bindings** (`defer-texbind.txt`), so a render pass that draws
   nothing no longer opens a GPU scene and stores its whole surface. Worth +13% on
   its own, costs no fidelity, and the captured frame was checked to render
   correctly.

| configuration | fps |
|---|---|
| stock, governor clocks | 18.8 |
| four cuts, governor clocks | 20.0-29.0 (unrepeatable; see the clock section) |
| stock, clocks pinned | 25.5 |
| four cuts, clocks pinned | 39.2-39.4 |
| **four cuts + defertex, clocks pinned** | **44.5 unvsynced / 42.9 with vsync** |

That is **2.3x** the frame rate this session started at, and every step is
reproducible: the four-cut control was re-measured at 39.2, 39.3 and 39.4 fps in
three separate phases once the clocks were pinned.

**There is no vsync staircase in this build, and an earlier version of this
document said there was.** The claim that a stock frame sat "63 microseconds the
wrong side of the 33.33 ms step" and therefore played at 20 instead of 30 was
wrong. Measured refutation: 19 of 21 in-level windows report 39.4-40.4 fps with
vsync on, and those are not 60/N values. `sceDisplayWaitVblankStart` runs on the
display-queue callback, not the main thread, and the queue is three buffers deep,
so the app runs ahead and vsync acts as a 60 fps ceiling rather than a quantiser.
The driver line that asserted the step has been removed.

**What 60 fps still needs**: one specific fix, identified -- `VerifySampler` opens a
GPU scene merely to bind a texture, so two of the frame's five passes draw nothing
yet still store their whole surface (1.02 of 1.68 Mpix, 61% of the fill). See "The
concrete fix" at the end. **The GPU is the binding constraint, not the CPU** -- see "The CPU is not the limiter"
below, which corrects an earlier claim in this document. Freeing 10.3 ms of CPU
work moved the frame by 1.1 ms, because the GPU takes ~24 ms regardless.

**What was tried and rejected**, so it is not retried: CDRAM for render targets (no
room -- 0K free), merging same-target passes (there are none), routing the HUD past
its buffer (`hudbuffer`, -5 fps), and tiled colour surfaces (+0.5 fps, noise,
tested twice). The clear quads are already minimal.

**How to measure anything here**: `scripts/vita-autoperf.sh <ip> <arm> ...` runs
arms unattended, drives itself into a level, retries the code-write-lock stall, and
reboots a wedged device remotely. Read `work/autoperf.tsv`. A row marked `MISMATCH`
ran a different configuration than its label and must not be compared.

---

Measured on retail hardware with `no-vsync.txt` (so the 60/N staircase is out of
the way and the true work rate is visible), in the prologue, reached by
`scripts/autoinput/hw-gameplay.txt`. Numbers are medians over 15+ windows from
`scripts/vita-autoperf.sh`.

## The frame

```
GXM: profile 39 frames in 2046ms (19.0 fps) -- per frame:
     52469us total, finish 0us x0, swap 20003us, driver 4682us, other 27784us;
     34 draws, 14 scenes, 0 rejected
```

| part | per frame |
|---|---|
| total | 52.5 ms (19 fps) |
| CPU work (total − swap) | 33.4 ms |
| — of which Update | 12.4 ms |
| — of which Draw (CPU) | ~20 ms |
| — of which this driver | 0.27 ms |
| blocked in `sceGxmDisplayQueueAddEntry` | 20.0 ms |
| explicit `sceGxmFinish` | **0 ms, 0 calls** |

## The GPU is the limiter, not the CPU

`sceGxmDisplayQueueAddEntry` blocks until at most `GXM_DISPLAY_MAX_PENDING`
frames are outstanding. In steady state the frame period equals the *slower*
stage, so a 52.5 ms period with the CPU busy only 33.4 ms of it puts GPU time at
~52 ms per frame. The CPU's work fits inside that and is not what anyone is
waiting for.

Two independent results confirm it, and they are the useful part because they
point in opposite directions:

| arm | fps | CPU work | draws | scenes |
|---|---|---|---|---|
| control | 18.8 | 32.6 ms | 34 | 14 |
| `backdrops` (BackdropRenderer.Render → no-op) | 18.8 | 29.9 ms | 31 | **14** |
| `bloom` (BloomRenderer → no-op) | **23.1** | 29.4 ms | 24 | **10** |

* Cutting **backdrops** removed 3 ms of CPU and 3 draws *within existing passes*
  and moved the frame rate by **nothing**.
* Cutting **bloom** removed **4 render passes** and gained **+4.3 fps (+23%)**.

So the cost is **per render pass**, at roughly 2.3 ms each, and CPU savings are
currently worthless. Any optimisation that does not remove a pass or reduce what
a pass covers should be expected to do nothing, and measured before it is
believed.

## What is not the cause

Ruled out by reading the code rather than guessing:

* **MSAA** — `SCE_GXM_MULTISAMPLE_NONE` at every site; not enabled.
* **Explicit GPU flushes** — `finish 0us x0`. `sceGxmFinish` is not called in a
  steady-state frame.
* **Pass serialisation via sync objects** — offscreen scenes pass
  `fragmentSync = NULL` deliberately, so passes are not ordered against each
  other by GXM.
* **Depth load/store bandwidth** — the shared scratch plane already runs with
  `FORCE_LOAD_DISABLED` and `FORCE_STORE_DISABLED`.

## Why there are fourteen passes

`GameplayBuffers.Create` (ref-celeste-wasm/GameplayBuffers.cs) allocates twelve
targets, and `Celeste.cs` adds two more at 1922x1082:

| target | size | pixels |
|---|---|---|
| **LightBuffer** | 1024x1024 | **1.05 M** — twice the whole screen |
| SpeedRings | 512x512 | 262 K |
| HudTarget, WipeTarget | 1922x1082 (halved by `hires-half.txt`) | 520 K each |
| MirrorSources, MirrorMasks | 384x244 | 94 K each |
| Gameplay, Level, ResortDust, Light, Displacement, TempA, TempB | 320x180 | 58 K each |
| Lightning | 160x160 | 26 K |

The display itself is 0.52 M pixels, so the frame paints several screens' worth
of off-screen buffers. `profScenePixels` in the driver now reports the per-frame
total as `N.NN Mpix/frame (Nx screen)`, which is what separates per-pass fixed
cost from bandwidth cost — the two call for opposite fixes.

## A candidate that costs nothing in fidelity

`GXM_SetRenderTargets` calls `GXM_INTERNAL_EndScene` **unconditionally**, so two
consecutive binds of the same surface cost two GPU passes where one would do. At
~2.3 ms per pass that is worth checking before cutting any more effects. The
frame trace now prints each bind's dimensions (`trace fN bind target 320x180`)
specifically so redundant rebinds can be counted; "target" alone could not show
it.

## Reaching 60 fps

60 fps needs 16.67 ms. The frame is 52.5 ms and GPU-bound, so it needs to come
down by 3.1x. Cutting bloom alone buys 43 ms (23 fps). With vsync on — the way
the game actually runs — the staircase means what matters is crossing a
boundary, and the control sits at **33.4 ms of work against the 33.33 ms line**:

```
GXM: work 33397us/frame -> 60/3 = 20fps step (16604us spare; cut 63us for 60/2 = 30fps)
```

**63 microseconds** above the 30 fps threshold. That is why the game plays at 20
and why it looks like "20-30": it is flickering across a boundary, and the
measured noise floor is ~1.4 ms of median work. Any of the pass-removing cuts
clears it with room to spare, which makes a *stable 30* cheap and immediate.

60 requires removing roughly two thirds of the frame's GPU work, which on this
evidence means removing passes, not draws.

## The cost is per pass, and it is not pixels

`profScenePixels` settled the question that scene count alone could not. In a
gameplay frame with fourteen passes:

```
GXM: work 31457us/frame -> 60/2 = 30fps step | update(+wait) 11405us draw 41490us
     | 2.66 Mpix/frame (5x screen), biggest pass 510Kpix on the target | LEVEL
```

**2.66 Mpix per frame.** At 19 fps that is 50 Mpix/s, which is a small fraction
of what this GPU can fill, and the biggest single pass is 510 Kpix -- one screen.
So the frame is not fill-rate bound and not bandwidth bound. Fourteen passes
moving 2.66 Mpix take 52 ms, which makes the cost overwhelmingly **fixed
per-pass overhead**.

Two arms measured at different pass counts give the slope directly:

| passes | frame | source |
|---|---|---|
| 14 | 52.5 ms (19.0 fps) | control |
| 5 | 34.2 ms (29.2 fps) | `bloom+lighting+displacement+backdrops`, 161 windows |

```
frame ≈ 24 ms + 2.0 ms per pass
```

**~2.0 ms per render pass, on top of a ~24 ms floor.** The floor is the CPU: the
same arm reports 22.6 ms of CPU work (update 8.7 ms + draw 13.9 ms). So the two
limiters swap over as passes come down — remove enough passes and the CPU becomes
the constraint again.

## Same-target rebinds: zero

`GXM_SetRenderTargets` ends the open pass unconditionally, so a rebind of the
already-bound surface would waste a whole ~2 ms pass. Instrumenting it found
**none** — the counter never printed. The game does not redundantly rebind, so
`merge-passes.txt` cannot help and the idea is closed. It stays in the tree only
as a counter, because "zero" is worth keeping measured rather than re-derived.

## What 60 fps actually requires

16.67 ms per frame, against `frame ≈ 24 ms + 2.0 ms x passes`. Both terms have to
come down, and they are independent problems:

* **Passes.** 14 → 5 is already demonstrated (cutting bloom, lighting,
  displacement and backdrops) and buys 18 ms.
* **CPU.** 22.6 ms in that configuration, needing ≤16.67 ms — about 6 ms to find.
  `update` is 8.7 ms of it and managed draw submission is 13.9 ms; this driver is
  0.3-4.7 ms, so the target is Celeste's own managed code, which the port can
  already detour (`cut-effects` no-ops `BackdropRenderer.Render` this way, and
  `FastRle` replaces a hot method outright).

A **solid 30 fps is available now, and this is measured rather than inferred.**
With vsync on (`no-vsync.txt` verified absent) and the four cuts applied:

```
in-level windows, vsync on:
  n=19  median=29.9  min=6.9  max=29.9
  landed on step: 30fps x17, 20fps x1, 12fps x1
```

Seventeen of nineteen in-level windows land on the 30 fps step; the two outliers
are the transition into the level. Against a stock control that sits 63
microseconds the wrong side of the same step and therefore plays at 20, that is
the port's frame rate roughly halved in cost for four effects.

Run it with `scripts/vita-vsync-check.sh <ip>`; apply the configuration with
`scripts/vita-perf-config.sh <ip> ship`.

60 fps needs the pass count down *and* ~6 ms of managed CPU, and is not reachable
by cutting effects alone.

## The CPU half is constrained by the no-reference policy

The port may not reference `Celeste.exe` or `FNA.dll`, so a *replacement* method
cannot name a game type in its signature. That is why `FastRle.Decode`
(`byte[] -> string`, BCL types only) was possible and why replacing, say,
`BloomRenderer.Apply(VirtualRenderTarget, Scene)` is not. Patching is therefore
limited to shapes that never touch their arguments:

* `mv_noop_void_method` — `bx lr`, deletes the work.
* `mv_return_false_method` — `movs r0,#0; bx lr`, takes a cheaper route the game
  already implements.

Managed draw submission is 13.9 ms of the 22.6 ms CPU budget in the four-cut
configuration, and the likely bulk of it is per-sprite `SpriteBatch.Draw` calls
for tiles — a 320x180 view at 8-pixel tiles is on the order of 900 sprites, and
Celeste has no batching below that. Making *that* faster would mean
reimplementing a method whose signature names Celeste's own types, which the
policy forbids.

So the realistic CPU levers are: delete more work (costs fidelity), or find a
hotspot in BCL-typed code that a policy-clean replacement can take over — which
is exactly what `FastRle` was. That is the question the managed sampler
(`profile.txt` plus `prof-symbols.txt`) exists to answer, and it is the next
measurement rather than a guess.

## CDRAM for render targets: rejected, because CDRAM is already full

`rt-cdram.txt` moves render-target surfaces from phycont into the Vita's
dedicated video memory. It looked like the obvious free win for a GPU-bound
frame, and it does not work: three consecutive runs reached the title screen and
never entered a level. The marker was confirmed active each time, so this is a
result and not a harness failure.

```
mem: ... driver LPDDR 24608K unc 7168K CDRAM 98304K
     | tex-slabs CDRAM 19312K/22528K(7) RAM 10872K/16384K(4)
     | free USER_RW 13312K CDRAM 0K
```

CDRAM is **0K free** before the render targets are even asked for: the driver
already holds 98 MB there and the texture slabs another 19 MB, which is the whole
128 MB. `USER_RW` also fell to 13 MB (against 79 MB in the passing control), so
the run died of memory rather than of anything to do with bandwidth.

The honest conclusion is narrow: **this question cannot be answered while the
texture set occupies CDRAM.** It says nothing about whether CDRAM would be
faster, only that there is no room to find out. Reducing texture residency --
already on the list, since 15 textures hold 63 of 93 MB -- would be a
prerequisite, not a consequence.

## Passes cost on the CPU side too

`GXM: driver by entry` in a fourteen-pass frame, with `SwapBuffers` excluded
because it is ~95% present wait rather than work:

| entry point | per frame | calls | per call |
|---|---|---|---|
| SetRenderTargets | 1706 us | 14 | **122 us** |
| VerifySampler | 748 us | 22 | 34 us |
| DrawIndexedPrimitives | 485 us | 22 | 22 us |
| SetVertexBufferData | 357 us | 22 | 16 us |
| ApplyEffect | 240 us | 30 | 8 us |

`SetRenderTargets` is the most expensive entry point in the driver, at 122 us a
call and once per pass, because it ends the open scene -- and `sceGxmEndScene`
kicks the GPU and can block behind it. So removing a pass is worth ~2 ms of GPU
*and* ~122 us of CPU, which is the same conclusion from a second direction.

Two other things this table settles:

* **The driver is not the CPU problem.** Non-swap driver time totals ~3.5 ms
  against a 22.6-33 ms CPU budget. The rest is Celeste's managed code, which is
  where the no-reference policy bites.
* **A third of the "draws" are clears.** 34 reported draws against 22
  `DrawIndexedPrimitives` calls: the balance is one full-target clear quad per
  pass. GXM has no colour background value the way it has for depth, so a colour
  clear is a real fill, and it is part of the 2.66 Mpix.

## hudbuffer: not adopted, and the evidence is messier than one arm suggested

Routing the HUD past `Celeste.HudTarget` was expected to be free: it takes a route
the game already implements, and in the four-cut configuration it removes the
frame's largest pass. Three arms:

| arm | fps | work | draws | scenes |
|---|---|---|---|---|
| bloom+lighting+displacement+backdrops | **29.1** | 22650 us | 10 | 5 |
| ...plus hudbuffer | **24.0** | 23883 us | 8 | 4 |
| hudbuffer alone (build D) | 20.4 | 31687 us | 32 | **14** |
| control (build C) | 18.8 | 32466 us | 34 | 14 |

The patch works and is **not** defeated by JIT inlining -- the log says
`get_DrawToBuffer now returns false`, and in the four-cut arm the frame really did
lose a pass and two draws.

**The only clean comparison says it hurts.** The first two rows are the same
build, the same phase, three minutes apart, 19 in-level windows each: 34.4 ms
becomes 41.7 ms. Removing a pass made the frame slower, so `frame ~= 24ms +
2.0ms/pass` is a rule of thumb and not a law -- it was fitted from arms that
removed *effects*, where the pass's contents went away with it. Here the contents
moved into the backbuffer pass instead.

**The standalone arm is not evidence either way**, and it is worth being explicit
about why rather than quoting the +1.6 fps: its control was measured on a
different build. A control arm must differ in exactly one thing, and a different
binary is a second thing. It also removed *no* pass (14 scenes, like the control),
which contradicts the premise that it removes the HUD pass at all -- so whatever
the HUD pass costs, something else is binding that target when the other effects
are present.

An unverified hypothesis for the 6 ms the four-cut arm lost:
`HiresRenderer.BeginRender` passes `DepthStencilState.Default`, so drawing HUD
content inline turns depth on for the backbuffer pass, and this driver's shared
scratch depth plane is sized to the largest target it has seen -- a depth round
trip the composite-a-quad path never paid. Consistent with the magnitude; not a
finding.

The cut stays in the tree, off by default, because a reproducible negative is
worth keeping.

## Scene count is not perfectly stable run to run

The control reported 14 scenes in every run and the four-cut arm 5 in every run,
but `hudbuffer` reported 14 alone and 4 in combination. Scene count depends on
what is actually on screen -- an active wipe or vignette binds targets a quiet
frame does not -- and the autoinput script taps jump continuously, so the level
state at sampling time is not identical between runs. Treat a one-pass difference
between arms as noise unless it repeats.


## A tiled memory layout for render targets: no measurable gain

The frame pushes 1.68-2.66 Mpix and the GPU takes 34-52 ms over it -- about 49
Mpix/s, a few percent of what this GPU should fill. The best structural
explanation available was memory layout: the GPU stores whole 32x32 tiles, and
into a `SCE_GXM_COLOR_SURFACE_LINEAR` surface each tile becomes 32 row writes a
stride apart instead of one contiguous burst, with the same surface then sampled
by the composite passes. Every pass pays it, which is the right shape for an
across-the-board factor.

`rt-tiled.txt` switches render-target colour surfaces to
`SCE_GXM_COLOR_SURFACE_TILED` and their sampling textures to
`sceGxmTextureInitTiled` to match. The backbuffer is deliberately excluded --
`sceDisplaySetFrameBuf` requires a linear framebuffer. The allocation already
suited it: render-target memory is sized from `tiledWidth x tiledHeight`.

| arm | fps | work | draws | scenes |
|---|---|---|---|---|
| bloom+lighting+displacement+backdrops | 29.2 | 22806 us | 10 | 5 |
| ...plus tiled | 29.7 | 22621 us | 10 | 5 |

A third arm ran it on the uncut game: **19.2 fps / 32926 us**, against a control
of 18.8 fps / 32466 us. Flat there too.

**+0.5 fps and 185 us of work, against a measured noise floor of ~1.4 ms, and flat
again on the uncut game.** The marker was confirmed active and no surface or
texture init failed. This is not a win, and the honest reading is that **layout is
not what the fill-rate gap is made of**. Kept in the tree, off by default, because it is a cheap arm to re-run
if the gap is ever explained by something that interacts with it.

So the ~49 Mpix/s remains **unexplained**. Ruled out so far: MSAA (never
enabled), explicit GPU flushes (`finish 0us x0`), pass serialisation via sync
objects (offscreen passes pass `fragmentSync = NULL`), depth load/store (scratch
plane already runs with both forced off), pixel count itself (2.66 Mpix is small),
and now colour-surface layout. What remains unexamined: the translated fragment
shaders themselves, the per-pass clear quads (14 of them, one per pass, since GXM
has no colour background value), and whether `sceGxmEndScene` is stalling on
something other than raw GPU work.

## The leading hypothesis for the gap: fragment shader cost per pixel

Worth writing down because the arithmetic lands in the right place, unlike every
other candidate ruled out above.

The frame issues roughly 22 `DrawIndexedPrimitives` plus 14 clear quads over 2.66
Mpix. Suppose the translated fragment shaders cost on the order of 50 cycles per
pixel rather than the two or three a simple textured blit needs. On four pipes at
444 MHz:

```
2.66 Mpix x 50 cycles / 4 pipes / 444 MHz ~= 75 ms
```

That is the magnitude actually being observed (34-52 ms), which no other
surviving candidate produces. Pixel *count* is small, so if the GPU is slow it
almost has to be slow **per pixel** -- and the per-pixel cost is the shader.

This also fits the one thing that has consistently predicted the frame rate:
removing a pass removes both its geometry and its fragments, while removing draws
inside a pass (backdrops) removed geometry only and changed nothing.

How to test it without guessing:

1. Force a trivial constant-colour fragment program for one frame and see whether
   the frame time collapses. If it does, the shaders are the budget; if it does
   not, they are not, and the search moves to `sceGxmEndScene`.
2. Inspect what MojoShader emits for Celeste's common sprite shader -- dependent
   texture reads, unnecessary precision, or a discard would each explain it.

Until one of those is done, "the GPU is slow per pixel and we do not know why" is
the honest state, and it is the whole remaining budget for 60 fps.


## CONFIRMED: the GPU is fragment bound

`probe-viewport.txt = 2` scales every viewport by 1/2 in each axis, so the same
geometry rasterises into a quarter of the area. Pass count, draw count, state
changes and the tile stores are all untouched -- only fragment work drops, by
about 4x. The image is deliberately wrong; this is a measurement.

| arm | fps | frame | CPU work | swap wait |
|---|---|---|---|---|
| bloom+lighting+displacement+backdrops | 29.0 | 34.5 ms | 22.81 ms | **11663 us** |
| ...plus probe2 | **48.1** | **20.8 ms** | 20.71 ms | **46 us** |

**13.7 ms of frame time disappeared and the GPU wait collapsed to nothing.** The
CPU is now the limiter, at 20.7 ms against a 20.8 ms frame.

Three internal checks say the probe measured what it claims:

* `Mpix/frame` stayed at **1.68** in both arms. That is the right answer, and it is
  the check that matters: Mpix counts *surface area*, which the probe does not
  change, so an unchanged figure proves the probe altered fragments rather than
  surfaces or pass structure.
* `swap` -- time blocked in `sceGxmDisplayQueueAddEntry` -- went from 11663 us to
  46 us. The GPU went from 11.7 ms behind the CPU to fully hidden behind it.
* CPU work barely moved (22.81 -> 20.71 ms), as it should when only rasterisation
  changes.

So the ~49 Mpix/s is genuine per-fragment cost, and it is the entire remaining GPU
budget. The earlier arithmetic -- 2.66 Mpix at ~50 cycles per pixel on four pipes
at 444 MHz landing near 75 ms -- is the right order of magnitude, and the shaders
are where to look: what MojoShader emits for Celeste's common sprite path,
dependent texture reads, precision, and whether the per-pass clear quads run a
full textured shader when a constant-colour one would do.

### What 60 fps now requires, quantified

Both halves are now measured rather than estimated:

| | now | needed for 60 fps | gap |
|---|---|---|---|
| GPU (fragment) | ~34 ms | <=16.67 ms | ~2x |
| CPU | 20.7 ms | <=16.67 ms | ~4 ms |

The probe shows that fixing fragment cost alone would deliver **48 fps
immediately**, at which point the CPU's 20.7 ms is the wall. Neither half gets
there on its own, and the CPU half is constrained by the no-reference policy
described above.


### The clear quads are already minimal, so it is the sprite shader

Checked before assuming: the clear program is created with `blendInfo = NULL` (no
blending at all), `SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4`,
`SCE_GXM_MULTISAMPLE_NONE`, and a position-only vertex attribute of two floats.
That is about as cheap as a full-target fill can be on this hardware, so the 5-14
clears per frame are not where the fragment budget is going.

That leaves **Celeste's own sprite fragment shader**, as translated by MojoShader,
as the thing to look at -- which is the narrowest the search has been all night.


### The falsification test passed: probe4 buys nothing

If the CPU floor really is the limiter once fragment work is cut, then cutting
fragment work *further* must buy nothing. That is a prediction that could have
failed, so it was run:

| arm | fps | CPU work |
|---|---|---|
| ...plus probe2 (1/4 fragments) | 48.1 | 20712 us |
| ...plus probe4 (1/16 fragments) | **48.2** | **20671 us** |

Identical. A further 4x reduction in fragments changed nothing, and the arithmetic
is exact: 20.7 ms of CPU work is 48.3 fps, which is what both probes measure. So
the frame is now `max(CPU, GPU_fragment)` with both terms pinned:

```
CPU            20.7 ms   (with the four cuts)
GPU fragment  ~34.5 ms   at full resolution
              ~8.6 ms    at 1/4
```

### A caveat that matters for the 60 fps goal

These probe numbers are unvsynced. With vsync on, 20.7 ms of work still sits above
16.67 ms, so it lands on the **30 fps step, not 60** -- the staircase does not care
that the unvsynced rate would be 48. Reaching a *displayed* 60 requires total work
under 16.67 ms, which means both halves, not either one:

| | now | needed | gap |
|---|---|---|---|
| GPU fragment | ~34.5 ms | <=16.67 ms | ~2x |
| CPU | 20.7 ms | <=16.67 ms | ~4 ms |

That is the complete answer to "is 60 reachable": yes in principle, and the two
things standing in the way are now measured rather than guessed -- a ~2x reduction
in sprite fragment cost, and ~4 ms of managed CPU that the no-reference policy
makes hard.

## The managed sampler cannot profile healthy code

The plan for the CPU half was `profile.txt` plus `prof-symbols.txt`, to name the
methods owning the 20.7 ms floor. It does not work, and the reason is worth
recording so it is not attempted again:

```
runtime: prof: last 10s -- no samples      (15 of 16 reports)
```

`vita_prof_tick` is called from `mono_threads_state_poll` -- Mono's cooperative
safepoint. In healthy gameplay managed code passes through safepoints rarely
enough to yield essentially nothing, so the sampler is silent. The 370-sample
reports seen earlier all came from *stalled* runs, where a thread was spinning in
the code-write lock's polling retry loop and hitting the safepoint constantly.

So it is a stall diagnostic that happens to be shaped like a profiler.
`prof-symbols.txt` never even printed its banner, because that banner is emitted
from the report path and the report had nothing to report.

### What to do instead: bisect with the harness

The CPU half can still be attributed, without a sampler and without violating the
no-reference policy, because the harness already A/Bs no-op patches unattended.
`update` and `draw` are reported separately, so:

1. Add a `cut-effects` token per candidate renderer (the existing four cover
   bloom, lighting, displacement and backdrops; `GameplayRenderer.Render`,
   `LightningRenderer`, `DustEdges`, `MirrorSurfaces`, `SpeedRings` and
   `TileGrid`-adjacent work are unclaimed).
2. Run them as arms and read the `update_us` / `draw_us` columns.

Whatever moves `draw_us` owns the managed draw budget. This is slower than a
profiler but it measures the thing that matters and cannot mislead about it --
and each arm is also, already, a candidate fix.

### A note on this run's frame rate

This profiling run reported 20.3-20.4 fps with the same four cuts that measure
29.0 fps under the harness. It is **not** a comparable number and should not be
read as a regression: the report itself costs about 1 ms a frame (`~profreport
950-1008us/f`), the run was not harness-validated, and its driver breakdown shows
`ResolveTarget 187us/f x3` which the control does not do at all -- so it was
sampling a different part of the level. Left here only to explain why the figure
appears in the logs.


## The CPU is not the limiter, and GameplayRenderer.Render is nearly all of it

Two results from one arm, with clocks pinned so the numbers are repeatable (the
control reproduced at 39.3 fps / 17946 us against phase 7's 39.2 / 17833).

`gameplay` no-ops `Celeste.GameplayRenderer.Render`, which submits the level's
entities and tiles. It blanks the level image, so it is a measurement, not a
configuration.

| arm | fps | CPU work | update | draws |
|---|---|---|---|---|
| bloom+lighting+displacement+backdrops | 39.3 | 17946 us | 6143 us | 10 |
| ...plus gameplay | **41.2** | **7610 us** | 5787 us | 9 |

**1. Managed draw is almost entirely one method.** CPU work fell by 10.3 ms, and
`update` did not move (6143 -> 5787 us), which is the right signature for a
draw-side change. Managed draw submission was ~11.4 ms, so
`GameplayRenderer.Render` is essentially all of it -- consistent with per-sprite
`SpriteBatch.Draw` calls for hundreds of tiles and entities.

**2. That does not help, because the GPU is the limiter.** Removing 10.3 ms of CPU
gained 1.9 fps: the frame went 25.4 ms to 24.3 ms while the swap wait grew from
7.5 ms to ~16.7 ms to absorb the slack. The GPU takes ~24 ms either way.

**This corrects an earlier claim in this document** that "the CPU is now the
binding constraint and is within about a millisecond". It is not. CPU work of 17.9
ms fits inside the GPU's ~24 ms, and the 1.2 ms it needs to shed only starts
mattering once the GPU is under 16.67 ms.

### And the GPU cost is not the game's sprites

The sharpest part of this result: with `GameplayRenderer.Render` a no-op, the level
is not drawn at all -- and the GPU still takes ~24 ms across its 5 remaining
passes. So the fragment cost the viewport probe identified is **not** Celeste's
sprite rendering. It is the passes themselves: the per-pass clear quads and the
composite blits, each covering a full target.

That is a much more tractable target than "Celeste draws too much", and it
relocates the work in task #7: the sprite shader is not the thing to inspect
first. The clear and composite path is, even though the clear *program* is already
minimal -- five full-target clears plus composites is 1.68 Mpix, and 1.68 Mpix in
24 ms is 70 Mpix/s, still far below what a 222 MHz SGX543 should fill.


## dustedges and mirrors: no effect, and a caveat about the test level

| arm | fps | CPU work | draws |
|---|---|---|---|
| bloom+lighting+displacement+backdrops | 39.3 | 17946 us | 10 |
| ...plus dustedges,mirrors | 39.3 | 17669 us | 10 |

Identical. Both cuts are free to take and buy nothing, so there is no reason to
ship them.

**The caveat is worth more than the result.** Every measurement in this document
was taken in the prologue, because that is where `hw-gameplay.txt` lands, and the
prologue may simply contain no dust surfaces and no mirrors -- in which case these
arms cut code that was never running. `DustEdges.BeforeRender` and
`MirrorSurfaces.BeforeRender` could still matter in a level that uses them.

More generally: the whole cut ranking in this document is a ranking *for the
prologue*. The four cuts that do work (bloom, lighting, displacement, backdrops)
remove passes that run everywhere, so they should generalise -- but a level with
heavy lightning, speed rings or mirrors has a different profile, and nothing here
has measured one. A second autoinput script that reaches a later level would be the
way to check.


## The GPU cost IS the clears and composites, and 60 fps is reachable

The discriminator: with `GameplayRenderer.Render` already a no-op -- so the level's
sprites are not drawn at all -- does shrinking fragments still help? If yes, the
remaining GPU cost is the passes' own fills. If no, it is fixed scene overhead.

| arm | fps | frame | work | swap |
|---|---|---|---|---|
| four cuts + gameplay | 40.9 | 24.4 ms | 7695 us | ~16.7 ms |
| ...+ probe2 (1/4 fragments) | **59.4** | **16.8 ms** | 16631 us | 2.8-3.4 ms |

**Fragment-bound, decisively.** The frame went 24.4 ms to 16.8 ms with nothing
changed but rasterised area. So the ~24 ms is the **per-pass clear quads and
composite blits** -- full-target fills issued by this driver -- and not Celeste's
sprite shading, which was already absent in both arms.

That is a much better place for the cost to be: it is in code the port owns.

### A caveat on every "work" figure near 60 fps

`Celeste.cs:68` sets `base.IsFixedTimeStep = true`, so FNA's `Game.Tick` paces to
60 Hz and **waits** when it would run faster. That wait is inside the game loop, so
it lands in `work`, not in `swap`. Hence the apparent absurdity above: `work` rose
from 7695 to 16631 us while the frame got *faster*.

The per-phase split shows what is really happening:

```
update(+wait) 12989us   draw 3819us     (of a 16.8 ms frame)
```

The column is honestly labelled `update(+wait)` -- 13 ms of it is FNA idling, and
real draw CPU is under 1 ms. **So `work` is CPU-busy time only while the game is
below 60 fps.** At or near the cap it includes idle, and must not be read as load.
Every `work` figure quoted elsewhere in this document is from a run well below 60
fps, where the distinction does not bite.

### What 60 fps needs, restated with the mechanism known

| | measured | for 60 fps |
|---|---|---|
| GPU: per-pass clears + composites | ~24 ms (5 passes, 1.68 Mpix) | <=16.67 ms |
| CPU: `GameplayRenderer.Render` | 10.3 ms of a 17.9 ms total | must fit in 16.67 ms |

Both are now specific rather than vague. The GPU side is full-target fills in this
driver's own pass handling; the CPU side is one method's per-sprite submission. And
the combination is demonstrably enough to hit the cap, because an arm with both
reduced did exactly that.

## The concrete fix: VerifySampler opens a GPU scene to bind a texture

A traced gameplay frame, with the four cuts applied (5 passes, 1.68 Mpix):

```
bind target 1922x1082 (phys 960x544) (preserve)
  clear opts=0x1 rgba=0,0,0,0                     <- HudTarget: cleared, NO DRAWS
bind backbuffer 960x544
  clear opts=0x7 rgba=0,0,0,255                   <- backbuffer: cleared, NO DRAWS
bind target 320x180 (preserve)
  clear + 2 draws  (count=2052 from the 4096x4096 atlas -- the level)
bind target 320x180 (preserve)
  clear + 1 draw
bind backbuffer 960x544
  clear + 2 draws  (count=2 tex=256x16; count=2 tex=1922x1082 (rt) -- the HUD composite)
```

**Two of the five passes draw nothing at all**, and together they are 1.02 of the
1.68 Mpix -- 61% of the frame's fill. `profScenePixels` equals the sum of all five
binds, so all five really do open scenes and store tiles: an empty pass still
writes its whole surface out of the tile buffer.

### Why an empty pass opens at all

`Clear` is already fully lazy -- with no scene active it records into a pending
clear and returns, deliberately, because opening a scene there once faulted the
GPU. So a clear alone does not open a scene.

`GXM_UNLOCKED_VerifySampler` does:

```c
GXM_INTERNAL_ApplySamplerState(tex, sampler);
GXM_INTERNAL_BeginScene(renderer);          /* <-- here */
sceGxmSetFragmentTexture(renderer->context, reg, &tex->texture);
```

`sceGxmSetFragmentTexture` requires an active scene, so the scene is opened for the
API's benefit rather than because anything is being drawn. The game sets a render
target, clears it (lazily, no scene), binds a texture (**scene opens**), then
switches target without ever drawing -- and the port pays a full-surface tile store
for it. `VerifySampler` is called 8 times a frame.

### The fix

Defer the binding exactly the way `Clear` is already deferred: record
`pending[reg] = tex` in `VerifySampler`, and flush the recorded bindings at the
next real draw, after the scene is open. A pass that never draws then never opens
a scene, and the two empty passes disappear along with their 1.02 Mpix of stores.

Expected value: the probe that simulated a fill reduction of this scale reached
**59.4 fps**, FNA's own 60 Hz cap. So this is plausibly the whole remaining GPU
gap, in code the port owns, with no visual change.

### Implemented, measured, and the frame checked

`defer-texbind.txt`. `VerifySampler` records `pending[reg] = tex` and returns; the
draw path flushes the recorded bindings once its scene is open.

| arm | fps | work | draws | scenes |
|---|---|---|---|---|
| bloom+lighting+displacement+backdrops | 39.4 | 17783 us | 10 | 5 |
| ...plus defertex | **44.5** | 16978 us | 9 | **4** |

**+13%, and the mechanism is confirmed by the scene count rather than inferred from
the frame rate**: 5 passes became 4, one empty 510 Kpix pass gone. Only one of the
two, because the other is opened deliberately at present time -- the display queue
requires a scene to have rendered into the buffer before it will flip to it.

**The frame was checked, not just the frame rate.** A captured frame renders the
prologue correctly: Madeline, the snow platforms, spinners, the mountain sign, every
atlas sprite bound properly. No scrambling and no missing textures. The black
background is the `backdrops` cut behaving as documented.

**The bindings are sticky on purpose.** `VerifySampler` has no unbind path (it
returns early on a NULL texture) and FNA does not necessarily re-verify an unchanged
texture before every draw, so the mask is never cleared on flush -- the last known
binding for each register is re-applied at each draw. That reproduces the existing
behaviour, where a `sceGxmSetFragmentTexture` simply persists in GXM's context
state, instead of depending on the caller to repeat itself. Clearing the mask on
flush would have been the subtle bug.

Verified in the prologue only, which is the one level `hw-gameplay.txt` reaches. It
is in the `ship` configuration on that basis plus the argument above; a second
autoinput script reaching a later level would be the way to widen the check.


## The displacement cut was wrong twice, and shipped anyway

A user reported the image "shifted down and right a bit". The cause was the
`displacement` cut, and the mechanism is in Celeste's own code:

```csharp
Color baseColor = new Color(0.5f, 0.5f, 0f, 1f);
SetRenderTarget(GameplayBuffers.Displacement.Target);
Clear(baseColor);                 // NEUTRAL: the shader offsets by (value - 0.5)
```

`DisplacementRenderer.BeforeRender` does two jobs: it draws heat-wave and burst
effects, **and it clears the displacement buffer to the neutral 0.5**.
`Level.Render` then calls `Distort.Render(Gameplay, Displacement, ...)` every frame
whether or not any displacement exists. No-oping `BeforeRender` removed the clear,
leaving the buffer at 0 instead of 0.5 -- a constant -0.5 offset applied to the
entire screen.

**And it was slower, too:**

| config | fps | scenes |
|---|---|---|
| bloom+lighting+displacement+backdrops (+defertex) | 44.5 | 4 |
| **bloom+lighting+backdrops (+defertex)** | **46.7** | 6 |

Restoring displacement **adds two render passes and gains 2.2 fps**. The likely
reason: only `BeforeRender` was cut, so `DisplacementRenderer.Update` kept
accumulating points and `HasDisplacement()` kept returning true, selecting
`Distort.Render`'s expensive path over a buffer full of garbage. Cutting the
drawing while leaving the state behind made it both wrong and slow.

### Why it shipped, which is the part worth keeping

* **It was never measured on its own.** The `displacement` arm stalled both times it
  ran solo, and it went into the shipping config on the strength of the combined
  four-cut arm. A cut of unknown individual benefit shipped with a visible defect.
* **The correctness check looked for the wrong failure.** A frame was captured and
  judged to "render correctly" -- but that check was aimed at scrambled or missing
  textures, the failure mode of the *texture-deferral* change. A uniform shift
  survives a glance at an unfamiliar scene.
* **The letterbox measurement could not have caught it either.** Content sat at
  y=2..541 of 544, which is exactly right for a 320x180 buffer scaled x3 and
  centred -- because displacement moves content *within* the buffer, not the
  buffer's placement on screen.

**Rule this earns: a no-op cut is only safe when the method does nothing but draw.**
`BeforeRender` methods in Celeste routinely set up state -- clearing a buffer to a
neutral value, assigning shader parameters -- and deleting that state is not a
fidelity trade, it is a bug. Check what a method does besides drawing before cutting
it, and measure every cut on its own before it ships.

## Per-effect render resolution: real, but it saturates at 50%

`light-scale.txt` and `bloom-scale.txt` render LightBuffer and the two bloom blur
buffers below their requested size, using the same viewport mechanism as
hires-half. All four effects enabled, clocks pinned, defertex on:

| configuration | fps | scenes | work |
|---|---|---|---|
| bloom+lighting+backdrops CUT (ship config) | 46.7 | 6 | 18373 us |
| all effects on, 100% | 32.2 | 14 | 25051 us |
| all effects on, **50%** | **36.4** | 14 | 24451 us |
| all effects on, 25% | 36.9 | 13 | 25905 us |

Scaling engaged as intended (logged): LightBuffer 960x544 -> 512x512 -> 256x256,
bloom buffers 320x180 -> 160x90 -> 80x45.

**Two findings, and the second is the useful one:**

1. **50% is worth about 4 fps** of the 14.5 fps the effects cost.
2. **25% is worth nothing beyond 50%** -- 36.9 against 36.4, inside the ~1.4 ms
   noise floor, while visibly softening the lighting. So the finer steps below half
   are not options, they are quality thrown away for free. A menu offering
   25%/33% would be offering the player a worse picture for no frame rate.

**Why it saturates, and what it means for the next lever.** `work` barely moves
across all three arms (25051 / 24451 / 25905), so this is purely a GPU-side fill
saving -- and the effects' real cost is that they take the frame from **6 scenes to
14**. Once the buffers are halved, per-pass cost dominates and there is nothing
left for resolution to recover. Consistent with the rest of this document: passes
dominate, pixels do not.

So the remaining lever for making effects affordable is **reducing the number of
passes they add**, not their resolution. Bloom's gaussian is two passes over
TempA/TempB; the lighting composite is its own pass. Whether those can be merged
is a shader question, which is where the measurements now point.

### What the settings menu should therefore offer

Off / 50% / 100% per effect, and nothing finer. Backed by measurement rather than
by what looks generous in a menu.

## ATTRIBUTE2=12 is worth 112 MiB, not 26

param.sfo's ATTRIBUTE2 selects the application memory layout. Setting it to 12 --
one line in src/launcher/CMakeLists.txt -- moves the app's USER_RW budget by far
more than the ~26 MiB usually quoted for it:

| | first `free USER_RW` of the run |
|---|---|
| without the flag | 76 800 K |
| **with ATTRIBUTE2=12** | **191 488 K** |

Both are the first reading of a run, so this is like-for-like. **+112 MiB.**

This matters more than the number suggests, because memory pressure has shaped
several other decisions in this port and every one of them is now worth revisiting:

* **CDRAM for render targets was rejected** because CDRAM was 0 K free with
  USER_RW down to 13 MB -- there was no room to even test whether it was faster.
* **`defer-ending-art.txt` is effectively required**, worth ~24 MB, and removing it
  made the game exit.
* **Texture residency** (15 textures holding 63 of 93 MB, two 4096x4096 atlases at
  16 MB each) was a live problem.

The figure above is at startup. In a level the old build fell to 12-13 MB free,
which is the number that actually bit, so the in-level figure with the flag is the
one to measure next.

## The overworld is FILL bound, not pass bound, and hires-half is worth +33% there

Reported by the player: "i only really get 15-20 fps on the mountain". Measured at
the title screen, which is the same `Overworld` scene and the same
`MountainRenderer`, clocks pinned, no cuts:

```
GXM: profile 43 frames in 2046ms (21.0 fps) -- per frame: 47585us total,
     finish 0us x0, swap 23306us, driver 3267us, other 21011us;
     24 draws, 5 scenes, 0 rejected
GXM: work 24278us/frame | 3.37 Mpix/frame (6x screen),
     biggest pass 2030Kpix on the target
```

The five passes account for every pixel exactly, which is what makes the diagnosis
unambiguous:

| pass | size | pixels |
|---|---|---|
| **Celeste.HudTarget** | 1922x1082 | **2079 K -- 62% of the frame** |
| mountain-a (`MountainModel.buffer`) | 960x540 | 518 K |
| mountain-blur-a / -b | 480x270 | 130 K each |
| display | 960x544 | 522 K |
| | | **3379 K = the reported 3.37 Mpix** |

`MountainModel.ResetRenderTargets` already sizes its own buffer as
`min(1920, Engine.ViewWidth) x min(1080, Engine.ViewHeight)`, so the mountain
itself renders at 960x540 and needs no help. **The frame's problem is not the
mountain; it is that Celeste's interface target is four times the panel.**

Enabling `hires-half.txt`, same build, same scene, nothing else changed:

| | stock | hires-half | change |
|---|---|---|---|
| fps | 21.0 | **27.9** | **+33%** |
| total frame | 47.6 ms | 35.7 ms | −11.9 ms |
| GPU wait (`swap`) | 23.5 ms | 14.8 ms | −8.7 ms |
| CPU work | 24.3 ms | 20.9 ms | −3.4 ms |
| Mpix/frame | 3.37 | 1.82 | −46% |
| biggest pass | 2030 Kpix | 510 Kpix | −75% |
| **scenes** | **5** | **5** | **unchanged** |

### Why this does not contradict "passes dominate, pixels do not"

That conclusion came from `light-scale`/`bloom-scale`, which shrank buffers that
were *already at or below panel size* -- LightBuffer 960x544 and the bloom pair at
320x180 -- and it saturated at 50% for exactly that reason: those passes' pixels
were never the budget. This arm shrinks the one pass that is **4x the panel**, with
the pass count identical in both arms, and takes 8.7 ms off the GPU. So the rule is
narrower than it was written: *pixels stop mattering once every pass is about
panel-sized*, and one pass here never was.

**This was never measured in a level, and it should be.** HudTarget and WipeTarget
are 1922x1082 in gameplay too, so the same 1.56 Mpix/frame is being paid there --
against a frame that also carries the fourteen gameplay passes. Every in-level
number in this document above was taken with that pass at full size.

### The cost, and what is left

hires-half is a fidelity trade and stays opt-in: the HUD, dialogue, menus and the
journal render at panel resolution instead of being supersampled down. It is not a
pure loss -- 960x544 lands on the 32-pixel tile grid where 1922x1082 does not, so
the composite gets a real filtered downscale instead of the point-sampled one the
padded-pitch surface forces (see `GXM_INTERNAL_CreateTexture`).

After it, the overworld is **CPU bound**: 20.9 ms of work against 14.8 ms of GPU
wait, and they add rather than overlap, so the frame is 35.7 ms and vsync lands it
between the 33.3 ms and 50 ms steps -- hence 27.9 rather than a locked 30.

* **2.4 ms buys a locked 30 fps.** The cheapest candidate is the mountain's own
  bloom: `MountainModel.BeforeRender` ends in
  `GaussianBlur.Blur(buffer, blurA, blurB, 0.75f, clear: true, Samples.Five)`,
  which is two of the five passes. At this document's ~2 ms/pass that is about
  4 ms, comfortably enough -- but it removes the glow around the mountain, so it
  belongs in the settings menu rather than in a default.
* **The CPU half is the real ceiling.** `update(+wait) 12.3 ms` puts roughly half
  the work in Update, before a single draw call. The Overworld keeps every `Oui`
  alive and updating at once (the same fact behind the touch-menu PICO-8 misfire),
  which is the first thing to bisect. The managed sampler cannot see it -- it
  samples GC poll points and reports `no samples` here -- so this needs the cut
  harness, not the profiler.
