# FNA3D on sceGxm

`src/fna3d_gxm/` implements FNA3D's 72-entry device vtable on the Vita's GPU
API. It is a real driver, not a shim over vitaGL: it owns the GXM context, the
display queue and the shader patcher directly.

## Version pinning

FNA3D is pinned to commit `dba98a7` and MojoShader to `c9037d9` — the exact
commits FNA 21.03.05 was released against, and 21.03.05 is the FNA build that
Celeste 1.4.0.0 ships. This matters because the port loads the player's own
`FNA.dll`: the managed P/Invoke signatures and struct layouts have to match the
native side exactly, and FNA3D's ABI has changed several times since (25.x moved
to SDL3 and SDL_GPU). `scripts/fetch-deps.sh` holds the pins; do not bump them
without re-checking against the game's `FNA.dll`.

## Shader pipeline

The Vita's only shader compiler is Sony's Cg compiler, reachable at runtime
through `libshacccg.suprx` (wrapped by vitaShaRK). FNA hands FNA3D compiled DX9
shader bytecode. So:

```
DX9 bytecode
  → MojoShader, profile "hlsl"        (mojoshader_gxm.c)
  → HLSL→Cg source translation        (gxm_cg_translate.c)
  → SceShaccCg via shark_compile_shader
  → sceGxmShaderPatcherRegisterProgram
```

### Why translation is safe here

This is not a general HLSL→Cg compiler and does not need to be. The input is
always MojoShader's own machine-generated output for a DX9 shader, which is
extremely regular. Measured across the entire corpus that matters — Celeste's 13
effects plus FNA's 7 stock effects, 93 shaders — the output uses:

