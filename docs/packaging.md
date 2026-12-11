# Packaging: turning your own Celeste install into a Vita data set

**For the current end-user workflow, see [on-device setup](on-device-setup.md).**
The VPK can now convert original textures and audio on the Vita without desktop
conversion dependencies. This document retains the optional desktop packager,
file-format specifications and earlier software-audio history. Its references
to a required Vorbis sidecar apply to that earlier backend; native FMOD setup
does not need one.

celeste-vita contains **no game code and no game assets**. It is an engine
port: a Mono runtime, an FNA3D backend for the Vita's GXM, and audio/input
glue. To play, you point `tools/package.py` at a copy of Celeste that you
already own; it reads your files, converts the textures into a format the
Vita's GPU can sample directly, and stages the result for the memory card.

Nothing is ever written back into your install. The packager opens your game
files read-only and refuses to run if `--out` points inside the install
directory.

---

## 1. Requirements

On the PC that does the packaging:

| Need | Why | Notes |
|---|---|---|
| Python 3.6+ | `tools/package.py` | Standard library only — no pip installs, no Mono |
| A host C compiler (`cc`/`gcc`/`clang`) | builds `tools/atlasconv` | Or pass `--atlasconv` with a prebuilt binary |
| ~1.0 GB free disk | the staged output | 866 MiB with atlases transcoded, 1.1 GB with `--skip-atlas` |
| A legally-owned Celeste **1.4.0.0** for desktop | the game itself | Steam, GOG and itch builds all have the same file layout |
| vitasdk (`vita-pack-vpk`, `vita-mksfoex`) | only for `--vpk` | Expected at `/usr/local/vitasdk` |

On the Vita: ~900 MB free on `ux0:` and a way to install a homebrew VPK
(VitaShell).

### What is taken from your install

| File | Size | Treatment |
|---|---|---|
| `Celeste.exe` | 2.5 MB | copied byte-for-byte |
| `FNA.dll` | 756 KB | copied byte-for-byte |
| `gamecontrollerdb.txt` | 108 KB | copied byte-for-byte |
| `Content/Graphics/**/*.data` | 449 MB | **transcoded** to `.cvtx` (207 MB) |
| `Content/FMOD/Desktop/*.bank` | 635 MB | copied byte-for-byte; the Vita audio layer streams them |
| `Content/FMOD/Desktop/fmod_vorbis_setup.bin` | 114 KB | **generated** from the FMOD library in your install — not copied, and not shippable; see below |
| everything else under `Content/` | 24 MB | copied byte-for-byte (maps, dialog, shaders, `.meta`, `.obj`, fonts) |

### `fmod_vorbis_setup.bin` — the one generated file, and audio depends on it

FSB5 Vorbis streams are headerless. A sample's metadata names, by CRC, which of
FMOD's built-in setup packets its encoder used, and the packet itself lives inside
the FMOD shared library rather than in the bank. So the banks alone cannot be
decoded: every playback attempt returns `FMOD_ERR_FORMAT` and the game runs
perfectly, silently, with no error the player would notice.

`tools/package.py` therefore extracts those packets from the FMOD library in your
own install and writes them beside the banks (32 packets, about 114 KB). They are
FMOD's data, not this project's, so they are generated locally and never
redistributed — the same rule the atlases follow. If no FMOD library can be found
the packager says so and continues, and the resulting data set plays without sound.

Two consequences worth knowing. **A data set assembled by hand, by copying files
according to the table above, will be silent** unless this file is generated too —
it is the only entry that is not a copy or a transcode. And a data set built for
one install works on another only if both have the same FMOD build, since the CRCs
have to match what the banks were encoded against.

### What is deliberately **not** taken

The 88 remaining files at the top level of a Steam+Everest install are all
skipped, and the packager says so in its summary:

* **the Mono BCL** — `mscorlib.dll`, `System*.dll`, `Mono.Posix.dll`,
  `Mono.Security.dll`, `monoconfig`, `monomachineconfig`. The port ships its
  own class library built for the runtime it embeds; mixing a desktop BCL with
  it would not work.
* **Everest and MonoMod** — `Celeste.Mod.mm.dll`, `MonoMod.*`, `Mono.Cecil*`,
  `MiniInstaller*`, `NETCoreifier.dll`, `piton-*`, `everest-lib/`,
  `EverestSplash/`. Mods are out of scope.
* **`Steamworks.NET.dll`** — needs a running Steam client. See the caveat in
  §6.
* **native libraries** — `FNA3D.dll`, SDL2, FMOD, `vulkan/`, `runtimes/`. The
  port builds its own for ARM.
* `Celeste.Content.dll`, `DiscordGameSDK`, `DotNetZip`, `NLua`/`KeraLua`,
  `Newtonsoft.Json`, `YamlDotNet`, `Jdenticon` — Everest dependencies.

`Content/` is otherwise copied *whole*, including the `.export` files that
duplicate `Dialog/*.txt` and `Overworld/*.obj`. They are not redundant: the
game prefers them (`Dialog.cs` calls `Language.FromExport` when
`<name>.txt.export` exists, and `ObjModel.cs` likewise), so dropping them
would change what the game loads.

---

## 2. Running it

```sh
# autodetect the install, stage into dist/vita/
python3 tools/package.py

# explicit source and destination
python3 tools/package.py \
    --celeste-dir "$HOME/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources" \
    --out /Volumes/VITA/staging

# see what it would do, touch nothing
python3 tools/package.py --dry-run
```

