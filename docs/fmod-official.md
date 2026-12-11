# Using the official FMOD build for Vita

> See [the September 16 investigation](audio-2026-09-16.md) for the verified
> Skyfish extraction and logging imports. The supplied release is decrypted and
> readable offline; the early encrypted-export assumptions below were superseded.

Official FMOD binaries for the Vita exist and shipped in commercial titles. Using
them replaces a large amount of reverse-engineered guesswork in `src/fmodvita/`
(the FSB5/Vorbis decoder, the `path_loops()` heuristic, the parameter-driven
selection that was never decoded at all -- see docs 6.4).

## What the modules are

Supplied by the user, outside this tree, at `~/vita-fmod-libs`:

| file | size | role |
|---|---|---|
| `libfmodstudio.suprx` | 1.16 MB | FMOD Studio |
| `libfios2.suprx` | 120 KB | Sony File I/O System 2, an FMOD dependency |
| `libc.suprx` | 205 KB | Sony libc module, an FMOD dependency |

All three begin `SCE\0`: they are signed SELF modules, loaded at runtime with
`sceKernelLoadStartModule`, not static libraries. The payload is encrypted --
`strings` finds no FMOD symbols -- so **export tables cannot be read offline.**

Commercial titles ship all three, which is a strong hint that the load order
matters: `libc`, then `libfios2`, then `libfmodstudio`.

## They are user-supplied, exactly like the game's content

The modules are **not** committed and **not** packaged into the VPK. They are
Sony's and FMOD's, and the same rule applies to them as to Celeste's atlases: the
player supplies them from something they own. `assets/sce_sys/` is committed
because it is a few kilobytes of interface chrome; a 1.5 MB proprietary audio
middleware module is not the same case.

They live in `ux0:data/Celeste/fmod/`, and the port must work without them -- see
"The fallback stays" below.

## The NID scheme, which is what makes this tractable

Vita modules are linked by NID, not by name, so linking against a PRX normally
needs its export table. That table is encrypted here. It does not matter, because
**a NID is the first four bytes of SHA-1 of the name, little-endian**:

```python
nid = struct.unpack('<I', hashlib.sha1(name.encode()).digest()[:4])[0]
```

Verified against the published values in GrapheneCt/FMOD-PSV's
`lib_vitasdk.yml` -- four of four function NIDs match exactly, and so does the
library NID (`SHA1("libfmodex")` = `0x959B78D0`, their published value).

So the whole `libfmodstudio` NID table can be **generated from FMOD's function
names**, with no decryption:

* Library NID: `SHA1("libfmodstudio")` = `0x332D83BB` -- assuming the library is
  named `libfmodstudio`, which is the one remaining guess and is settled by the
  on-device probe rather than by assumption.
* Function NIDs: `SHA1(<function name>)`, and the names needed are already known --
  `src/fmodvita/` implements **333 distinct FMOD symbols**, which is exactly the
  surface Celeste uses.

Note that FMOD-PSV itself is for **FMOD Ex** (`FMOD_ChannelGroup_*`), not FMOD
Studio, so its NID table is not directly reusable. Its value is the scheme and the
`vita-libs-gen` YAML shape.

## The fallback stays, and gets smaller

`src/fmodvita/` remains, and the port must run without the official modules. But
its job shrinks: today it carries a full FSB5/Vorbis decoder, a soft limiter, a
decode/output ring, and heuristics for things it could not decode. As a fallback it
needs only to be *acceptable*, so complexity that exists to chase fidelity should
come out rather than be maintained twice.

## Future: sourcing the modules from a game the player owns

The modules ship inside other Vita titles that use FMOD -- *I Am The Hero*,
*Iconoclasts*, *Stardew Valley* among them. A tool that finds an installed title
carrying `libfmodstudio.suprx` and copies it into `ux0:data/Celeste/fmod/` would
let a player who owns such a game use the official audio path without hunting for
files. That is the same shape as `tools/package.py`: derive from what the player
already has, redistribute nothing.


## What was actually wrong: four bugs, one symptom

Every failure during bring-up presented as the same thing -- `0x8002D003`
MODULEMGR_NO_LIB at load, or "0 of 478 imports bound" afterwards -- and each was a
different cause. They are written up here because all four were things I *inferred*
and could instead have *read*.

`tools/read-vita-prx.py` is the tool that ends this class of problem. It decompresses
a decrypted SELF and prints the module name, the exported libraries with their NIDs,
and the import list.

