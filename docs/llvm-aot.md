# LLVM AOT for the game's own code

Every earlier performance pass on this port optimised one room's hot spots for
Mono's ARM32 JIT. This change replaces that JIT, for Celeste.exe and FNA.dll,
with Mono's LLVM backend compiled ahead of time on a PC. It speeds up every room
at once because the problem was the code generator, not any particular room.

## Why the JIT was the bottleneck

An on-device microbenchmark (`microbench.txt`, `src/contenthook/Microbench.cs`,
`src/monovita/vita_microbench.c`) times common managed constructs against the
same arithmetic compiled by GCC, in one launch, on the same clocks. Disassembling
the JIT's output for those kernels and for real game methods (`jitdump.txt`,
`tools/jitdump-disasm.py`) shows why the numbers are what they are:

* **No float register allocation across basic blocks.** `mono_arch_get_global_int_regs`
  is the only global allocator on ARM; every float local lives on the stack and is
  reloaded/stored around every branch. A `for` loop adding a constant to a float
  is 15 instructions with three memory operations, against GCC's four.
* **Constants reloaded every iteration** (`movw/movt/vldr` inside the loop).
* **Every struct copied, field by field, at every call layer.** `Image.Render ->
  MTexture.Draw -> SpriteBatch.Draw` copies each `Vector2`/`Color`/`Rectangle`
  two or three times per layer. `v = v + w * 0.5f` on a two-float struct costs
  ~112 cycles.
* **No math intrinsics.** `mono_arch_emit_inst_for_method` on ARM was an empty
  `/* FIXME */`; `Math.Abs`/`Sqrt`/`Floor`/`Round` were full icall transitions.
* **Thread-local storage through `pthread_getspecific`**, which vitasdk implements
  as a linked-list walk behind several calls: **402 ns per read**, paid on every
  icall wrapper, allocation and GC-safe transition.

LLVM removes the first three outright: the same kernels compile to register-only
loops, and the struct kernel is fully scalarised (the `w * 0.5f` is constant-folded).

## Runtime fixes that stay useful under AOT

* **Fast TLS** (`ext/mono/mono/utils/mono-tls.h`, `mono-tls.c`, `mini-arm.c`):
  every Vita thread has 256 kernel TLS slots at `TPIDRURO - 0x800 + 4k`
  (verified on hardware for the main thread and a fresh pthread). Mono's keys use
  slots 0xC0..0xDF, so a read is `mrc` + `ldr`; the JIT inlines it. Keys with
  destructors keep a pthread key written in step so thread-exit cleanup still runs.
* **Math intrinsics on ARM** (`mini-arm.c`): `Math.Abs`/`Sqrt` become VFP
  instructions; `Floor`/`Ceiling`/`Round`, trig, `Exp`/`Log`/`Pow`/`Atan2` become
  direct calls without the icall wrapper. Floor/Ceiling/Round use exact 2^52
  rounding, checked bit-for-bit against libm and Mono's original `Round` over
  60 million inputs (`tools/tests/vita_math_exact.c`). The one difference is
  0.49999999999999994, where Mono's original returned 1 and IEEE/.NET give 0.

## How the AOT path works

1. **LLVM** — Mono's own LLVM 6 fork (`ext/mono/external/llvm-project`), built for
   the host. One source fix: `lib/Support/Regex.cpp` includes `regex_impl.h` after
   the C++ headers (its `_REGEX_H_` guard collides with newer SDKs).
2. **Cross compiler** — `scripts/build-mono-cross.sh` builds a host `mono-sgen`
   targeting ARMv7 hard-float with cooperative suspend. Struct layouts come from
   `offsets-tool.py --abi=armv7-vita-eabihf` run against the Vita runtime build;
   `work/llvm-aot/check-offsets.sh` compiles every generated offset as a
   `_Static_assert` with the Vita GCC. `llc` gets `-mcpu=cortex-a9 -mattr=+vfp3,+neon`.
3. **Images** — `scripts/build-aot.sh <ip>` fetches the player's Celeste.exe and
   FNA.dll from the console, compiles them, combines Mono's tables and LLVM's
   methods with `ld -r`, and installs `ux0:data/Celeste/aot/<Assembly>.o`.
   Nothing derived from the game is in the VPK.