Autodetection covers the default Steam directory for macOS, Windows and Linux
(including Flatpak and Snap layouts), every extra library listed in
`libraryfolders.vdf`, and the common GOG/itch locations. On macOS it descends
into `Celeste.app/Contents/Resources` for you.

Useful options:

| Option | Effect |
|---|---|
| `--skip-atlas` | copy `.data` verbatim instead of transcoding. Fast full pass for testing the rest of the pipeline; see §5 for why the result is not directly usable |
| `--keep-data` | write `.cvtx` **and** keep the original `.data` next to it |
| `-j N` | parallel workers (default `min(cpus, 8)`; each can use ~90 MiB of RAM) |
| `--hq` | slower block search. Measured gain on `Gameplay0`: +0.08 dB PSNR. Not worth it |
| `--mips` | generate box-filtered mip chains. Celeste never samples mips; only of interest for the Mountain model textures |
| `--verify-sample N` | round-trip the N largest atlases and print the measured error (default 3) |
| `--no-check` | skip the `cvtxcheck` validation pass over the staged containers |
| `--force` | redo work whose output already looks current |
| `--vpk` | also wrap a prebuilt `build/eboot.bin` into a `.vpk` |
| `--allow-patched` | package a Celeste.exe Everest has rewritten. It will not run; development only |

Runs are resumable and idempotent, and the freshness test is deliberately
different for the two kinds of job, because only one of them has a predictable
output size:

* a **copied** file is reused when the staged copy is exactly `src_size` bytes
  and not older than the source;
* a **transcoded** atlas has no output size that can be known without
  re-encoding, so instead the existing `.cvtx` is asked whether it is *whole*:
  magic `CVTX`, `version == 1`, `header_size == 64`, `data_offset == 64`, and
  `st_size == data_offset + data_size`. A truncated or half-written container
  fails that and is redone. (This is stricter than it sounds necessary to be:
  `atlasconv` writes `<out>.tmp` and renames, so a partial file should never
  exist. The check is there for the case where it does anyway — an interrupted
  copy of the staging tree, a full disk, a bad card.)

Because an mtime cannot show that the *encoder settings* changed, the atlasconv
option string and the binary's mtime are recorded in `<out>/.atlasconv-stamp`
(beside the staged `Celeste/`, so it never reaches the memory card); flipping
`--hq` or `--mips`, or rebuilding atlasconv, re-transcodes everything. The stamp
is only written when every atlas succeeded, so a run with a failure re-tries
from scratch rather than banking partial work. Files left in the output by an
earlier run with different options are reported as stale — with their total size
and an example — and never deleted for you.

With `--keep-data`, the same `.data` is staged twice (once as `.cvtx`, once
verbatim). Its **input** bytes are counted once, under "transcode"; the verbatim
copy gets its own line in the summary so the output total still adds up.

---

## 3. Install detection

The port runs your **unmodified, .NET Framework** `Celeste.exe` under its own
Mono. Everest changes that file, in one of two ways, so the packager
identifies what it is looking at before copying anything.

It parses the PE and CLI metadata directly (`tools/cliassembly.py`, pure
Python — no Mono needed on your machine) and reads the real `AssemblyRef`
table. A byte search would not do: the string `System.Runtime` occurs in the
`#Strings` heap of a *vanilla* `Celeste.exe` too, verified on the Steam depot
build, so only the reference table settles it.

| Detected | `Celeste.exe` references | Action |
|---|---|---|
| **vanilla** | `mscorlib 4.0.0.0`, `FNA 21.3.5.0`, `System*`, `Steamworks.NET` | package it |
| **Everest legacy** | plus `MonoMod*`, `Celeste.Mod.mm`, `Mono.Cecil`, `YamlDotNet` | use `orig/Celeste.exe` if that backup is unpatched, otherwise refuse |
| **Everest core** | `System.Runtime`, `System.Private.CoreLib`, `netstandard` | use `orig/Celeste.exe` if that backup is unpatched, otherwise **refuse** |

An Everest-core refusal prints the fix rather than a stack trace: restore
`orig/Celeste.exe`, or let Steam do it (Library → Celeste → Properties →
Installed Files → Verify integrity of game files), or point `--celeste-dir` at
a separate clean copy. Nothing is written in that case.

Note that Everest can be *installed as files* without having patched anything —
which is exactly the state of the install this was developed against
(`Celeste.Mod.mm.dll`, `MiniInstaller-*`, `piton-runtime.yaml` all present,
`Celeste.exe` still the vanilla Steam depot build). Detection is driven by what
the assembly actually references, not by which files sit next to it.

`FNA.dll` goes through the same check, with `orig/FNA.dll` as its backup.

### Version checks

| Check | How |
|---|---|
| Celeste is 1.4.0.0 | `Celeste.Celeste::.ctor` contains `Engine.Version = new Version(1, 4, 0, 0)`, which compiles to the CIL bytes `17 1A 16 16 73` (`ldc.i4.1 ldc.i4.4 ldc.i4.0 ldc.i4.0 newobj`). That sequence occurs exactly once in the shipped 1.4.0.0 `Celeste.exe` and changes with any other point release |
| FNA is 21.03.05 | `Celeste.exe`'s `AssemblyRef` says `FNA 21.3.5.0`, and `FNA.dll`'s own `Assembly` row says `21.3.5.0`. FNA3D is pinned to the commit that pairs with it |
| BCL target | `Celeste.exe` references `mscorlib 4.0.0.0` (.NET Framework 4.5) |
| Content completeness | `Maps/9-Core.bin`, `Maps/LostLevels.bin` (chapter 9 / Farewell is 1.4 content), `Graphics/Atlases/Gameplay0.data`, `Gameplay.meta`, `FMOD/Desktop/Master Bank.bank`, `Dialog/english.txt` |