### 1. The file looked encrypted. It was not.

`strings libfmodstudio.suprx | grep FMOD` finds nothing, and the segments measure
~7.95 bits/byte. Both are what an encrypted file looks like, and I treated them as
evidence the FAGDec step had failed.

They are also exactly what a **zlib-compressed** file looks like. SELF segments carry
`compression` and `encryption` as independent fields, and the authoritative test is
the latter -- where, counter-intuitively, **1 means encrypted and 2 means plain**:

```
libfmodstudio.suprx   comp=2 enc=2   <- decrypted, as supplied
vs0:.../libnet.suprx  comp=2 enc=1   <- stock firmware module, encrypted
```

A second reason `strings` could never have worked: Vita modules export by NID only,
so function names are not stored in the file at all.

### 2. The library name was inferred from a link line. It was wrong.

gdash-vita links `-lfmodstudio_stub`, so the library was assumed to be `fmodstudio`.
That names the stub **archive**. Read from the module itself:

```
MODULE "FMODStudio"  nid=0x48f6cba8
  library "libfmodstudio" nid=0x332d83bb  funcs=933 vars=0 tls=6
```

Three different strings -- filename, module name, library name. Since imports resolve
by (library NID, function NID), the guess produced 0xFC9A0528 against the real
0x332D83BB and **all 478 symbols would have failed to bind even after the module
loaded**, with no diagnostic pointing at the cause.

The NID scheme itself held up: all 478 generated function NIDs are present in the
module's 939-entry export table, and `SHA1("libfmodstudio")[0:4]` reproduces
0x332D83BB exactly. Note that **module** NIDs are *not* name-derived --
`SHA1("FMODStudio")` is 0xA31A20E6, not 0x48F6CBA8 -- which `--check` now asserts.

### 3. The dependency list was guesswork. The import table is not.

Earlier revisions loaded `libfios2` and `libult`, reasoning from what a retail FMOD
title carried in its `sce_module`. FMOD imports **neither**. What it does import:

```
SceAudio  SceAudioIn  SceSysmodule  SceLibKernel  SceIofilemgr  SceThreadmgr
    -- resident in every process, nothing to do
SceLibc  SceLibm  SceLibstdcxx
    -- all three from the single vs0:sys/external/libc.suprx
SceNet (18 functions)  SceAudiodecUser (6)
    -- neither was being loaded; this is what NO_LIB was about
```

And the structural point behind it: **`sceKernelLoadStartModule` does not load a
module's dependencies recursively.** It binds only against what is already resident.
That explains the whole confusing pattern -- `libc.suprx` loads by path because its
own import list is *empty*; `libfios2` loads because everything it needs is resident;
`libult` failed for the same reason FMOD did, an unmet dependency of its own. SceNet
and SceAudiodecUser come in via `sceSysmoduleLoadModule`, which does resolve chains.

SceNet is needed only because FMOD Studio links its live-update profiler. The module
has to be resident for the import to bind; nothing ever calls `sceNetInit`.

### 4. The stubs were never linked, so every measurement was meaningless.

The dispatch table declares each entry `extern void fmodreal_X(void)
__attribute__((weak))`, and the launcher's comment claimed that taking their addresses
was "reason enough for the linker to keep them". It is not: **a weak undefined
reference never pulls a member out of a static archive.** The binary had no
`.vitalink.fstubs.libfmodstudio` section at all.

This is also why dropping `--whole-archive` appeared to fix the earlier
`vita-elf-create: Cannot allocate 8816 bytes for SCE data` error. It fixed it by
linking nothing.

Two further traps in the same area, both now asserted in the build:

- **macOS/BSD `sed` does not implement `\s`.** The rename in
  `tools/build-fmod-stub.sh` used `\s*` for the `.global` and `.type` lines and
  plain `^sym:` for the label. Only the label was renamed, leaving `fmodreal_*` as a
  **local** symbol plus an undefined reference to the unprefixed name -- which
  assembles and archives without complaint. The script now verifies with `nm` that
  all 478 symbols are global `T`, zero are local `t`, and no stray `FMOD_*`
  references leaked.
- **SCE metadata slack.** 478 imports raise `vita-elf-create`'s requirement to 8828
  bytes. Slack is `round_up(seg0_end, 64K) - seg0_end`, so -- counter-intuitively --
  a *larger* target slack needs a *smaller* pad. `src/common/velf_pad.c` grew
  12288 -> 28976 and `scripts/check-velf-gap.py` now knows the real figure.