4. **Loader** — `src/monovita/vita_aot_loader.c` links each object into a
   dedicated VM-domain block (executable *and* writable), resolves the handful of
   libm/libgcc symbols through veneers, and calls `mono_aot_register_module`
   before the assembly loads. Mono verifies the assembly GUID itself.
   `tools/tests/aot-loader/run.sh` links the same object with GNU ld at the same
   address and compares every byte: 218,859 relocations in Celeste and 35,224 in
   FNA, zero differing words.
5. **Hooks** — the port's detours patch method entry points. Every detour site
   calls `vita_jit_no_inline`, which now logs `aot-hooked: <assembly> <token>`.
   `src/contenthook/aot-hooked.txt` is that list; the AOT compiler
   (`vita-hooked=` option) leaves those methods to the JIT and marks them
   NoInlining, so no AOT caller embeds an original body and every detour lands
   on JIT code exactly as before. Each detour site also refuses a target inside
   an AOT image, so a hook added later without rebuilding the images is skipped
   rather than half-applied.

`no-aot.txt` disables loading on the same binary for A/B measurement.

## Compiled hooks

The runtime-generated hooks (`src/contenthook`, DynamicMethods built from the
game's IL at startup) can never be AOT-compiled, so the hottest of them ran as
weak ARM32 JIT code: the scaled `SpriteBatch.Draw` replacement alone was 17% of
all samples in Summit g-01. `src/fasthook` holds hooks written as ordinary C#
instead, in an assembly named `CelesteVitaFast`:

* It is compiled against **publicized** copies of the player's FNA.dll and
  Celeste.exe (`tools/publicize`, Mono.Cecil: every type, method and field made
  public), so it can name private members such as `SpriteBatch.vertexInfo` or
  `CrystalStaticSpinner.Border.drawing`. The copies are only read by the C#
  compiler and never deployed; at run time the real assemblies are used.
* The runtime skips member access checks for that one assembly
  (`method-to-ir.c`, `dont_verify` for image `CelesteVitaFast`), in both the
  device runtime and the cross compiler.
* `scripts/build-aot.sh` builds it next to the game images (it depends on the
  same game files) and LLVM-compiles it; `CelesteVitaFast.dll` and `.o` are
  installed in `ux0:data/Celeste/aot/`. Nothing derived from the game is in the
  VPK.
* The existing installers stay in charge. A factory in `CelesteVitaContent`
  guards the game method by IL hash, returns the compiled method as the
  replacement, and runs on-device reference checks that compare queued vertices
  bit for bit with the game's own path, before and after the detour. With
  `compiled-hooks.txt` absent (or the assembly missing) everything falls back to
  the generated hooks.

Hooks so far: both scaled `SpriteBatch.Draw` overloads (exact FNA arithmetic,
deferred-mode vertices written in place), `Monocle.Image.Render` (straight to
the compiled Draw), and the crystal spinner outline (`Border.Render`, four
black offset copies per image without mutating the Image).
`tools/tests/fasthook/run.sh` runs the same checks on the desktop against the
player's assemblies.

## Two integration bugs worth knowing about

* **GOT writes into the VM domain stall the game.** The first loader put the whole
  image -- code *and* `.data`/`.bss` -- in one VM-domain block. Mono fills an AOT
  image's GOT lazily, from whichever thread first calls through a slot, and a
  store into the VM domain from a thread that does not currently hold it blocks
  that thread. Loading then froze behind the code-write lock (the watchdog's
  deliberate fault showed a `pthread` parked on a GOT store in `init_method`).
  Writable sections now live on the heap; only code and read-only data are in the
  executable block.
* **Reading the image through `malloc` broke texture loading.** The loader first
  read each 10 MiB object file into newlib's fixed 24 MiB heap. Freed or not, the
  fragmentation was enough that the 8-16 MiB `AllocHGlobal` for the Gameplay and
  Gui atlas payloads failed, `CvtxImage.TryLoadFromPak` returned null, and the
  game fell back to a `.data` file that is never staged -- showing up later as a
  null `Draw.Pixel` texture. Image files are now read into a dedicated kernel
  memblock that is freed whole.