A version mismatch is a loud warning, not a refusal — the port has only been
developed against 1.4.0.0, and you are told so, but you are not stopped.

---

## 4. On-device layout

The packager writes a `Celeste/` directory inside `--out`. Copy that whole
directory to the root of `ux0:data/`, so it ends up as:

```
ux0:data/Celeste/
├── Celeste.exe                       your file, byte for byte
├── FNA.dll                           your file, byte for byte
├── gamecontrollerdb.txt              your file, byte for byte
└── Content/
    ├── Dialog/       …               copied verbatim (incl. *.txt.export)
    ├── Effects/      *.xnb           copied verbatim
    ├── FMOD/Desktop/
    │   ├── *.bank                    copied verbatim, streamed at runtime
    │   └── fmod_vorbis_setup.bin     GENERATED from your FMOD library; without
    │                                 it the game runs silently
    ├── Graphics/
    │   ├── Atlases/
    │   │   ├── Gameplay0.cvtx        transcoded from Gameplay0.data
    │   │   ├── Gameplay.meta         copied verbatim
    │   │   ├── Mountain/*.cvtx
    │   │   └── …                     1065 containers in all
    │   └── *.png, *.xml              copied verbatim
    ├── Maps/         *.bin           copied verbatim
    ├── Monocle/, Overworld/, Tutorials/
    └── …
```

The port then creates these itself, beside `Content/`. None is staged by the
packager and none should be copied from a desktop install:

```
ux0:data/Celeste/
├── Saves/                            save files and settings, written by the game
│                                     through SDL_GetPrefPath (see docs/mono-port.md)
├── shadercache/                       compiled GXM shaders, rebuilt if deleted
├── launcher.log                       the port's own log; the only diagnostic
│                                     channel on a console, and where every
│                                     subsystem reports (see docs/mono-port.md)
├── errorLog.txt                       written by Celeste's own crash handler
└── autoinput.txt, autodie.txt         optional test files; absent in normal use,
                                       see scripts/autoinput/
```

`eboot.bin` and the class library live **inside the VPK**, not here. The VPK is
a few MB; the ~870 MB of your own game data stays on the memory card, which is
also why the packager never puts content into the VPK.

Measured on a Steam macOS install of 1.4.0.0:

```
copied         154 files    659.5 MiB ->  659.5 MiB
transcoded    1065 atlases  448.8 MiB ->  207.2 MiB   (2.17x vs .data,
                                                        1010.2 MiB as raw RGBA)
total out                   866.7 MiB
```

The interesting number is the last one in the middle row: decoded to RGBA8888,
Celeste's atlases are **1010 MiB**. The Vita has about 340 MB of usable system
RAM and 128 MB of CDRAM. Block compression is what makes the game fit at all.

---

## 5. Runtime contract (important, and not yet satisfied)

`Monocle.VirtualTexture::Reload` opens `Content/<path>.data` **itself**, with a
`FileStream`, and runs its own RLE decoder into a static 64 MiB buffer before
handing the bytes to `Texture2D.SetData<byte>`. Since the port runs your
unmodified `Celeste.exe`, that code path still exists on the Vita.

So the staged `.cvtx` files are **not** picked up for free. Something in the
port has to intercept that load. The container is designed for exactly one
shape of hook:

> When managed code asks to open `Content/<name>.data`, look for
> `Content/<name>.cvtx` first. If it exists, skip Monocle's decoder entirely:
> create the `Texture2D` at the container's `width` × `height` and upload the
> payload to GXM as `UBC1_ABGR` / `UBC3_ABGR` / `U8U8U8U8_ABGR` per `format`.

Interception at the Mono/FNA level does not modify anything on disk, so it is
compatible with "runs the user's own unmodified `Celeste.exe`". Until that hook
exists, use `--keep-data` (or `--skip-atlas`) so the `.data` files are on the
card and the stock decoder can run — at the cost of a permanent 64 MiB static
buffer plus a full RGBA `Texture2D` per atlas, which is why this is a stopgap
and not the plan.

**Status: the hook is not implemented.** `package.py` prints this caveat at the
end of every run that transcodes atlases, and a boot with `.cvtx` staged but no
hook fails the moment `GFX.Load()` asks for `Gameplay0.data`.

### Why there is no cheaper way out

The obvious escapes were all costed and rejected:

* **Ship `.data` and let Monocle decode (`--keep-data`).** Its decoder writes
  into a `static readonly byte[0x4000000]` -- a permanent 64 MiB buffer -- and
  produces a `SurfaceFormat.Color` texture per atlas: 1010 MiB across the 1065
  atlases, against roughly 340 MiB of usable RAM. It cannot boot, so this is a
  debugging aid only.
* **Swap the file underneath `File.OpenRead`.** Serving `.cvtx` bytes through
  the same `FileStream` does not help: Monocle's RLE decoder would run over
  block-compressed data and produce garbage. The *decoder* has to be skipped,
  not the file substituted.
* **Compress RGBA to UBC inside the FNA3D driver on upload.** Correct, and it
  would keep the managed side untouched, but it means block-compressing a
  gigabyte of pixels on a Cortex-A9 at load time.
