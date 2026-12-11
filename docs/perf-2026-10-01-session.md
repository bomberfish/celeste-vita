# Large-room performance — 2026-10-01 session log

Goal: Summit g-01 (1,123 crystal spinners, the current save) "excellent", and
Farewell's final room j-16 "at least somewhat playable". This is a running log;
newest state first, then how we got here.

## Where things stand

All numbers are stationary benchmark medians on the user's Vita (444/222 MHz),
`scripts/vita-autoperf.sh` with the ship marker set. "Update" and "draw" are per
rendered frame; with a fixed 60 Hz simulation, fps ≈ (1000 − 60·U) / D where U
is the cost of one simulation tick.

| Configuration | Summit g-01 | Farewell j-16 |
|---|---:|---:|
| Start of session (JIT, all existing hooks) | 23.0 fps | ~9.8 fps |
| **Default** -- runtime fixes, compiled hooks, GXM driver on its own core; game JIT-compiled, nothing built on a PC | **37.8 fps** | **18.0 fps** |
| Advanced -- game/FNA/BCL also LLVM-precompiled on a PC | **40.3 fps** | **20.3 fps** |

Same session, stationary benchmark, ship preset (`scripts/vita-perf-config.sh
<ip> ship`, which now includes `gxm-thread.txt`). In moving gameplay (motion
replays from a fixed start) Summit runs ~37 fps in the default configuration
and Farewell ~10-11 fps: Farewell is dominated by simulation (~11-14 ms per
60 Hz step), so it drops further than Summit when things move.

## How we got here

### 1. Runtime fixes (help everything, no build step)

* **Thread-local storage.** Mono reads per-thread runtime state (allocation
  buffer, last managed frame, thread state) on every allocation and every
  managed→native call. On the Vita it fell back to `pthread_getspecific`, a
  linked-list walk measured at ~400 ns. Mono's keys now live in fixed kernel TLS
  slots below TPIDRURO: two instructions, ~17 ns. **23.0 → 24.6 fps.**
* **Math intrinsics.** Every `Math.Floor/Ceiling/Round/Abs/Sqrt` was an icall
  through a full wrapper. Abs/Sqrt are now VFP instructions; the rest are direct
  calls (exact results, checked against the C library). → 24.9 fps.
* **Integer division.** The Cortex-A9 has no divide instruction, so every `/`
  and `%` was a *wrapped* icall (the profiler showed `__emul_op_irem` at 6.7%).
  The divide-by-zero/overflow checks are now inlined and the helper is called
  without a wrapper. → part of the 25.5 below.

### 2. LLVM AOT exploration (docs/llvm-aot.md)

The JIT generates weak ARM32 code (no global float register allocation, struct
copies everywhere), so the obvious idea was to precompile the game with Mono's
LLVM backend. That needed: building LLVM and a host→ARMv7-hardfp cross
compiler, a relocating ELF loader for the Vita (`vita_aot_loader.c`, verified
byte-for-byte against GNU ld), executable memory placed in the VM domain with
GOTs on the heap, and a hooked-method list so detours still land on JIT code.

Result: precompiling **the game itself gave almost nothing** (23.5–24.7 fps
vs 24.9 JIT with the runtime fixes) — the hot code was not in the game's own
methods but in the port's runtime-generated hooks, which can never be AOT'd.
Full mscorlib does not fit the ~20 MiB of executable memory; a profile-guided
subset (methods the device actually JIT-compiled, logged by `jit-census.txt`)
does, at ~2 MB.

### 3. Compiled hooks — the step that mattered

The hottest code was the port's own *DynamicMethod* hooks (e.g. the
`SpriteBatch.Draw` replacement alone was 17% of all samples), JIT-compiled.
`src/fasthook` (assembly `CelesteVitaFast`) holds hooks written as plain C#,
compiled against **publicized** copies of the player's FNA/Celeste (and the
port's own mscorlib) so they can name private members; the runtime skips access
checks for that one assembly. It is LLVM-compiled and contains no game code
(`vita-no-inline-from=Celeste` stops game methods being inlined into it). The
existing installers still guard each game method by IL hash and verify the
compiled replacement bit-for-bit against the game's own path on the device.

