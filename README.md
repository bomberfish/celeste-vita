# celeste-vita

Celeste 1.4.0.0 on the PlayStation Vita, built entirely against the open
homebrew toolchain (vitasdk) — no leaked SDK.

It runs the game's own managed assemblies on a Mono runtime ported to the
console, under a new FNA3D graphics driver written directly against sceGxm.

**This repository contains no game code and no game assets.** You supply
Celeste, and the Vita FMOD module, from your own copies. First-run setup
converts the original assets on the Vita; the original files are kept.

## Status

The game loads, saves, and is playable on retail hardware. Frame rate varies
widely by room:

| Where | Measured |
|---|---|
| Menus | 51–58 fps |
| Forsaken City (City Crossing, stationary) | 59.8–59.9 fps |
| Celestial Resort (`09-b`, Huge Mess) | ~21–24 fps |
| Mirror Temple (post-mirror `d-05`) | ~51 fps |
| Reflection boss fight | ~22 fps |
| Summit (`d-11`) | ~24 fps |
| Farewell final room (`j-16`) | ~5–6 fps — **unplayable** |

All figures are with Balanced effects, VSync, and bloom/lighting at 50% render
scale. Conditions and methodology are in the dated reports under [`docs/`](docs/),
for example the [City](docs/perf-2026-09-16-city-60.md),
[Resort](docs/perf-2026-09-17-resort.md) and
[Reflection](docs/perf-reflection-boss-2026-09-24.md) follow-ups.

### Known issues

- **Farewell's final room is unplayable**, and dense rooms elsewhere fall short of 30 fps.
- **Use Save & Quit before closing the app.** Saving on a LiveArea force-close is not verified.
- If a save ever looks lost, check `ux0:data/Celeste/Backups/` first: Celeste
  writes a verified backup before replacing the live file.
- Interface layers render at panel resolution (`hires-half.txt`), which is
  required for levels to fit in memory.
- The ending vignettes and credits art are stubbed (`defer-ending-art.txt`) to
  save ~24 MiB of texture memory, so those scenes render incorrectly.
- The original-bank [Venezia audio runtime](docs/venezia-integration.md) is an
  opt-in beta; the default build uses converted banks.

[`docs/development-history.md`](docs/development-history.md) has the full
development log, and [`docs/mono-port.md`](docs/mono-port.md) the runtime's
known weaknesses.

## Installing

You need:

- A Vita running homebrew (HENkaku/Ensō) with VitaShell.
- An unmodified **Celeste 1.4.0.0** desktop installation (not Everest-patched).
- The decrypted **release** Vita FMOD Studio 1.10.19 module
  (`libfmodstudio.suprx`) from your own copy of a game that ships it.
- About **4 GiB** of free space on `ux0:`.

Then:

1. Install `celeste-vita.vpk` (title ID `CELE00001`).
2. Copy the FMOD module to `ux0:data/Celeste/fmod/libfmodstudio.suprx`.
3. Copy `Celeste.exe`, `FNA.dll`, `gamecontrollerdb.txt` and the complete
   `Content/` folder from your installation into `ux0:data/Celeste/source/`.
   On macOS these are in `Celeste.app/Contents/Resources/`.
4. Keep the Vita on power and launch Celeste. Setup converts textures and audio,
   verifies them, and then starts the game.

Press **Triangle** to pause setup; it resumes where it left off. Hold **R** at
launch to recheck prepared files. Existing saves and settings are preserved.
[On-device setup](docs/on-device-setup.md) covers the exact file layout,
storage requirements and recovery steps.

## Runtime switches

The console has no shell, so optional behaviour is controlled by files in
`ux0:data/Celeste/`. Setup creates the recommended set; delete a file to disable
it. No rebuild is needed. The in-game **VITA GRAPHICS** menu covers the common
settings, including **Detail** (water distortion).