* **Patch `Celeste.exe` ahead of time.** That would mean redistributing
  modified game code, which this port does not do.

### The shape the hook has to take

Replace `Monocle.VirtualTexture::Reload` at runtime, in memory, leaving the
player's files alone:

1. read `this.Path`, and look for `<path without .data>.cvtx`;
2. if absent, fall through to the original method (so a `--keep-data` install
   still works);
3. if present, create the `Texture2D` at the container's logical `width` and
   `height` with `SurfaceFormat.Dxt1`/`Dxt5` to match `format`, upload the block
   payload, and assign `this.Texture` -- never touching the 64 MiB buffer.

The mechanism: a native detour installed from the launcher's own Mono embedding,
with the actual work done in managed code.

* Native side -- resolve `Monocle.VirtualTexture::Reload`, `mono_compile_method`
  it to get its entry point, and overwrite the prologue with a branch to a stub
  of ours. The icache maintenance this needs already exists for the JIT
  (`patches/mono/0008`).
* Managed side -- a small assembly of our own, staged into the VPK exactly the
  way the Steamworks stub already is. The stub calls one static method on it via
  `mono_runtime_invoke`, passing `this`. Creating a `Texture2D` and calling
  `SetData` is a few lines in C#, and unpleasant from native code.

The detour deliberately **never returns to the original method**, which is what
makes it tractable: relocating an overwritten ARM prologue is the fiddly and
fragile part of detouring, and it is only needed if the original has to run.
Instead the managed replacement handles both paths itself -- `.cvtx` when it is
there, and otherwise a straight C# transliteration of the RLE decoder, for which
`tools/atlasconv/refdecode.py` is already an exact, tested oracle. So the
prologue can be clobbered with an unconditional branch and never restored.

This also avoids taking on MonoMod.RuntimeDetour: it would do the job, but it
needs `System.Reflection.Emit` at runtime and has not been exercised on ARM32
Mono 6.12 in this configuration, whereas the pieces above are all things the
port already does.

Two smaller contract notes for whoever writes the loader:

* **`width`/`height` are logical.** `Texture2D.Width`/`Height` must report
  them, because Monocle's `.meta` sprite rectangles are in those coordinates
  and FNA's `SpriteBatch` divides by them to get UVs. For a BC format the
  payload's last block column/row can extend past the logical edge (a
  173-wide image stores 44 blocks = 176 texels); those extra texels are filled
  by clamping the edge pixel and UVs in `[0,1]` never fully reach them. This is
  the same convention as `glCompressedTexImage2D` and D3D11 BC textures, so
  pass `width`/`height` straight through. 288 of the 1065 atlases (35% of all
  pixels) are not multiples of 4, so this case is the common one, not an edge
  case.
* **Blocks are in linear row-major order, and they stay that way.** This
  question is now settled: GXM *does* require a swizzled layout for UBC -- a
  linear one is rejected outright by `sceGxmTextureInit*`
  (`0x805B0009`), and the rejection is silent because the resulting zeroed
  texture samples as transparent black instead of faulting. The reordering is
  done by the driver at upload time (`src/fna3d_gxm/gxm_swizzle.c`), so the
  container keeps the linear layout and gains no layout field.

  Keeping the container linear is deliberate, not incidental. The swizzled form
  is padded out to whole square tiles, which costs 385 MiB across these 1065
  atlases against 207 MiB linear -- and 3.2x for a near-square non-power-of-two
  atlas such as 2136x1224. Swizzling on upload means only the textures actually
  resident in VRAM pay that, and the always-resident giants (Gameplay0 and
  Gui0, both 4096x4096) are powers of two and pay nothing.

---

## 6. Steamworks.NET

`Celeste.exe` references `Steamworks.NET 10.0.0.0`. The desktop
`Steamworks.NET.dll` is not copied — it needs a running Steam client — so the
runtime shipped inside the VPK **must** provide a stub assembly with that
identity, or the CLR will fail to resolve the reference while loading
`Celeste.exe`. The packager warns about this on every run. It is a runtime
concern, not a packaging one, but it is the packager that can see it.

---

## 7. The atlas format

### 7.1 Source: Celeste's `.data`

Celeste's atlases are not PNGs. `Content/Graphics/Atlases/**/*.data` is a
bespoke run-length format. The authority for it is
`Monocle.VirtualTexture::Reload` in your own `Celeste.exe`;
`tools/atlasconv/refdecode.py` carries a transliteration of that method's CIL,
with the disassembly quoted in its docstring.

All integers little-endian:

```
int32  width
int32  height
uint8  hasAlpha            1 = per-pixel alpha present in the stream
                           then records, until width*height*4 bytes of RGBA
                           have been produced:
  uint8 run                pixels this record covers
  if hasAlpha:
    uint8 a
    if a != 0:  uint8 b, uint8 g, uint8 r     -> 5-byte record
    else:       pixel is (0,0,0,0)            -> 2-byte record
  else:
    uint8 b, uint8 g, uint8 r                 -> 4-byte record, a = 255
```

Points that matter and are easy to get wrong:

* the colour triple is stored **B, G, R**; the destination is RGBA8888
  (`SurfaceFormat.Color`), so `R` comes from the *last* byte of the record;
* runs ignore scanlines — the stream is one flat pixel array, and a run
  straddles rows freely;