| Hook | What it does |
|---|---|
| `SpriteBatch.Draw` (both scaled overloads) | FNA's exact arithmetic, vertices written straight into the batch |
| `Image.Render` | straight to the compiled Draw |
| Crystal `Border.Render` | the 4-copy outline without mutating the Image; optionally **one silhouette sprite** per image (below) |
| `EntityList.Update/RenderExcept`, `ComponentList.Update/Render` | array-indexed loops with the List's own version check |
| `Collide.Check` (pair, offset) | plain-hitbox fast path, game's float order |
| `PlayerCollider.Check` | early-out for non-collidable entities (the player checks all 1,123 spinners every tick) |
| `Decal.Render` (culling) | skip decals whose frame lies wholly outside the view (425 decals drawn every frame before) |
| `SeekerBarrier.Render` (culling) | skip off-view barrier particles (one sprite per particle) |
| `WindSnowFG.Render` | foreground snow: texture lookup, camera read and sin/cos once per frame instead of per flake |
| `FloatySpaceBlock.MoveToTarget` | Farewell's floating blocks: when the first pass finds no rider (nothing moves), the second pass reuses those rider answers instead of re-scanning every actor; live again after any whole-pixel move or any rider override not known to be a pure query |
| `TileGrid.Render` | grids whose camera clip is empty return before the tile-replay bookkeeping; grids with no clip camera (floating blocks' autotiled groups, which the game draws whole every frame) draw only the tiles that can reach the current render target (viewport mapped back through the batch transform) |
| `Platform.MoveH/MoveV(float)` | every solid's per-step move (~450 calls/step in Farewell), with the exact round-half-to-even inline |
| `Scene.OnInterval` | per-step timers on hazards and effects, with the exact floor inline |
| `String.StartsWith/EndsWith(string)` | culture-sensitive overloads used on animation names every step; ordinal path when both strings are plain ASCII names and the culture is invariant/English (equal to Mono's collator on 900,000 random cases), else the original comparison |
| `Solid.HasRider`, `JumpThru.HasRider` | per-actor-type dispatch: `Actor`'s own `IsRiding` inlined onto the compiled collision check, overrides that are literally `return false` (puffers, seekers) skipped, everything else the virtual call |
| `AnimatedTiles.Update/RenderAt` | the animated-tile overlay walks every cell of the camera clip (~1,200) through `VirtualMap`'s shared-generic indexer each step and each frame; the compiled loop reads the 50×50 segments directly and skips a column's run through an empty segment at once (same cells, same order, game's own expressions). Summit `SolidTiles` update 0.47 → 0.23 ms/step |
| `Collide.Check/First/All(Entity, list)` | the tracker-list scans behind `CollideCheck<T>`/`CollideFirst<T>`/`CollideAll<T>` (every actor pixel-move asks `CollideFirst<Solid>` over ~130 solids in Farewell): the game walks the list through `IEnumerable` (a boxed enumerator per call, two interface calls per element); the compiled scan indexes the `List<Entity>` with the enumerator's own version checks and calls the compiled pair check |
| `FloatySpaceBlock.MoveToTarget` rider candidates | each group master now finds, once per call (again after any whole-pixel move), the actors within two pixels of the box around the whole group; each platform's `HasRider` scans only those. Valid only when every actor's `IsRiding` is one the scan may skip (base, `return false`, or the hash-checked pure overrides) -- true in Farewell's final room -- otherwise the full scans run |

Summit: 25.2 → 29.9 fps with the hooks; **→ 35.0 fps** with decal culling and
one-sprite crystal outlines.

**One-sprite outlines.** Each crystal image was drawn four times in black at
1-pixel offsets. With premultiplied alpha the four passes scale the destination
by Π(1 − aᵢ); a texture whose alpha is 1 − Π(1 − aᵢ), one texel larger, drawn
once gives the same pixels (exact where alpha is 0/1). The 68 silhouettes are
built once from the packaged atlas on disk (no GPU readback) into a texture the
GPU has never sampled.

### 4. Measuring properly

The sampling profiler charges time to whichever method polls next, so
per-method numbers are rough. Per-entity-type timing (`entity-timing.txt`,
every 8th pass timed inside the compiled list hooks) gave the real split:
Summit — spinner outline 4.1 ms/frame, decals 2.9, player update 2.1 ms/tick;
Farewell — `FloatySpaceBlock` 3.8 ms/tick, player 1.6, lightning 0.95,
puffers 0.81, `SeekerBarrier` render 4 ms/frame.

**Finding Farewell's cost.** Entity timing showed `FloatySpaceBlock` at 3.9 ms
of a ~12 ms step and unchanged by the compiled collision check. A focused
sampling mode (`prof-sample.txt` `focus <method>`: only samples whose stack
contains that method) showed what it spends time in: collision checks reached
from rider scans -- each block group asks every one of its ~100 platforms
`HasRider()` twice per step, each scanning ~20 actors through a virtual
`IsRiding`. Hence the compiled rider scan above (20,000 randomized desktop
comparisons against the game's own `HasRider`, mixed actor types).

**It did not help** (14.1 fps vs 14.8; `FloatySpaceBlock` still ~4.3 ms per
step): the focused sample was misleading -- samples are taken at safepoint
polls, and long poll-free stretches are charged to whatever polls next.
Splitting the timing by role showed the real shape: 60 of the 99 blocks are
their own group "master", so nearly every block runs the full group update
every step (~67 µs each, worst calls ~480 µs). The rider hook stays (exact,
cheaper per query) but the next target there is the pixel-move path
(`Solid.MoveVExact`), not rider queries. Lesson recorded: trust the per-type
timing, treat sample attributions as hints.

**Method timing in the default configuration.** Mono's enter/leave
instrumentation (`managed-timing.txt`) works on JIT-compiled methods, i.e.
exactly the shippable default. Summit, per rendered frame (instrumented, so
inflated): update 19 ms over ~2.3 steps -- `Player.Update` 2.1 ms/step,
spinner updates 1.8 ms/step, `MInput.Update` (input) only 0.4 ms/step; draw
17.4 ms -- gameplay entities 10 ms, backdrops 2.4 ms of which **foreground snow
(`WindSnowFG`) 1.8 ms**, tile grids 1.5, bloom 1.4, lighting 1.3, HUD 0.7.

`WindSnowFG.Render` looked up the same atlas texture by name, read the camera
twice and recomputed sin/cos of one shared angle for each of its 240 flakes;
the compiled replacement does those once per frame (identical vertices; checked
against the game's render on device).

**Farewell method timing** (default configuration; the instrumented run fell
into an 11-step-per-frame catch-up spiral, so per step): `FloatySpaceBlock`
5.4 ms of which `MoveToTarget`'s own code 3.2 ms (60 group masters per step);
`Solid.Update` 1.1 ms (124 solids, mostly zero-speed moves); `Player.Update`
1.6 ms; `Puffer.Update` 0.9 ms for 10 puffers; lightning 0.8 ms. Each master
asks every platform `HasRider()` in both of `MoveToTarget`'s passes; in the
common case the first pass finds no rider, moves nothing, and the second asks
the same questions again -- hence the reuse above (checked on the desktop
against the game's method over 300 random worlds x 90 steps, with riders,
pixel moves and squishes).

**Player update.** `Player.Update` costs ~2.2 ms per step in Summit, ~1.7 ms in
its own body. A focused sample showed culture-aware string comparison
(`SimpleCollator`) under it: `PlayerSprite.Running` and friends call
`LastAnimationID.StartsWith("run")`, which on Mono runs the Unicode collator
every time. Hence the `StartsWith/EndsWith` hook above. (`Platform.MoveH/V` and
`OnInterval` were compiled as broad cleanups; on their own they moved Farewell
from 16.4 to 16.5 fps, i.e. within noise.)

**Where Farewell's step time now sits.** Instrumenting the compiled rider
query split it: fetching the actor list ~0.6 us, the scan over ~20 actors
~11 us -- about 0.5 us per actor even when the actor is only type-checked and
skipped. The compiled code is lean (the type test is an inline load); the cost
is memory latency, touching each actor, its collider and type data, ~125 times
per step. A bounding-box pre-filter for actors far from the platform (exact:
every trusted IsRiding looks at most one pixel away) did not change the step
time. This part of the remaining cost is the shape of the game's algorithm,
not its compiled form.

**Where a Summit step goes now** (entity timing with consecutive entities of a
kind timed as one run, so the clock is read only at run boundaries; per step):
player 2.2 ms; ~1,040 hidden spinners 1.0 ms (about 1 µs each); 84 visible
spinners 0.55 ms (6.5 µs each); particle systems 0.7 ms; `SolidTiles` 0.23 ms.

**Spinners are bound by memory, not code.** A hidden spinner's update is a
handful of comparisons and two stores, yet costs ~1 µs. Doing it inline in the
compiled entity loop instead of a virtual call into JIT code
(`hidden-spinners.txt`, exact: checked against the game's `Update` around all
four view edges on the device) left it at ~1 µs; this is also why precompiling
the whole game moved Summit by only ~1.5 fps. Reading entities a few slots
ahead to overlap their cache misses made it *slower* (1.23 µs): the
Cortex-A9 stalls on the first use of a missed load, so a plain read-ahead just
moves the stall. Removed. (A true `PLD` would need a Mono intrinsic; measured
first with a native microbenchmark, below.)

**What memory and the JIT actually cost** (`microbench.txt`, native pointer
chase and random visits of 32-byte nodes; managed constructs JIT-compiled):

| Working set | Dependent load | Random visit | Visit, prefetch 4 ahead |
|---|---:|---:|---:|
| 16 KB (L1) | 10 ns | 64 ns | 125 ns |
| 128–512 KB (L2) | 56–60 ns | 115 ns | 131–137 ns |
| 2 MB | 166 ns | 230 ns | 145 ns |
| 16 MB (DRAM) | 281 ns | 357 ns | 164–173 ns |

So L2 is at least 512 KB and DRAM costs ~280 ns a miss; prefetching only pays
for data that is really in DRAM, and costs more than it saves otherwise (the
prefetch column includes an extra software divide). In JIT-compiled C#, one
element of a `List<T>` costs **205 ns with `foreach`** and 158 ns by index,
against 60 ns for an array: `List<T>`'s indexer and enumerator are just over
the JIT's 20-byte inlining limit, so every step is a call. Every `foreach`
over a tracker list in game code pays that (e.g. the player checks ~1,120
`PlayerCollider`s a step). Experiment: `jit-list-inline.txt` marks those
methods for inlining (behaviour unchanged; same IL and checks).

**Not measurable as frame rate:** the `AnimatedTiles` hook and the inline hidden
spinners together (Summit 35.2 fps, Farewell 15.5 fps vs 35.4–35.9 / 15.9 before;
run-to-run spread is about ±0.5 fps). `jit-list-inline.txt` likewise: Summit
35.3 fps with and without it (Farewell 16.5). Neither marker is in the ship
preset; the `AnimatedTiles` hook is (it rides on `compiled-hooks.txt`).

### 5. The GXM driver on its own core (`gxm-thread.txt`)

The game thread spent ~3.1–3.5 ms of every Summit frame inside the GXM driver
(13 render-target switches at ~83 µs of scene end/begin, ~20 draws, vertex
uploads, the swap), none of which produces anything the game reads back. With
`gxm-thread.txt` the per-frame entry points only record their arguments in a
2 MiB ring (`src/fna3d_gxm/gxm_queue.inc`); a worker thread on the third core
replays them in order through the driver's own functions, under its lock. What
a call reads when it is made is captured with it: pointer arguments by value,
vertex/index uploads by copy, and for draws the shaders MojoShader has bound
plus their packed uniforms (the game commits the next effect pass long before
the worker reaches the draw). Everything else -- resource creation, texture
uploads, read-backs, getters, disposal, calls from loader threads -- drains the
queue and runs synchronously as before. The game thread runs at most one frame
ahead.

Three things had to be found on the device:

* The ring first came from the C heap; the texture loader allocates each
  atlas's payload there and treats out-of-memory as "not in the pack", so the
  gameplay atlas silently failed to load. The ring is now its own memory block.
* FNA routes FNA3D's log functions into managed code; the worker is not a Mono
  thread and hung the game on its first log line. On the worker the driver logs
  natively.
* The driver's swap calls three hooks into the runtime (settings tick, autoinput,
  timing report) that must run on the game thread; the worker defers them to
  the game thread's next swap.

**Moving gameplay and worker placement.** A Summit motion replay from a fixed
start (`scripts/autoinput/summit-g01-motion.txt`) is steady without the worker:
33.9–34.2 fps over six runs. With it, most runs were 36.9–37.2, but one fell to
33.0: for half a minute the worker needed 6–8 ms a frame instead of ~3.7 and the
game thread waited ~3 ms a frame for it -- pinned to one core, it was being
preempted there (audio streaming and FMOD threads run at a higher priority with
default affinity). Allowed on either free core it ran 37.2 fps in both rounds;
raised priority, 37.0; both, 36.4–37.6; none starved in eight runs. The default
is now "either free core" (`gxm-thread.txt` may say `cores=2` or `prio=N`).

Result, same session, default configuration: **Summit 34.1 → 37.2 fps**;
Farewell 16.2 fps (within its 15.5–16.5 spread). Per frame 202 calls queued
(Summit) / 250 (Farewell), none synchronous; the worker is busy 3.5–4 ms. The
game thread's own work grew by ~1.5 ms while the worker runs: this game is
memory-latency bound, and a second core generating memory traffic slows it.
Farewell's draw time fell (16.3 → 14.7 ms/frame) but its simulation slowed by
about as much (12.1 → 12.7 ms/step). Captured frames are identical to the
single-threaded path apart from the falling snow.

**Farewell simulation, two more exact cuts** (stationary j-16, threaded driver,
same session; each switchable for A/B):

| Rider candidates | List scans | fps | update ms/frame |
|---|---|---:|---:|
| on | on | 17.1 | 43.9 |
| on | off | 16.8 | 44.7 |
| off | on | 16.5 | 45.6 |
| off | off | 15.7 | 48.3 |

Moving gameplay (the motion replay) varies by more than ±0.7 fps between
identical runs, so these small differences do not resolve there; the
stationary ordering is consistent. Summit is unaffected (37.5 vs 37.1).

## Bugs found on the way (fixed)

* **Four-minute title-screen load.** Without `gxm-thread.txt` the game's
  background load took ~240 s (`DONE LOADING`), up from 30-60 s, and the time
  grew with every hook added this session (135 → 160 → 197 → 241 s). Not the old
  code-write stall: timestamped logs (`log-times.txt`, new) showed `MTN DATA
  LOAD: 208844ms` against 1 s. The hook installers run from the per-frame
  settings tick, and each runs a self-check against the game's code; that tick
  ran inside `GXM_UNLOCKED_SwapBuffers`, under the device lock, so the main
  thread held the lock through ~200 s of checks while the loader thread waited
  to create the mountain models' vertex buffers. The threaded path already ran
  the tick after the swap, outside the lock, which is why it never showed this.
  Now both paths run the game-thread callbacks after the lock is released
  (`GXM_INTERNAL_RunGameThreadHooks`). Measured: plain loads 42-71 s (6 runs),
  threaded 42-57 s; all 59 hooks still install and pass; the checks themselves
  dropped from ~203 s to 34-58 s, having been slowed by the same contention.

* **Frozen chapter end (Summit).** The end-of-chapter screen loads its whole
  art set at once on a background thread (`COMPLETE_LEVEL`); the Summit's is 31
  layered images. Padded to power-of-two extents by the GPU's swizzled layout,
  they needed ~80-100 MB on top of a resident level, and an allocation failed.
  Two faults turned that into a hang: FNA turns `FNA3D_LogError` into a managed
  exception thrown from inside the driver, which unwound past `GXM_UNLOCK` and
  leaked the driver lock -- the loader caught it and went on, the game thread
  waited on the lock forever. Fixed in the driver (an error raised under the
  lock is held until the outermost unlock and raised there; every error site
  already bails out cleanly) and avoided at the source: textures created on the
  `COMPLETE_LEVEL` thread are stored at half size as RGBA, each 2x2 averaged at
  upload (the art is shown on a 960x544 screen, about half scale; ~4x less
  memory; `complete-full-res.txt` disables it). A texture that still fails to
  load gets a 1x1 stand-in instead of staying null. Verified on hardware with
  `debug-complete.txt` (new: completes the debug-scene chapter): the Summit
  complete screen now appears and runs; chapter 1's still does.

* **Ship-only crash:** JIT-compiled game code calling the precompiled mscorlib's
  shared generic `List<T>.Enumerator` misbehaved (a room lookup found nothing and
  `Session`'s constructor dereferenced null). The loader now only uses BCL
  images together with a precompiled game.
* **`System.Core` image never loaded:** the info symbol mangles `.` to `_`.
* **Exceptions clobbered float registers in LLVM code:** Mono's ARM unwinder
  restored the callee-saved VFP registers d8–d15 only on iOS, so a catch handler
  in LLVM-compiled code resumed with the thrower's float registers. Enabled for
  the Vita (`exceptions-arm.c`). Found because an on-device reference check
  produced garbage bounds after a caught exception.
* Harness: FTP wedges come from overlapping transfers; one remote reboot only.

## Shipping

* `scripts/vita-perf-config.sh <ip> ship` now also enables `compiled-hooks.txt`,
  `decal-cull.txt` (decal, barrier-particle and off-target image culling),
  `crystal-silhouette.txt`, `tracker-types.txt` and `ignorecase-lookups.txt`.
* Images with no game code (the hook assembly, the compiled hooks DLL and
  image) are staged with `scripts/build-aot.sh <ip> --ship` into `dist/aot/`
  and packed into the VPK as `app0:aot/`; the loader and the hook loader fall
  back there when `ux0:data/Celeste/aot/` has none. The compiled hooks only load
  against the exact Celeste.exe they were built for (Mono checks the GUID);
  otherwise the generated hooks are used.
* The game/FNA/BCL images stay an advanced, PC-built option
  (`scripts/build-aot.sh <ip>`); the BCL images are only used together with
  a precompiled game.

## Still open

* **Where the remaining time is.** Summit, default configuration, per frame:
  ~28 ms = simulation ~12 ms (1.7 steps of ~7 ms) + draw ~16 ms. Within a step:
  player 2.2 ms, spinners 1.6 ms, particles 0.7 ms, and many small items. Within
  the draw: crystals (spinner, outline, filler) ~4–5 ms, GXM driver ~3.5 ms,
  backdrops, bloom 1.4 ms, lighting 1.3 ms, HUD 0.7 ms.
* **Why the last round moved nothing.** What is left is spread thin across
  thousands of objects, and each costs mostly DRAM misses (~280 ns each on this
  444 MHz Cortex-A9), not instructions. Compiling more code, inlining and
  read-ahead do not change that. Precompiling the entire game buys ~1.5 fps.
* **The one large lever left** is moving the GXM driver's ~3.5 ms/frame
  (scene begin/end ~83 µs × 13 render-target switches, draws, vertex uploads,
  swap) onto another core: a command queue between FNA3D and GXM. Estimated
  Summit 35 → ~40 fps. It needs uniform/vertex data snapshotted at enqueue
  time and synchronous paths for calls with results (`ApplyEffect`'s state
  changes, resource creation, readback); multi-day and risky.
* Farewell simulation (~11 ms/step): `FloatySpaceBlock` group moves, player,
  lightning, puffers; same memory-bound shape.