### The runtime check was testing the wrong thing

`&fmodreal_FMOD_Studio_System_Create == NULL` was the test for "did the module load".
It cannot work in either direction. A stub's address is a **link-time** property --
non-NULL if the archive member was linked, zero if it was not -- and says nothing
about what the module manager did. Before the link was fixed it always read
"not loaded"; after, it would always read "loaded", and the port would call into
unbound stubs on a console with no FMOD at all.

`vita_fmod_official_active()` now asks the kernel: it scans
`sceKernelGetModuleList` / `sceKernelGetModuleInfo` for the module name
`FMODStudio`, which is a real runtime fact.

## The open question: does a late load bind our imports?

The app loads libfmodstudio from `main()`, long after its own module started, and the
Vita resolves a module's imports **at module-start time**. Whether unresolved weak
imports are revisited when a providing module appears later is the one thing here not
yet established, and it decides whether this design works at all.

`dump_fmod_stub()` in `src/launcher/main.c` measures it rather than arguing about it:
it prints the stub's words immediately before and after the load. The bytes change if
and only if the loader bound it. Reading our own text is safe; *calling* an unbound
stub would not be, which is why this measures instead of trying.

If they do not change, the module has to be resident before our module starts, and
the earlier conclusion that `sce_module/` is not auto-loaded for homebrew needs
re-testing -- that conclusion rested on the "0 of 478 bound" figure, which is now
known to have been produced by the unlinked-archive bug rather than by anything the
console did.

## The integration, as built

### How both engines coexist

`src/fmodvita` defines `FMOD_*` and stays as the fallback. A stub for the official
module would define the same names, so `tools/build-fmod-stub.sh` renames every
export:

```
FMOD_Studio_System_Create            src/fmodvita          (fallback, always present)
fmodreal_FMOD_Studio_System_Create   official module       (weak import, by NID)
```