* the game never bounds-checks a run against the end of the image. Its
  destination buffer is a fixed `0x4000000` bytes, so a trailing run may
  overshoot into slack that is then ignored. That buffer is also a hard cap:
  `0x4000000 / 4 = 16,777,216` **pixels**, in any aspect ratio (4096×4096 is the
  square case; 8192×2048 fits equally well). `atlasconv` refuses outright above
  32 M px and, for anything between 16,777,216 px and that ceiling, prints an
  **unconditional** warning naming the file — it transcodes fine, but the
  unmodified `Celeste.exe` physically cannot load it. `package.py` surfaces that
  warning in its summary, and independently re-reads every atlas header itself so
  the warning still appears on a resumed run that skipped the transcode;
* the game reads the file through a 512 KiB sliding window
  (`bytes = new byte[0x80000]`), sliding when the cursor passes `0x7FFE0`.
  Reading the whole file is equivalent, and `refdecode.py` models the window
  anyway so any divergence would show up;
* `run == 0` would make the game spin forever. `atlasconv` treats it as
  corruption and fails loudly.

**Alpha is premultiplied.** The `a == 0` case stores `(0,0,0,0)`, Celeste draws
with `BlendState.AlphaBlend` (61 of 67 `BlendState` uses in the decompilation;
XNA/FNA's `AlphaBlend` is `One` / `InverseSourceAlpha`, i.e. premultiplied), and
every one of the 1065 shipped atlases satisfies `max(r,g,b) <= a` —
`atlasconv --stats` counts violations and reports zero across the corpus. Two
consequences:

* block compression behaves well on premultiplied data, because a fading edge's
  RGB already trends to black, which keeps a mixed block's colour endpoints
  honest;
* "bleeding" RGB outwards into the transparent gutter — the standard fix for
  straight-alpha atlases — is **wrong** here: it would add light. `atlasconv`
  has `--bleed` for a hypothetical straight-alpha modded atlas, it is off by
  default, and using it sets a flag in the container.

### 7.2 Target: the CVTX container

One file per texture, 64-byte header then the payload. All integers
little-endian. Everything a loader needs is derivable from the header; there is
no table to walk.

```
offset size field           meaning
------ ---- --------------- ---------------------------------------------------
  0     4   magic           "CVTX"
  4     2   version         1
  6     2   header_size     64 (payload starts here)
  8     4   format          0 = RGBA8888, 1 = UBC1 (DXT1), 3 = UBC3 (DXT5)
 12     4   flags           see below
 16     4   width           LOGICAL width  (== the .data header's width)
 20     4   height          LOGICAL height (== the .data header's height)
 24     4   stored_width    block-aligned texel extent of level 0
 28     4   stored_height   ditto
 32     4   mip_count       >= 1
 36     4   data_offset     == header_size
 40     4   data_size       total payload bytes, all levels
 44     4   level0_size     bytes in level 0 (redundant; a cheap sanity check)
 48     4   block_bytes     8 (UBC1), 16 (UBC3), 4 (bytes/pixel for RGBA8888)
 52    12   reserved        zero
------ ---- --------------- ---------------------------------------------------
 64   data_size  payload
```

Flags:

| bit | name | meaning |
|---|---|---|
| 0 | `SRC_HAS_ALPHA` | the source `.data` header said `hasAlpha = 1` |
| 1 | `EDGE_CLAMPED` | level 0 was padded to the block grid by clamping the edge pixel |
| 2 | `RGB_BLED` | RGB was dilated into `a == 0` pixels (`--bleed`; not premultiplied-safe) |
| 3 | `PREMULTIPLIED` | verified `max(r,g,b) <= a` for every source pixel |
| 4 | `MIPS_BOX` | `mip_count > 1`, levels generated with a box filter |

**Payload layout.** Level 0 first, then each successive level, no padding
between them. Level *n* covers `max(1, width >> n)` × `max(1, height >> n)`
logical texels (halve with floor, floor to a minimum of 1) and occupies:

* `ceil(lw/4) * ceil(lh/4) * block_bytes` for a UBC format, blocks in **linear
  row-major order** (block row 0 left to right, then block row 1, …);
* `lw * lh * 4` for `RGBA8888`.

Blocks are standard BC1 and BC3, exactly as `glCompressedTexImage2D` /
`D3D11 BC1_UNORM` / `BC3_UNORM` / `SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR` /
`UBC3_ABGR` expect. `atlasconv` never emits BC1 punch-through alpha: an image
with any non-opaque pixel goes to UBC3, and a fully opaque one to UBC1 whose
alpha is implicitly 255.

**Format choice** is driven by the decoded pixels, not the header byte: an
image is UBC1 if no pixel has `a != 255`, otherwise UBC3. On the shipped corpus
that is 688 UBC1 and 377 UBC3 — one more UBC1 than the 687 files whose header
says `hasAlpha = 0`, because one `hasAlpha = 1` atlas turns out to be fully
opaque in practice.

**BC1 punch-through is left on the table, deliberately.** Only ~1% of pixels in
the alpha-carrying atlases are partially transparent (`Gameplay0`: 157,475 of
16.7 M), so BC1-with-1-bit-alpha would halve those 377 textures. It is not
implemented, because 207 MiB total is already comfortable when atlases load
per-level and the largest single one is 16 MiB, and because forcing that 1% of
soft glow and particle pixels to fully opaque or fully transparent is a visible
change. Noted here so the option is not rediscovered as a surprise.

### 7.3 Tools

| Tool | Purpose |
|---|---|
| `tools/atlasconv/atlasconv.c` | the transcoder. `cc -O2 -std=c99 -o atlasconv atlasconv.c -lm`. `--stats`, `--verify`, `--digest`, `--raw`, `--mips`, `--hq`, `--bleed`, `--png`, `--rgba`. Exit status: 0 ok, 1 error, 2 usage, 3 `--min-psnr` not met, 4 `--verify` readback mismatch |
| `tools/atlasconv/refdecode.py` | the game's own decoder, transliterated from CIL. The oracle, not the shipping path |
| `tools/atlasconv/verify_corpus.py` | decodes every `.data` in a Content tree with both the oracle and `atlasconv --digest` and compares digests |
| `tools/atlasconv/cvtxcheck.py` | validates CVTX headers for self-consistency, and against the source `.data` with `--against` |
| `tools/atlasconv/cvtxdecode.py` | an independent CVTX + BC reader; `--compare <src.data>` measures the error of the whole chain against the oracle |
| `tools/cliassembly.py` | reads .NET assembly identity and `AssemblyRef` with no Mono. Usable standalone |

---

## 8. Correctness evidence

Everything below was measured, not assumed. Commands are reproducible against
your own install.

### The decoder is the game's decoder

```sh
python3 tools/atlasconv/verify_corpus.py tools/.build/atlasconv \
        "<install>/Content"
# verify_corpus: 1065 files, 1065 match, 0 mismatch (252.5 Mpx, 43s)
#
# --limit N (or --limit=N) runs only the first N files, for a quick pass.
```

The file count, pixel count and match count above are exact and reproducible.
The wall-clock figure is not a specification — it is ~40–45 s on an
Apple-silicon Mac and is dominated by `refdecode.py`, the pure-Python oracle.
Do not treat a different number as a failure; treat a non-zero `mismatch` as one.

All 1065 shipped atlases — 252.5 megapixels, 1010 MiB of decoded RGBA — decode
**byte-identically** under `atlasconv`'s C decoder and under the CIL
transliteration. One wrong byte anywhere changes the digest.

### The container is what the spec says

```sh
python3 tools/atlasconv/cvtxcheck.py <out>/Celeste/Content \
        --against "<install>/Content"
# cvtxcheck: 1065 files, 1065 valid, 0 bad; UBC1=688, UBC3=377; 207.2 MiB total
```

Every header is self-consistent, every file size matches its declared payload,
and every logical dimension and alpha flag matches the source `.data`.

`cvtxdecode.py` — written from this document rather than from `atlasconv.c` —
reproduces `atlasconv --verify`'s error figures exactly (e.g. `SummitEnd/07d`:
3961 exact pixels, RMSE 1.813, PSNR 42.96 dB from both). Two independent
decoders agreeing to the digit is the check that a block-ordering or
level-offset mistake could not hide from.