- one type, `float4` (plus `int4`/`int2`/`int` in FNA's stock effects only)
- intrinsics `dot normalize frac abs rsqrt sign pow floor log2 exp2 max min sin
  lerp any` — every one identical in Cg
- exactly one texture method, `Texture2D.Sample`, whose arguments match `tex2D`
- a closed set of semantics: `POSITION0 NORMAL0 COLOR0/1 TEXCOORD0/1/2
  BLENDWEIGHT0 BLENDINDICES0 SV_Position SV_Target0`

The translator rejects anything it does not recognise rather than passing it
through, because unrecognised HLSL reaching the Cg compiler produces errors that
are very hard to trace back.

It also rewrites MojoShader's struct-based entry point into a flat parameter
list. GXM binds vertex attributes by shader register index, resolved via
`sceGxmProgramFindParameterByName`, and a named top-level parameter (`in_v0`)
resolves reliably where a struct member's name is not something we should rely
on.

One subtlety preserved on purpose: MojoShader emits `output = (T) 0;`, which Cg
cannot express as a struct cast. A shader may write only `.xy` of an output and
depend on `.zw` being zero, so the translator emits an explicit per-output zero
initialiser instead of dropping it.

### Testing it without hardware

`gxm_cg_translate.c` has no GXM or MojoShader dependency, so the identical code
runs on a host:

```sh
./src/fna3d_gxm/tests/build-host-tests.sh
./work/host/cgtest -q "<celeste>/Content/Effects/"*.xnb work/fxb/*.fxb
# cgtest: 93 shader(s) translated, 0 failed
./work/host/fxdump "<celeste>/Content/Effects/Distort.xnb" hlsl   # see the input
```

`work/fxb/*.fxb` comes from `monodis --mresources FNA.dll`, which extracts FNA's
stock effects (including `SpriteEffect`, the one SpriteBatch uses and therefore
the most important shader in the game).

### Shader cache

On-device Cg compilation costs tens of milliseconds per shader. Every result is
cached to `ux0:data/Celeste/shadercache/<hash>.gxp`, keyed by a hash of the
input bytecode, the entry point name and a cache version. First launch pays for
~93 shaders once; later launches load binaries. Bumping
`SHADER_CACHE_VERSION` in `mojoshader_gxm.c` invalidates every stale entry, and
must be bumped whenever the translator changes.

## GXM behaviours that shape the driver

**Scenes.** All drawing happens between `sceGxmBeginScene` and `EndScene`, but
FNA3D's model is immediate. Scenes are opened lazily on the first clear or draw
and closed when the render target changes, when a resource is read back or
destroyed, and at present.

**Blend state lives in the fragment program.** Not on the context. So every
(fragment shader, blend state, output colour format) triple is a distinct
`SceGxmFragmentProgram`, kept in a small linked-list cache keyed by a hash of
the fields that actually reach `SceGxmBlendInfo`. Same for the vertex attribute
layout, which is baked into `SceGxmVertexProgram`, keyed by (shader, hash of the
attribute and stream arrays handed to the patcher).

**There is no clear command.** Depth and stencil clears requested before any
drawing are folded into the scene's background value and force-load mode, which
costs nothing. Colour clears draw a full-screen triangle strip with a dedicated
Cg shader pair — cheap on a tile-based deferred renderer. A clear arriving
mid-scene draws the quad with depth/stencil write state set appropriately, then
restores the game's state.

**Sampler state lives on the texture**, not on a sampler object, so
`VerifySampler` applies filter and address modes to the `SceGxmTexture` control
words and skips the write when nothing changed.

**No non-indexed draw.** `DrawPrimitives` uses a persistent 64K-entry identity
index list allocated once in GPU-mapped memory, applying `vertexStart` by
offsetting the vertex streams. Building an index list per call would need
GPU-mapped memory that stays alive until the scene is submitted; the earlier
version of this code allocated with `SDL_malloc` and freed immediately, which
was both unmapped and a use-after-free from the GPU's point of view.

**Everything the GPU reads must be mapped** through `sceGxmMapMemory`, which is
what `gxm_mem.c` centralises. Render targets and display buffers go in CDRAM
(fast, 256KB allocation grain); textures and buffers go in main RAM, because
Celeste's atlases are far larger than the 128MB of CDRAM.

**`baseVertex` is applied exactly once**, folded into the vertex stream pointers
by `ApplyVertexBufferBindings`, because GXM has no base-vertex draw call. This
mirrors what FNA3D's OpenGL driver does when
`ARB_draw_elements_base_vertex` is unavailable. Applying it in the draw as well
would double-count it.

## Never bind a disabled depth surface

`sceGxmDepthStencilSurfaceInitDisabled` looks like the correct way to say "this
pass does not use depth". GXM accepts it, Vita3K runs it happily for thousands of
frames, and on hardware it faults the GPU a few frames in — silently, taking the
whole console down.

vitaGL has shipped GXM render-to-texture for years and contains **zero** uses of
that function: every framebuffer object gets a real, tile-aligned depth buffer
whether or not the app asked for depth. This driver now does the same. A render
target bound without a depth renderbuffer gets one allocated lazily
(`GXM_INTERNAL_EnsureTargetDepth`), sized to whole 32x32 tiles with the stride in
samples, depth-only `DF32M` since no stencil was requested.

Two related traps, both of which also fault rather than erroring:

- Configuring load/store modes on a disabled surface points the depth unit at
  address 0. The driver tracks `currentDepthEnabled` because a NULL *pointer*
  check does not tell you whether depth is usable -- a disabled surface is a
  perfectly valid pointer with `depthData == NULL`.
- `scenesPerFrame` is not a hint; see below.

Debugging this one is worth recording, because three plausible theories were
wrong and each cost a console lockup: it was not the scene budget (raising it
moved the failure but did not remove it), not missing render-target sync objects
(the failure predated adding them, and vitaGL passes NULL there too), and not
two scenes per display buffer (Vita3K measurement confirmed the deferred clear
had already reduced it to one, and hardware still faulted). The signature that
finally mattered was that it always died on frame 3 with three display
buffers — the first frame to reuse one — and the way it was found was reading a
mature implementation and diffing behaviour, not reasoning from the API docs.

## One scene per display buffer per frame

This is the rule that matters most, and getting it wrong faults the GPU rather
than returning an error.

A colour surface is handed a fragment sync object at `sceGxmBeginScene`, and that
object is a single fence. Open two scenes on the same display buffer in one
frame and the display queue's flip waits on the *first* scene's signal, not the
last — so once the display buffers wrap around, the next frame begins writing a
surface the previous frame is still reading. Every working GXM application opens
exactly one scene per display buffer per frame.

The driver originally broke this because `Clear` opened a scene immediately. A
frame that clears the backbuffer, renders to a target, then composites, produced
**two** backbuffer scenes. With three display buffers the symptom was precise and
initially baffling: frames 0, 1 and 2 rendered correctly and frame 3 — the first
frame to reuse a display buffer — took the console down.

`Clear` now records a `GXM_PendingClear` against its target instead. The scene
that the next draw opens applies it: depth and stencil through the scene's
background values, which is free, and colour as a full-screen quad drawn first.
Pending clears live on the target (`GXM_Texture.pendingClear`, or
`backbufferPendingClear`), so switching away and back does not cost a scene.
`SwapBuffers` opens one if a frame cleared and drew nothing, because the display
queue will not flip to a buffer nothing rendered into.

Beyond correctness this removes a wasted tile pass per clear, which is not
nothing on a tile-based GPU.

## scenesPerFrame: a hang, not an error

`SceGxmRenderTargetParams.scenesPerFrame` is not a hint. GXM sizes per-scene
internal structures from it, and exceeding it corrupts GPU state badly enough to
hang the whole console — the system stops responding to network and needs a
physical power cycle. There is no error return and nothing in any log.

The driver originally declared `1`, copied from the single-scene examples most
vitasdk code is based on. That is wrong for anything that switches render
targets: every `SetRenderTargets` closes one scene and opens another, so a frame
that renders to a target and then composites it to the screen already needs 2 on
the backbuffer. Celeste has gameplay, lighting, bloom and mirror passes and will
need several. It is now `GXM_SCENES_PER_FRAME` (8, the documented maximum).

Because the failure mode is a whole-system hang rather than a diagnosable error,
`GXM_INTERNAL_BeginScene` now counts scenes per target per frame (reset lazily
against the frame counter, so no per-target bookkeeping list is needed) and logs
an error if the declared limit is ever exceeded. Do not remove that guard.

## The device is used from more than one thread

Celeste creates and fills textures, vertex buffers and render targets on its
loader threads (`RunThread`: `GAME_LOADER`, `OVERWORLD_LOADER`) while the main
thread renders, and FNA passes those calls straight through to the driver. The
driver logs this once, from the texture upload path, so the assumption is checked
every run rather than remembered:

```
GXM: texture uploads are arriving from a thread other than the one that created
the device; the device lock is load-bearing (reported once)
```

Two things go wrong without a lock. The obvious one is two threads inside the GXM
context at once. The one that actually bit is subtler: an upload's "make sure the
GPU is not still reading this" step closed the scene the *other* thread was
drawing into. Its next `sceGxmDraw` then failed with
`SCE_GXM_ERROR_NOT_WITHIN_SCENE`, and because FNA's `FNA3DLogError` raises a
managed exception, one bad frame killed the game:

```
GXM: sceGxmDraw failed (0x805B0006) on the backbuffer
System.InvalidOperationException: ...
  at Microsoft.Xna.Framework.Graphics.GraphicsDevice.Present ()
```

It appeared on the fourth run of an unchanged build, mid-load, right after
`MTN DATA LOAD` — i.e. exactly when a loader thread is busiest. Vita3K's own log
confirmed the driver's report (`sceGxmDraw returned
SCE_GXM_ERROR_NOT_WITHIN_SCENE`), which is what separated "the driver misread a
return code" from "the call really did fail".

The fix has two halves:

- **A device lock.** Every entry point that touches the context, the shader
  patcher or GPU memory takes `GXM_Renderer.contextLock`; the bodies are
  `GXM_UNLOCKED_*` and the vtable gets generated wrappers. SDL's mutexes are
  recursive, so nesting is safe. FNA3D's own OpenGL driver instead marshals such
  calls to the render thread through a command queue drained at present time;
  that would pin every upload to a frame boundary, and Celeste's load creates
  about a thousand textures — a floor of sixteen seconds at 60Hz. A mutex costs
  nothing by comparison, and it is sufficient because scenes are the only state
  that spans calls and every drawing path opens one if none is open.
- **Uploads that do not close the scene.** A texture the GPU has never sampled
  cannot be in flight, which is every upload during a load: create, fill, draw
  with it much later. `GXM_INTERNAL_SyncBeforeTextureWrite` now stalls only when
  `GXM_Texture.lastUseFrame` says the texture could still be in a queued scene
  (the same fence test the buffer path already used). Without this the lock would
  be correct but the frame would be split into a new scene per upload, and
  `scenesPerFrame` is a hard limit — see above.

## The -fshort-enums split is noise, and now measured

The port compiles its own code with `-fno-short-enums` because FNA reads
MojoShader's effect structs through `[StructLayout(Sequential)]` mirrors that
assume 4-byte enums; packing them to a byte produced an `IndexOutOfRangeException`
inside `INTERNAL_parseEffectStruct`. Everything else in the toolchain -- Mono,
SDL, vitasdk, newlib -- uses the ARM EABI default, so the linker warns for every
object we contribute:

```
uses 32-bit enums yet the output is to use variable-size enums;
use of enum values across objects may fail
```

The warning is generic; the question is whether any struct actually *crossing*
that boundary changes shape. It does not. Every psp2 and SDL type this driver
fills in or reads was compiled both ways and the symbol sizes compared
(`char probe[sizeof(T)]` read back with `nm --print-size`, plus `offsetof` probes
for the enum-typed fields):

`SceGxmBlendInfo`, `SceGxmVertexAttribute`, `SceGxmVertexStream`,
`SceGxmRenderTargetParams`, `SceGxmContextParams`, `SceGxmShaderPatcherParams`,
`SceGxmInitializeParams`, `SceGxmTexture`, `SceGxmColorSurface`,
`SceGxmDepthStencilSurface`, `SceDisplayFrameBuf`, `SceIoStat`, `SceCtrlData`,
`SDL_Event` and its keyboard/controller members, `SDL_DisplayMode` --
**byte-identical under both ABIs**, because they use sized bitfields or explicit
integer types rather than bare enums.

Enum-typed *arguments* are safe by the EABI's own rules: anything narrower than a
word is promoted to a word in a register. So the warning can be left alone, and
`-fno-short-enums` must stay.

## Known gaps

These are unimplemented and say so loudly at runtime rather than silently
misbehaving:

| Gap | Where | Impact on Celeste |
| --- | --- | --- |
| Occlusion queries | `GXM_CreateQuery` returns NULL and logs | None; Celeste never uses them |
| 3D/volume textures | `GXM_CreateTexture3D` logs an error | None; GXM has no volume texture type at all |
| MSAA | `GetMaxMultiSampleCount` returns 1 | None; the game does not request it |
| `BlendFactor` blend factors | warns, falls back to `ONE` | None; Celeste selects none of them |
| Multiple render targets | warns, uses target 0 | None |
| Render-target mipmap generation | `ResolveTarget` warns | None |
| Cube textures | `GXM_CreateTextureCube` logs an error and returns NULL | None; the game creates none. GXM cube layouts are swizzled and the upload path here is row-linear, so a shuffled image was the alternative |
| Per-aspect depth/stencil clear | warns; clearing one aspect resets the other | None; Celeste always clears both together. GXM's force-load control is not per-aspect |
| Line strips | mapped to `LINES` | Debug drawing only |
| `GetSysRenderer` | reports nothing rather than a wrong API type | None |

## What the review found

The driver was written in one pass, then put through a four-lens adversarial
review (GXM API correctness, FNA3D contract conformance, memory/lifetime, and
the shader path), with every finding independently refuted-or-confirmed by a
second pass. 52 findings, 20 confirmed, 32 refuted. The ones that mattered, all
now fixed:

- **`ApplyEffect` never closed the previous MojoShader pass.**
  `MOJOSHADER_effectBeginPass` asserts that no pass is open, so this was a hard
  assert on the second draw batch. The driver now tracks the current
  effect/technique/pass and closes or commits as FNA3D's OpenGL driver does.
- **The clear quad ran with the viewport transform disabled.** GXM then treats
  the post-divide position as screen coordinates, so a clip-space `[-1,1]` quad
  covered a sub-pixel sliver and `Clear` painted nothing. Every GXM call
  returned success; the symptom would have been a black screen in the smoke
  test. Now overrides the viewport to cover the surface and restores the game's
  afterwards.
- **`DF32M_S8` was initialised with a NULL stencil plane.** That format is the
  *separate-plane* depth+stencil format, so the ZLS unit would have loaded and
  stored stencil from address 0 on every scene. Now allocates a real stencil
  plane, and uses depth-only `DF32M` when the caller asked for D24.
- **The identity index list held values above GXM's limit.** `gxm.h` states
  16-bit index values must be below 64000; the list was 65536 entries. Now
  63999, with `DrawPrimitives` chunking large draws instead of truncating.
- **Deleting a shader freed a program the pipeline caches still referenced.**
  The vertex/fragment program caches key on the patcher id, so unregistering at
  delete time left dangling entries and let a later registration collide with a
  stale key. Programs are now retired to a list and reclaimed at device
  teardown, after the caches have been released.
- **Dynamic buffer renaming was a fixed 3-deep rotation.** FNA's
  `DrawUserPrimitives` discards on every call and Celeste's
  `MountainModel.BeforeRender` issues seven inside one render-target pass, so
  from the fourth onward the earlier draws in that scene would read later
  uploads — scrambled geometry in the overworld. Renaming now allocates slots
  on demand and only reuses one the display queue proves the GPU is done with.
- **Texture uploads raced the GPU**, and `ReadBackbuffer` read the previously
  presented frame rather than the one just drawn.
- **The scene-state replay was incomplete** — stencil state, polygon mode and
  depth bias were not re-applied when a new scene opened, so a setter that
  early-returned on an unchanged value could lose it permanently.
- **The HLSL→Cg body parser ended at the first line starting with `}`.** Latent
  rather than live: MojoShader emits brace-lines for `IFC`/`ELSE`/`ENDIF`,
  `REP`/`ENDREP` and const-array initialisers, but no shader in Celeste or FNA's
  stock effects contains one today. It now tracks real brace depth, and
  `cgtest_synth` has regression cases with a branch and a loop — the previous
  test could not have caught this, because a truncated body still "translates
  successfully".

## Hardware bring-up checklist

Nothing below has been run on a console yet. In order:

1. **`celeste-vita-smoketest.vpk`** — needs no game files. It writes everything
   FNA3D reports to `ux0:data/celeste-vita-smoketest.log`, so a failed run
   leaves an explanation rather than a black screen. A cycling colour means
   device creation, the display queue, scene management, buffer renaming and the
   clear shader path (Cg → SceShaccCg → shader patcher → vertex/fragment program
   → draw) all work. If the log says device creation failed, the usual cause is
   the runtime Cg compiler not being installed at `ur0:data/libshacccg.suprx`.

   Note what this does *not* cover: MojoShader's DX9→HLSL→Cg translation, since
   there is no shader bytecode without the game's files. That path is covered on
   the host instead by `cgtest` over the real corpus.
2. **Linear texture stride.** GXM linear textures require an 8-byte-aligned row
   stride. `GXM_INTERNAL_CreateTexture` refuses non-conforming widths with an
   explicit error instead of misreading memory, but the exact constraint per
   base format is worth confirming against real uploads before trusting it.
3. **Viewport Y orientation.** The driver flips Y via a negative viewport scale
   to match XNA's top-left origin. If the first rendered frame is upside down,
   that single sign is the reason.
4. **Depth surface stride.** Allocated as whole 32x32 tiles with the stride
   expressed in samples. Worth validating with an actual depth-tested draw.
5. Only then wire in the real launcher and start on content.

## Compressed textures must be swizzled (fixed)

GXM will not sample a block-compressed texture stored linearly. Established by
probing the device rather than by inference -- smoketest mode 5 walks a
(format x texture type x size) matrix and reports what `sceGxmTextureInit*`
accepts:

| texture type | UBC1 / UBC3 | RGBA8888 |
|---|---|---|
| `linear` | **rejected, 0x805B0009, every size** | accepted, every size |
| `swizzled` | power-of-two only (`0x805B0005` otherwise) | power-of-two only |
| `swizzled arbitrary` | accepted at every size tried | accepted |

Two things made this hard to see:

- A rejected `sceGxmTextureInit*` leaves the `SceGxmTexture` zeroed, and a
  zeroed texture **samples as transparent black rather than faulting**. The
  driver discarded the return code, so the only symptom was a black quad.
- The block data itself must be swizzled too, not merely the texture type.

`gxm_swizzle.c` implements the layout: elements are 4x4 blocks for a compressed
format; the tile side is the next power of two at or above the shorter side of
the block grid; elements are Morton-ordered within a tile (x on odd bits, y on
even); tiles run linearly along the longer axis. `swizzletest` cross-checks
every element of 13 grid shapes against the mask-increment formulation used by
the homebrew GL driver, which is derived differently, and checks that no offset
escapes the allocation.

**The swizzled form is padded, so it is bigger than the linear one.** For
Celeste's 1065 atlases: 207MB linear, 385MB swizzled (86% over; a near-square
non-power-of-two atlas such as 2136x1224 costs 3.2x). The packaged data is
therefore kept linear on disk and swizzled on upload, so only textures resident
in VRAM pay for the padding -- and the always-resident giants, Gameplay0 and
Gui0 at 4096x4096, are powers of two and pay nothing.

Sizing an allocation with the linear formula and then swizzling into it writes
past the end, so `TextureLevelSize` returns the *stored* size and a separate
`TextureLevelLinearSize` validates caller buffer lengths.

Verified on hardware: the DXT5 test texel reads back `rgb(66, 195, 33)` against
a nominal `rgb(64, 192, 32)`, the difference being 5:6:5 endpoint quantisation
(64 -> 8/31 -> 66, 192 -> 48/63 -> 195, 32 -> 4/31 -> 33).

## Render targets: fixed, but resting on one unexplained line

Rendering into a texture-backed target stored nothing at all -- no colour, no
depth, no stencil -- while every GXM call returned success and the scene accepted
its draws. It works now, verified on hardware: a 320x180 target cleared to
(0, 0, 0.35) and drawn into with a DXT5 texture reads back `FF590000` at the
corner (0.35 x 255 = 89 = 0x59) and `FF21C342` at the centre (rgb(66, 195, 33),
the UBC3 green), then composites to the screen with all three colours present.

### What actually fixed it

The target's depth and stencil planes must be primed with the byte patterns
`0xAA` and `0x55`. Writing far depth (1.0f) and zero stencil instead -- same byte
range, same call site, nothing else changed -- makes every scene on that target
store nothing. Confirmed by flipping those two lines back and forth on hardware,
three runs each way, fully deterministic.

The dependency is real; the *mechanism* is not established. The plausible one is
GXM's per-tile store elision: a colour-only clear leaves depth/stencil force-load
ENABLED, and with in-range depth that nothing subsequently writes, a tile may be
judged unchanged and its store skipped, taking the colour store with it.
Out-of-range values (0xAA read as a float is about -3e-13) would defeat that.
Until that is confirmed, the comment in `GXM_INTERNAL_EnsureTargetDepth` warns
against tidying those two lines away.

### What did NOT fix it, despite appearances

Mid-investigation this looked conclusively like CPU cache coherency: moving
render targets to uncached memory made them work, and skipping the CPU-side
zeroing of the allocation made them work in CDRAM too. **Both were coincidences
of timing, not causes.** Uncached memory fails just as surely when the
depth/stencil patterns are wrong, and cached CDRAM works when they are right.
Anything that appeared to fix this by changing *where* the memory came from was a
false signal.

### The instruments that made it findable

- **Stamp the destination from the CPU before the GPU touches it.** "The target
  is all zeroes" is ambiguous, because a fresh allocation is zeroes too. A
  recognisable pattern separates "the GPU never wrote this" from "it wrote
  black".
- **Pair every probe with a control.** An empty scene stores nothing *on the
  backbuffer either*, so "depth unchanged" only means "no fragments were
  rasterised" once the same test runs against a path known to work. Watching the
  backbuffer's depth plane during a frame that visibly renders (`0xAAAAAAAA` ->
  `0xBF800000`) is what validated depth as a detector at all.

Ruled out by experiment, so as not to be re-tested: the fragment sync object, the
viewport, the `SceGxmRenderTarget` object itself (the backbuffer's works no
better), the fragment program, the clear quad's uniform reservation,
`sceGxmDraw`/`sceGxmEndScene` return codes, deferred submission, and a per-frame
`sceGxmFinish` before present.

**Two entries have since been struck off that list**, and they are a warning about
how an elimination list ages. "Non-tile-aligned height" and "surface size and
stride" were ruled out here because a 960x544 target failed identically to a
320x180 one — true, and it hid a second, independent bug in the same area: both of
those targets were overrunning their allocations, and a target whose *width* was
not a tile multiple could not work at all. See "A render target's allocation must
cover whole tiles" below. "The memory pool" was also listed, on evidence that has
since been re-measured — see `GXM_RENDER_TARGET_POOL`.

An elimination is only as good as the failure it was tested against. These were
tested against "the target stores nothing", which the padding bug also produced.

Fixed along the way, genuinely separate bugs: a target that was cleared and then
never drawn to dropped its clear silently (Celeste does that), and
`ResolveTarget` now waits for the target to be written before it is sampled.

## A render target's allocation must cover whole tiles (fixed)

A render target is written a tile at a time, and the surface's last tile column
and row are stored in full even when the image does not fill them. An allocation
sized from the image is therefore too small, and GXM writes past the end of it.

Celeste's HUD is where this showed: `HiresRenderer` draws every menu, every piece
of UI text and the title screen into a **1922x1082** target and then composites
that to the screen (`Celeste.HudTarget`, created because the window is smaller
than 1920x1080). None of it appeared. The mountain, the snow and the auto-saving
notice did, so 2D drawing, hires text and the composite path were all provably
working -- but everything routed through *that* target was missing.

The emulator named the bug precisely once the target was exercised on its own, in
a smoke-test mode built to mimic Celeste's structure (`MODE_RT_HIRES`, mode 8):

```
|C| [signal_handler]: Unhandled access to 0x70723F0000
```

`0x71c00000` was the target's base and `1922 * 1082 * 4 = 0x7EF7D0`, so the access
was at the first page past the image -- the tile store, running off the end.

Padding the allocation to whole tiles in **both** dimensions fixes it, and the
title screen renders: logo, reflection, version text, confirm prompt. Padding only
the height was tried first and came back black, which is consistent with the other
evidence: every render target that has ever worked here is a multiple of the tile
width (320, 480, 960, and the 960x544 backbuffer), and 1922 -- the one that never
did -- is not. So the padded width is also the surface stride passed to
`sceGxmColorSurfaceInit`.

Two things follow from this that are easy to miss:

- **The 320x180 and 960x540 targets were overrunning too**, by 15KB and 8KB. They
  landed inside neighbouring allocations rather than unmapped memory, which is
  worse than a fault: it corrupts whatever is there and surfaces later as
  something else's bug. On hardware, with a different allocation layout, that is
  exactly the kind of difference that turns "works on the emulator" into "hangs
  on the console".
- **A padded pitch makes the sampling texture a linear *strided* one**, and GXM
  rejects `sceGxmTextureSetMinFilter`/`SetMipFilter` on those
  (`SCE_GXM_ERROR_UNSUPPORTED`, which Vita3K reports). So a target whose width is
  not a multiple of 32 is point-sampled when composited -- visible on Celeste's
  HUD, which is scaled 1922 -> 960. Aliasing rather than absence; if it matters
  later, the fix is a filtered blit of our own rather than an unpadded stride.

This also means the `0xAA`/`0x55` depth priming above is worth re-testing on
hardware now: it was found with a 320x180 target that was silently overrunning its
colour allocation, so the two findings were entangled. Do not remove the priming
on the strength of that argument alone -- re-test it.

## What the port actually uses, measured

The whole content pipeline exists because of a memory ceiling, and until now
nothing measured how close to it the port runs. The driver now reports its
allocation totals and high-water marks once per traced frame:

```
GXM: memory f3000  LPDDR 177360K (peak 177616K)  LPDDR-uncached 42292K (peak 42292K)  CDRAM 6144K (peak 6144K)
```

In a level (Prologue, everything loaded):

| Pool | Holds | Peak |
| --- | --- | --- |
| LPDDR cached | textures — the CVTX atlases, vertex and index buffers | **177.6 MB** |
| LPDDR uncached | render targets (17 of them in a level) | **42.3 MB** |
| CDRAM | the three display buffers | **6 MB** of 128 MB |

So roughly **220 MB of GPU-mapped main RAM**, against the ~330 MB a normal Vita
app gets — leaving on the order of 100 MB for Mono's managed heap (24 MB at
startup), the JIT slabs, the BCL images, newlib's heap, SDL and the streamed FMOD
banks. Tight but not marginal, and now a number rather than a hope.

Allocation sizes are decided by the same code paths on the emulator as on a
console, so these figures transfer even though the run did not happen on
hardware.

They are also flat, and this is now measured over a full session rather than
inferred from a short one. A five-minute run of `scripts/autoinput/prologue-soak.txt`
-- 145 scripted presses, the last at t=303s, so the character is walking and
jumping throughout -- covering frames 600 to 21600 in 36 samples:

```
GXM: memory f600    LPDDR 177040K (peak 177616K)  LPDDR-uncached 34624K  CDRAM 6144K
GXM: memory f21600  LPDDR 177360K (peak 177616K)  LPDDR-uncached 42292K  CDRAM 6144K
```

Across all 36 samples there are exactly **two** distinct readings per pool: one
before the level's render targets exist and one after. Nothing grows per frame,
which is the leak shape that would be invisible on a desktop and fatal here. The
run held 61 FPS at t=300s and produced no driver error, no managed exception and no
guest memory fault.

Getting this measurement took two corrections worth remembering, because both made
an earlier version of this claim false:

* The soak script is 145 presses and the input parser silently held only 64, so
  every soak measured before that fix had **no input after t=141s** -- its later
  samples describe an idle level, not an active one. The parser now warns when it
  truncates.
* The first full-length attempt was killed at about 165 seconds by the
  cooperative-suspend race (`docs/mono-port.md`, weakness 0) -- the same run that
  attributed that race to Celeste's `FILE_LOADING` thread. The run above is the
  retry, and a third five-minute run has since completed clean too, so the race
  costs roughly one attempt in a few rather than making the measurement hard to
  obtain.

The obvious use for that headroom is CDRAM: 122 MB of it sits idle while render
targets take 42 MB out of the contended pool. That was measured both ways —
`GXM_RENDER_TARGET_POOL` selects it in one line:

| Render targets in | GPU-mapped main RAM | CDRAM |
| --- | --- | --- |
| main RAM (default) | 220 MB | 6 MB |
| CDRAM | 192 MB | 35 MB |

Both configurations reached gameplay and ran a full session; the frames are
indistinguishable. Main RAM stays the default for the reasons at that macro — the
256KB allocation grain against a level's seventeen targets, and that *where* a
surface lives is precisely the kind of choice an emulator is least likely to model
faithfully.

One caution learned the hard way while measuring this: a run that stops producing
screenshots has not necessarily stopped. `screencapture -l` against a stale
window id writes no file and does not return promptly, and Vita3K recreates its
window when the game starts — which is how a run that was still presenting frames
at frame 8400 got written up here as having died. `scripts/vita3k-shots.py` now
re-resolves the window before concluding anything.

## Reading the frame: what each instrument can and cannot see

Three ways to look at a frame, and they disagree in ways that have already cost
several runs of wrong conclusions.

**The driver's own capture** (`ux0:data/Celeste/frame.bmp`, requested by writing a
frame number into `capture.txt`) reads the display buffer with the CPU after
`sceGxmFinish`. On hardware that is ground truth: the display controller scans
that same memory out, so what is in it is what the panel shows. **Under Vita3K it
is always black.** The emulator renders into a host texture and presents that; it
never writes the result back into guest memory. A CPU blit *into* the display
buffer is invisible there for the same reason, and so is a `sceGxmTransferCopy`
into it. Both were tried, both left the emulator's window unchanged, and the
pixels were provably in guest memory afterwards.

So: a black `frame.bmp` under the emulator says nothing at all. This document
previously concluded from one that the game was not rendering. It was.

**A screenshot of the emulator's window** is the honest instrument when the
hardware is not available. `scripts/vita3k-shots.py` finds the window through
CoreGraphics (no accessibility permission needed), captures only that window, and
prints per-shot statistics -- mean luma, fraction of pure white, fraction of the
loading overlay's own grey -- so the interesting frames can be picked out of a
burst without looking at every one. `scripts/vita3k-test.sh` deploys, launches
and photographs in one go.

**Draw counts** (`GXM: ending backbuffer scene with N draws`, sampled every two
seconds after the first few frames) say that geometry was submitted. They say
nothing about whether it landed, and nothing about whether the *game* decided to
draw the thing you are looking for. For that last question there is now a managed
probe -- see `src/contenthook/StateProbe.cs`, which prints the current scene, the
Overworld's current menu and the HUD's screen matrix into the same log.

## Anything drawn into the presented frame must go through the GPU

The loading overlay learned this the hard way and it is worth stating as a rule:
under the emulator, the only way to put pixels on screen is to draw them.

`cv_loadscreen_emit` therefore hands the driver a list of solid rectangles rather
than drawing pixels itself, and `GXM_INTERNAL_DrawLoadOverlay` draws them with
the clear shader -- one draw per colour, three colours, no new shader and no
texture. The rectangles are ordered so that painting all of one colour before the
next still produces the right picture (the progress bar's frame is four edges
rather than a filled rectangle with a hole punched in it, because the hole would
have to be painted after the frame).

Two details that are easy to get wrong:

- The overlay is drawn into the frame's **own** scene, before `EndScene`, not a
  scene of its own -- see "One scene per display buffer per frame".
- Its vertices are rewritten every frame while up to `GXM_DISPLAY_MAX_PENDING`
  earlier frames are still in flight, so there is one slice per display buffer,
  indexed by `backBufferIndex`. That borrows the display buffers' own
  synchronisation: beginning a scene on buffer *i* already waits for that
  buffer's previous scene. The same reasoning applies to any per-frame geometry
  the driver generates itself.