| File | Effect |
|---|---|
| `hires-half.txt` | **Required.** Renders interface targets at 960x544 instead of 1922x1082. Without it, entering a level runs out of memory. |
| `defer-ending-art.txt` | **Required.** Stubs ending and credits art to save ~24 MiB; those scenes render incorrectly. |
| `resolve-order.txt`, `camera-edges.txt`, `flag-fast.txt`, `boss-starfield-math.txt`, `rider-list.txt`, `update-lists.txt`, `blackhole-mesh.txt`, `clutter-cull.txt`, `clutter-contact.txt`, `component-idle.txt`, `render-lists.txt`, `fmod-log-limit.txt`, `dialogue-voice.txt` | Performance changes that preserve game behaviour. Enabled by setup. |
| `shader-opt.txt` | `precision` selects optimized fragment-shader precision (City Crossing 39.1 → 48.0 fps). |
| `pathfinder-grid.txt` | `native` enables the native Seeker pathfinder; empty uses managed improvements only. |
| `water-mesh.txt`, `tentacle-math.txt`, `tentacle-mesh.txt` | Cheaper water and tentacle geometry with identical output. |
| `cut-effects.txt` | Comma-separated `bloom`, `displacement`, `lighting` passes to skip. `lighting` is visibly wrong in dark levels. |
| `atomic-copy.txt` | Replace save files atomically instead of truncating first. Untested on hardware; falls back to the original behaviour on failure. |
| `capture.txt` | Contains a frame number; that frame is written to `frame.bmp`. |

Debugging switches (tracing, fault injection, input replay, GC verification)
are listed in [`docs/development-history.md`](docs/development-history.md#runtime-switches)
and [`docs/mono-port.md`](docs/mono-port.md).

## Building

Needs [vitasdk](https://vitasdk.org) with `VITASDK` set, CMake, Ninja, Python 3,
and a C# compiler (`mcs` or `csc`).

```sh
./scripts/build.sh
```

This fetches the pinned dependencies (FNA3D `dba98a7`, MojoShader `c9037d9`,
Mono 6.12.0.199 — the versions Celeste 1.4.0.0's FNA build expects), runs the
host-side tests, and builds `build/src/launcher/celeste-vita.vpk`.

For development, `scripts/vita3k-test.sh` runs a build under the Vita3K emulator,
and `scripts/devloop.sh --ip <addr>` deploys to a console over Wi-Fi (needs
vitacompanion). Read [`docs/emulator-vs-hardware.md`](docs/emulator-vs-hardware.md)
before trusting any emulator measurement. `scripts/autoinput/` holds the scripted
gameplay tests; [`docs/autonomous-testing.md`](docs/autonomous-testing.md)
describes them.

## Repository layout

| Path | What it is |
| --- | --- |
| `src/fna3d_gxm/` | FNA3D's device vtable implemented on sceGxm. See [`docs/graphics-gxm.md`](docs/graphics-gxm.md). |
| `src/monovita/` | Mono 6.12 brought up on the Vita: mmap, code manager, threads, the static P/Invoke table. See [`docs/mono-port.md`](docs/mono-port.md). |
| `src/launcher/` | The app: logging, runtime startup, lifecycle. |
| `src/contenthook/` | Managed code loaded into the game for block-compressed textures and the performance switches above. |
| `src/assetprep/` | On-device first-run setup: texture and audio conversion, verification, resumable checkpoints. |
| `src/fmodvita/` | An earlier FMOD reimplementation on sceAudioOut, superseded by the native module. See [`docs/fmod-abi.md`](docs/fmod-abi.md). |
| `src/venezia-vorbis/` | The opt-in original-bank audio runtime on the media coprocessor. |
| `src/smoketest/` | A standalone graphics test for isolating GPU behaviour without the game. |
| `patches/mono/` | Every change to Mono, as numbered patches with the reasoning in each header. |
| `tools/` | Desktop asset tooling (`package.py`, `atlasconv/`), FMOD bank tools and hardware probes. |
| `scripts/` | Build, deploy, emulator and on-device test harnesses. |

## Licensing and scope

Celeste, FNA and FMOD are not part of this repository: no game binary, asset,
or proprietary runtime is redistributed here, and the only code with a path to
your installation reads it without modifying it. Vendored and fetched
third-party code (Mono, FNA3D, MojoShader, Tremor, libogg, LAME, tinyxml2)
remains under its own license.