### What `--verify` measures, and what it does not

`--verify` is a measurement path, so it matters exactly what it compares.

* For **UBC1 / UBC3** it re-decodes the blocks it just wrote — with an
  independent BC1/BC3 decoder in the same binary, written from the spec, not
  from the encoder — and compares every texel against the exact `.data` pixels.
* For **`--raw` (RGBA8888)** it walks the payload it placed and compares it,
  texel by texel, against the reference buffer for that level. Both paths feed
  the *same* accumulator (`accum_texel`), so they cannot drift apart in what
  they count. `--raw` reports 100.00% exact / RMSE 0.000 / `psnr inf (measured
  bit-exact)` because that is the measurement, not because the code asserts it.
  This used to be a short-circuit that printed "RGBA8888 stored verbatim,
  lossless" without comparing anything; it no longer is.
* When `--verify` is combined with an **output path**, the written file is also
  read back off disk and `memcmp`-ed against the header and payload bytes the
  encoder intended, and a mismatch exits **4**. That is the only check that can
  catch a short write, a wrong `data_offset` / `data_size`, or a rename that
  landed somewhere unexpected.

`--mips` is covered by all of the above: every level is compared, and the
per-atlas line says `(all mip levels)`.

What `--verify` does **not** do: it does not check that the Vita's GXM sampler
agrees with this decoder's interpretation of a BC block. Two independent
software decoders agreeing (`atlasconv --verify` and `cvtxdecode.py`) is strong
evidence about the *bits*; the hardware match belongs to the FNA3D/GXM backend
and is not established here.

### The assembly reader agrees with Mono

`tools/cliassembly.py` is the reason `package.py` can identify a vanilla vs.
Everest-patched `Celeste.exe` without Mono installed. It was cross-checked
against `monodis --assemblyref` over **every** PE file in a Steam+Everest
install, not a sample:

```
PE files scanned      253      (find <install> -name '*.dll' -o -name '*.exe')
managed, both agree   222      full AssemblyRef set, name and version
managed, MISMATCH       0
native (both reject)   31      native DLLs; monodis rejects them too
anomalies               0      no file accepted by one reader and not the other
```

"Both agree" means the complete `{(name, version)}` set matched, not just a
count — including .NET 8 assemblies and PE32+ images, which the reader has to
handle without special-casing.

### Compression quality

Round trip: decode the stored blocks and compare with the exact `.data` pixels.