That is free because a Vita import is three words under an arbitrary label -- a weak
flag, the library NID, the function NID -- so relabelling changes nothing about what
it resolves to. Verified: 478 `fmodreal_*` symbols in the ELF, zero unprefixed ones
from the stub, and `FMOD_Studio_System_Create` still has exactly one definition
(fmodvita's).

### Where the choice is made

Celeste reaches FMOD entirely through P/Invoke, so the switch is one lookup in
`vita_dl_lookup`: if the official module is active and the requested name is bound,
return that address; otherwise fall through to the fallback. No per-function
wrappers, and no attempt to rewrite the generated symbol table, which is `const` in
`.rodata`.

**Per symbol, not all-or-nothing.** An entry that failed to bind returns NULL and
the search falls through to fmodvita's implementation of the same name. That matters
because an unbound import is not a link error -- it surfaces as an
`EntryPointNotFoundException` at some unpredictable point in the game.

`vita_fmod_official_active()` decides once, and deliberately **not** by checking
whether the `.suprx` files exist: file presence says nothing about whether a module
loaded or its own imports resolved, and both failure modes were seen here
(`MODULEMGR_NO_LIB` with the files sitting in place). The test is whether a
representative weak import has a non-NULL address. It also logs how many of the 478
bound, because a partial bind is worth knowing about before the game finds it.

`no-official-fmod.txt` forces the fallback even on a console that has the modules --
otherwise the fallback silently stops being exercised the moment this works.

### The linker problem this created

`vita-elf-create` appends the SCE import and export tables to the end of the first
segment, and 478 new imports push that past the available gap:

```
Cannot allocate 8828 bytes for SCE data at end of segment 0; segment 1 overlaps
```

This was originally "fixed" by dropping `--whole-archive`, on the incorrect reasoning
that the dispatch table's references were enough to retain the members. They are weak,
so they retained nothing, and the error went away because the import table went away
with it. See bug 4 above.

The real fix is two parts:

* `-Wl,--whole-archive` around the stub archive, so the members are actually linked,
  verified by `nm` in `tools/build-fmod-stub.sh`.
* `src/common/velf_pad.c` sized so the slack comfortably exceeds the requirement.
  Because slack is `round_up(seg0_end, 64K) - seg0_end`, growing the pad moves
  `seg0_end` forward and a **larger** target slack needs a **smaller** pad --
  solving `0x10000 - (X - 0x130) = 48K` gave the 16688-byte growth to 28976.
  `scripts/check-velf-gap.py` reports the result and fails the build before
  `vita-elf-create` aborts.

### What is verified, and what is not

Verified by reading the module (`tools/read-vita-prx.py`) or the build output:

* The supplied `libfmodstudio.suprx` is genuinely decrypted (`enc=2`).
* Module `FMODStudio`, library `libfmodstudio` NID `0x332D83BB`.
* All **478 of 478** generated function NIDs are present in the module's 939-entry
  export table.
* The linked binary contains `.vitalink.fstubs.libfmodstudio` of 0x1de0 bytes = 478
  entries, all 478 symbols global, all carrying library NID `0x332D83BB`.
* The complete import list, and therefore the exact dependency set to preload.

Not yet established:

* **Whether a module loaded from `main()` binds imports of an already-started
  module.** See "The open question" above -- `dump_fmod_stub()` measures it.
* Whether the two `sceSysmoduleLoadModule` calls (NET, AUDIOCODEC) are sufficient for
  `SceNet` and `SceAudiodecUser`, or whether those libraries come from elsewhere.
* Whether FMOD, once bound, actually plays Celeste's banks correctly. Everything above
  is about reaching its entry points, not about behaviour.

## The silence after the first sound, and why a bigger pool was the wrong instinct

With the module bound and routed, Celeste played the world-map ambience and went
completely silent from then on, including in a level. No crash, nothing logged.

`src/monovita/vita_fmod_trace.c` found it in one run. It wraps the playback-critical
entry points to log non-OK results, and -- the part that made it possible -- captures
the `FMOD_STUDIO_SYSTEM` handle from `System_Update`'s first argument, since Celeste
owns that handle and never passes it to native code. With the handle it can walk
`GetBankList` and print each bank's state every five seconds:

```
pool 49128K used of 49152K, peak 49151K     <- saturated
bank 0: metadata LOADED, samples LOADED     <- Master Bank; the ambience that played
bank 1: metadata LOADED, samples UNLOADED   <- strings bank, no samples
bank 2: metadata LOADED, samples LOADED     <- music, streamed, so cheap
bank 3: metadata LOADED, samples ERROR      <- sfx
bank 4..6: metadata LOADED, samples ERROR
```

The obvious reading is "the pool is too small", and it is wrong. Celeste's banks total
**635 MB** -- music.bank 375 MB, sfx.bank 157 MB -- against roughly 330 MB of USER_RW
on this console, most already spent on textures and the managed heap. No pool size
satisfies that. The bulk load comes from Audio.cs:32:

```csharp
CheckFmod(system.loadBankFile(path + ".bank", LOAD_BANK_FLAGS.NORMAL, out bank));
bank.loadSampleData();          // result DISCARDED -- hence no error anywhere
```

**The fix is to skip that one call**, not to grow the pool, and it costs nothing
because Celeste does not depend on it. The game already manages sample data per event:
`Audio.GetEventDescription` (Audio.cs:429) calls `desc.loadSampleData()` for the one
event it is about to play and caches the description, and
`Audio.ReleaseUnusedDescriptions` (Audio.cs:452) calls `unloadSampleData()` once an
event has no live instances. The bank-wide call is a desktop optimisation to avoid
first-play hitches. Dropping it makes the resident set proportional to what is actually
playing:

```
pool 10313K used of 49152K, peak 10313K
every bank: metadata LOADED, samples UNLOADED
```

`FMOD_Studio_Bank_LoadSampleData` is therefore intercepted by a policy wrapper in
`src/monovita/vita_fmod_dispatch.c` that returns FMOD_OK without forwarding.
`FMOD_Studio_EventDescription_LoadSampleData` is deliberately NOT intercepted -- it is
the mechanism this now relies on, so the trace layer watches it instead.
`ux0:data/Celeste/fmod-preload-banks.txt` restores the original behaviour for
comparison, and should reproduce the ERROR states and the silent level.

### Version bracketing

Worth recording, since a struct-layout mismatch was a live suspicion. The module's
export set places it in the FMOD 1.10 era, not 2.x: `FMOD_Studio_System_GetCoreSystem`
and every other 2.x `...ByName` parameter entry point are **absent**, while
`GetLowLevelSystem`, `SetParameterValueByIndex` and `SetParameterValuesByIndices` are
all **present**. All 478 names in Celeste's API surface exist in its 939-entry export
table, so the module is no older than what the game needs.

## Sample residency: preload, and the reclaim Celeste never performs

Skipping the bank-wide preload fixed the silence but created two follow-on problems,
both reported from real play rather than from a harness.

### Latency

Each sound now loads the first time it is played, and on an official Sony memory card
that first play is audibly late. `src/monovita/vita_fmod_samples.c` preloads the events
that fire constantly, during the load screen where the cost is hidden.

The prefix list is **in priority order and the order is load-bearing**: the budget runs
out before the list does, so whatever is swept first is what a player actually gets.
Events enumerate in *bank* order, not path order, so a single sweep would spend the
budget on whichever sounds happen to sit early in `sfx.bank` -- Madeline's jump might
never be reached. One sweep per prefix makes the spend deliberate:
`event:/char/madeline/` first, then world interactions, then menus, then the other
characters, then Farewell's equivalents last.

`event:/music/` and `event:/env/amb/` are deliberately excluded: those are long streamed
tracks -- streaming is precisely why music.bank's 375 MB cost almost nothing to "load" --
and they start once per room rather than once per button press, so their latency is not
what a player notices.

Preloading is **paced a slice per `System_Update`**, not issued in one burst.
`loadSampleData` is asynchronous, so a burst of several hundred requests would sail past
any budget check before FMOD reported the memory as used.

### Saturation, which was the more dangerous half

Celeste has a cache-reclaim path -- `Audio.ReleaseUnusedDescriptions` (Audio.cs:452),
which calls `unloadSampleData` on every description with no live instances -- and
**nothing in the game ever calls it.** Verified against the decompilation: the method
exists and has no call site. So sample data only ever accumulates. A real play session
was measured climbing monotonically to `44491K of 49152K (90%)` with no ceiling. Once it
saturates, per-event loads start failing and every new sound goes silent: the same bug
that made levels mute, arriving again by a slower route.

So this file also supplies the reclaim the game omits -- at 85% of the pool it unloads
idle events down to 70%, in two passes with the preloaded set protected in the first, and
never touching an event with a live instance (unloading sample data under a playing voice
is how you get a click).

### Why the pool was not simply grown

The pool comes out of USER_RW, and USER_RW is now also the **fallback partition for
render targets** after the crystal-heart crash below. In-level free USER_RW measured
30-36 MB. Growing the audio pool would buy quieter audio by making that crash more likely
again.

Knobs: `fmod-preload-pct.txt` (budget, default 45), `fmod-pool-mb.txt` (pool, default 48),
`fmod-trace.txt` (bank/pool diagnostics), `fmod-preload-banks.txt` (restore the original
bank-wide preload, which should reproduce the silence).

## The crystal-heart crash: render targets had no fallback pool

Collecting a heart crashed the game outright:

```
GXM: kernel free -- USER_RW 36864K, CDRAM 0K, phycont 1024K; this request wanted 2040K for 960x540
GXM: out of memory allocating a 960x540 texture
System.InvalidOperationException: ...
  at Monocle.VirtualRenderTarget.Reload ()
  at Celeste.Poem..ctor (string text, int heartIndex, float heartAlpha)
  at Celeste.HeartGem+<CollectRoutine>d__35.MoveNext ()
```

`Celeste.Poem`'s constructor creates a 960x540 render target. `GXM_RENDER_TARGET_POOL` is
`GXM_MEM_PHYCONT_NC_RW`, and **phycont is only ~26 MiB in total** -- late in a level the
driver had it down to 1024K against a 2040K request, while 36864K of USER_RW sat unused.
FNA hooks FNA3D's error callback to a managed function that throws, so a failed texture is
not a degraded frame, it is the game exiting.

Sampled textures already had a fallback (CDRAM, then cached main RAM). Render targets had
none: one pool, and failure if it was full. They now walk a chain, and the fallbacks are
**all uncached**, which is not optional -- in cached memory the CPU's own zeroing of a new
allocation is written back over what the GPU rendered, and the target then reads as its
last CPU-written contents forever with every GXM call still returning success. So
`GXM_MEM_LPDDR_RW` is excluded here despite being the roomiest pool:

```
render target:   phycont -> CDRAM -> LPDDR_RW_UNCACHED
sampled texture: CDRAM   -> LPDDR_RW
```

Order is for speed, not correctness. CDRAM is second because the driver already holds
~96 MiB of it in slabs with a little free, so a 2 MB target usually lands there without
asking the kernel for anything -- staying in memory the GPU reads quickly. Uncached main
RAM is last: slowest of the three for GPU reads, but drawn from the largest partition. A
fallback logs once per pool, so a log full of them means the preferred pool is undersized
rather than that anything is broken.