| Atlas | Format | Size | Exact px | Within ±8 | RMSE | PSNR |
|---|---|---|---|---|---|---|
| `Gui0` | UBC3 | 4096² | 65.3% | 97.3% | 2.76 | **39.3 dB** |
| `Gameplay0` | UBC3 | 4096² | 74.9% | 95.7% | 4.18 | **35.7 dB** |
| `Journal0` | UBC3 | 2048×4096 | 61.2% | 99.9% | 0.84 | **49.7 dB** |
| `Mountain/mountain_2` | UBC1 | 2048² | 5.9% | 98.6% | 2.28 | **41.0 dB** |
| `Mountain/buildings_2` | UBC1 | 2048² | 18.0% | 97.3% | 2.70 | **39.5 dB** |
| `SummitEnd/07d` | UBC3 | 48×104 | 79.4% | 96.4% | 1.81 | **43.0 dB** |

`--hq` moves `Gameplay0` from 35.71 dB to 35.79 dB for ~35% more CPU, which is
why it is not the default.

### Known artifact: premultiplied RGB leak

BC compresses RGB and alpha independently, so a 4×4 block that mixes opaque
sprite pixels with `(0,0,0,0)` gutter can end up with **non-zero RGB at a texel
whose alpha is 0**. Under premultiplied blending (`dst = src.rgb + dst*(1-src.a)`)
that is added light — a faint halo. Measured:

| Atlas | `a == 0` texels leaking RGB | worst channel | mean |
|---|---|---|---|
| `Gameplay0` | 105,026 of 12,015,928 (0.87%) | 165/255 | 11.5 |
| `Gui0` | 113,808 of 8,491,301 (1.34%) | 156/255 | 7.2 |
| `Journal0` | 206 of 4,929,130 (0.004%) | 16/255 | 5.7 |

Alpha itself survives well: 99.8% of `Gameplay0`'s texels keep their exact
alpha byte, and 100.00% keep their class (transparent stays transparent, opaque
stays opaque).

This cannot be fixed in the encoder — the leak is BC's endpoint interpolation,
and the alternative (filling the gutter with the sprite colour so endpoints
collapse) makes it strictly worse, since then transparent texels leak the *full*
colour. The clean mitigation is one instruction in the Vita's fragment path:
clamp `rgb = min(rgb, a)` after the texture fetch, which is exactly the
premultiplied invariant the source data satisfies. That belongs to the FNA3D/GXM
backend, is **not** done here, and is recorded so it is a decision rather than a
surprise.

### Performance

Host is an Apple-silicon Mac, `cc -O2`:

* `Gameplay0` (4096×4096, 7.1 MB source, 16 MiB UBC3): decode + encode + write
  in **0.16 s**;
* the full 1065-atlas corpus with `-j 8`, including 660 MiB of verbatim copies:
  **2–3 s** end to end (866.7 MiB written; it is I/O bound, so the number moves
  with the disk);
* a re-run with everything current: **under a second** — 1219 of 1219 outputs
  reused.

`atlasconv` writes to `<out>.tmp` and renames, so an interrupted run never
leaves a half-written texture that a later resume would trust; and the resume
check validates each container against its own header anyway, so a partial file
that did somehow appear would be redone rather than reused.

### Compilers this has actually been built with

Host tooling, so this is a portability check rather than a build requirement.
All commands were run against the current tree; the counts are exact.

| Compiler | Flags | Result |
|---|---|---|
| Apple clang 21.0.0 (arm64-apple-darwin27) | `-O2 -std=c99 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes` | rc=0, **0 warnings** |
| Apple clang 21.0.0 | `-O2 -std=c11 -pedantic -Wall -Wextra` | rc=0, **0 warnings** |
| Apple clang 21.0.0 | adds `-Wcast-qual` | 5 warnings, **all 5 in the vendored `stb_dxt.h`**, none in `atlasconv.c` |
| Apple clang 21.0.0 | adds `-Wconversion` | 31 warnings. Never claimed clean at this level, and not treated as a goal |
| **arm-vita-eabi-gcc 15.2.0** (real GCC, not a clang alias) | `-c -march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard -mword-relocations -O2 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes` | rc=0, **0 warnings** |

The cross-compile is a *second independent compiler*, and nothing more:
`atlasconv` is a PC-side tool, is not linked into `eboot.bin`, and nothing under
`tools/` is referenced by the Vita build. Note for anyone repeating this: on
macOS `/usr/bin/gcc` **is** Apple clang, so it is not a second compiler; use the
vitasdk GCC (or a Homebrew GCC that can find the SDK headers).

All six Python tools byte-compile under the system Python 3.9.6
(`python3 -m py_compile`).

### What is asserted rather than measured

Kept explicit so it is a known boundary rather than a discovery:

* **No hardware check.** Nothing here has been sampled by a GXM texture unit.
  The BC bit layout is validated against the spec by two independent software
  decoders; that a Vita samples it identically is the GXM backend's claim to
  make, not this one's.
* **`--verify` compares against the oracle's pixels, not against Celeste
  running.** The oracle is a CIL transliteration of
  `Monocle.VirtualTexture::Reload` from the user's own `Celeste.exe`, which is
  the authority for the format — but it is still a transliteration, not the
  game executing.
* **The `readback` check re-reads the file this process just wrote.** It proves
  the bytes reached the filesystem intact; it does not prove they survive a copy
  to a memory card. Re-run `cvtxcheck.py` against the card if you want that.
* **`--bleed` is untested on real content**, because no shipped atlas is
  straight-alpha. It exists for a hypothetical modded atlas and sets a flag when
  used.
* **The premultiplied-RGB leak is measured but not mitigated** (see above). The
  one-instruction fix belongs to the fragment path in the GXM backend and is
  not done.
* **The runtime contract in §5 is not satisfied by anything in this repository.**
  `.cvtx` files are staged; the code that makes `Monocle.VirtualTexture` load
  them instead of `.data` does not exist yet. `--skip-atlas` exists so the rest
  of the pipeline can be exercised meanwhile.

---

## 9. Legal rationale

The repository holds engine source only. No Celeste code, art, audio, level
data, font, or shader is present in it, produced by it as a redistributable
artifact, or downloaded by it.

* **`package.py` reads; it never writes to your install.** It opens your files
  read-only and refuses if `--out` resolves inside the install directory.
* **`atlasconv` is a format converter**, in the same sense as an image
  transcoder. It embeds no game data. Its input is a file the caller names on
  the command line, and its output goes where the caller says.
* **The output is derived from your own copy** and belongs to you, exactly as
  the original files do. It is for your own device. It is not redistributable,
  and nothing in this project helps you distribute it.
* **`ref-celeste-wasm/`** is a decompilation used as a reference while porting.
  It is not compiled, not linked, and not shipped; the port loads *your*
  `Celeste.exe` at runtime. The `.data` decoder was additionally verified
  against the CIL of the user's own `Celeste.exe`, which is the authority for
  the format.
* **Everest is not redistributed either.** The packager detects it in order to
  refuse a patched assembly, and copies none of its files.

If you do not own Celeste, this project gives you nothing playable. Buy the
game; it is worth it.


## Never leave a placeholder file inside the content tree

`scripts/vita-sync-data.sh` creates remote directories by uploading an empty
`.keep` into each one, because `curl --ftp-create-dirs` only creates the last
path component. Those placeholders **must be deleted once the directory
exists**, and the script now does that.

Leaving them is not harmless. Celeste enumerates whole content directories and
reads every file it finds, without filtering by extension:

```csharp
// PlaybackData.Load()
string[] files = Directory.GetFiles (Path.Combine (Engine.ContentDirectory, "Tutorials"));
foreach (string path in files)
        Tutorials[name] = Import (File.ReadAllBytes (path));   // straight into a BinaryReader
```

A zero-byte `.keep` therefore reaches `BinaryReader.ReadString()`, which throws
`EndOfStreamException` and takes `Celeste.LoadContent()` down with it. The
failure reads exactly like a corrupted game asset -- and it is not one; all six
real `.bin` files were byte-for-byte identical to the player's own install. 48
of these had accumulated across the content tree, one per directory, so the same
trap was waiting in every atlas directory the game enumerates.

If a future change needs a directory marker, put it outside `Content/`.


## Content/cvtx.pak: one archive instead of 1065 opens

### The measurement

Texture loading is the port's largest startup cost -- `GFX LOAD` is 28 s of the 42 s
to first frame -- and timing its phases separately on hardware showed the cost is
per-file, not per-byte. At 600 textures:

```
[cvtx] phases after 600 textures: File.Exists 4021ms, read+decode 14965ms, GPU upload 3565ms
```

**84% is filesystem.** About 30 ms per file, for containers averaging 25 KiB: a
directory lookup and open on the memory card is expensive, and the port was paying it
868 times before the first frame. The GPU upload -- the part that looks like the
"real" work -- is a seventh of it.

Two fixes followed, and the sizes of their wins are worth contrasting:

* **Dropping a redundant `File.Exists`.** The loader probed for the container and
  then opened it: two lookups per texture. Removing the probe saved only ~1.1 s, not
  the 4 s the probe itself cost, because the open then pays the lookup the probe used
  to warm. Kept -- it is strictly less work -- but a good reminder that a phase's
  measured cost is not always its marginal cost.
* **The archive**, which is where the remaining ~18 s lives.

### The format

Built by `stage_cvtx_pak` in `tools/package.py`, little-endian:

```
"CVPK", version u16 = 1, pad u16, count u32
count x { pathLen u16, path utf8, offset u32, length u32 }
payloads, 4-byte aligned, in index order
```

Paths are content-relative with forward slashes (`Graphics/Atlases/Gui0.cvtx`), so
the runtime looks up exactly the string it would otherwise have opened.

### Deliberate choices

**Card cost, stated plainly:** the archive duplicates the containers, so a staged
tree is ~182 MiB of `.cvtx` plus ~182 MiB of `cvtx.pak`. That is deliberate (see
below) but it is not free, and on a small memory card it may not be affordable. If
that becomes a problem the fix is a packager flag to stage one or the other, not to
make the runtime depend on the archive -- the fallback is what keeps a half-synced
or older tree working.

**The individual `.cvtx` files are still staged.** The archive duplicates them, which
costs card space -- the cheapest resource here -- and buys two things: an older
runtime keeps working against a newer staged tree, and `CvtxPak` can fall back
per-asset when the archive lacks an entry. A missing optimisation must never be a
missing texture.

**The header is validated identically on both paths.** `CvtxImage.ParseHeader` is
shared, because an archive is no more trustworthy than a file: a container whose
header disagrees with its payload size would otherwise be uploaded at whatever
length it happened to be, and the GPU would read past the end of the allocation.

**One handle, one lock.** Celeste loads textures from more than one thread, so the
seek and the read have to be atomic with respect to each other.

### Verifying it without a device

The format is checked against the standalone files before anything is uploaded --
worth doing, since the upload is 182 MiB at under a megabyte a second:

```
magic=b'CVPK' version=1 count=1065
index parsed: 1065 entries
spot-checked 40 entries against their files: 0 mismatches
bounds/overlap problems: 0
```
