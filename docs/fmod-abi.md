# FMOD ABI contract for `src/fmodvita`

This document is the **contract** that `src/fmodvita` implements. It is derived
entirely from the user's own `Celeste.exe` (1.4.0.0, vanilla — `mscorlib 4.0.0.0`
+ `FNA 21.03.05` references only) by decompiling it with `ilspycmd 11.0.0`. No FMOD
header, library, or documentation was used, and no FMOD or Celeste code or data is
reproduced here beyond the marshalling signatures that define the ABI boundary.

The decompiled C# `[DllImport]` declarations **are** the source of truth: they are
literally what the Mono runtime will marshal at the call site, so struct layout,
field order, enum values and integer widths must match them exactly.

Reproduce the inventory with:

```
ilspycmd -p -o decomp /path/to/Celeste.exe
grep -rn 'DllImport' decomp/FMOD decomp/FMOD.Studio
```

---

## 0. Status

What works, what does not, and what stops this making a sound on hardware. Every
number below is measured, and §8 says by what.

**Verified working (host, against the user's own banks and binary)**

| | |
|---|---|
| Compiles | all 7 translation units, `arm-vita-eabi`, `-Wall -Wextra`, zero diagnostics |
| Links | `libfmodvita.a` → static ARM EABI5 executable, no strong undefined symbols |
| ABI surface | all 489 FMOD names `Celeste.exe` references are exported (`FMOD_SDL_Register` excluded on purpose, §1.1) |
| String table | 996 paths decoded from the `STDT` trie, all 9 hard-coded paths resolve |
| Event → wave | **815 of 819** events resolve; **100%** of all 4969 FSB5 samples are reachable |
| Output bus | **zero** audible events without one, in all six banks |
| Vorbis decode | all 150 `ui.bank` samples decode, frame counts match the sample table exactly |
| `music.bank` | 393 MB parses at ~6 MB peak RSS, nothing read into RAM |
| Honesty audit | zero silent stubs; 11 `NO-OP` and 14 `DEGRADED` sites, all disclosed with live line numbers |

**Blockers to a first sound on hardware, in order**

1. **The Vorbis setup sidecar is not staged by packaging.** `tools/package.py`
   contains no reference to `fmod_vorbis_setup.bin`. Without it every
   `fsb5_decoder_open` returns `FMOD_ERR_FORMAT` and the game runs mute, without
   aborting. FSB5 Vorbis is headerless and the packet cannot be derived — it has to
   be extracted from the user's own FMOD library at packaging time
   (`test/extract_vorbis_setup.py` already does the extraction). **This is the one
   blocker between here and audible sound.** See §6.5.
2. **Nothing has run on hardware.** `mixer.c` and `studio_api.c` have no automated
   coverage at all (§8.3). Review of them has already found two real defects
   (§8.4), so treat them as unexercised, not as sound.

**Largest known fidelity gaps once it does make a sound** — track layering (31 of
60 `music.bank` events play one stem of several, §6.4), parameter-driven wave
selection (`footstep` picks randomly among 221 waves spanning 11 surfaces), no DSP
graph, and snapshots apply no mixer overrides (§5).

---

## 1. Version and module identity

| Fact | Value | Source |
|---|---|---|
| `FMOD.VERSION.number` | `69652` = `0x00011014` → **FMOD 1.10.20** | `FMOD/VERSION.cs` |
| Core module name | `fmod` | `FMOD.VERSION.dll` |
| Studio module name | `fmodstudio` | `FMOD.Studio.STUDIO_VERSION.dll` |
| Header version passed to `FMOD_Studio_System_Create` | `69652u` | `FMOD.Studio.System.create` |
| `FMOD.CONSTANTS` | `MAX_CHANNEL_WIDTH=32`, `MAX_LISTENERS=8`, `REVERB_MAXINSTANCES=4`, `MAX_SYSTEMS=8` | `FMOD/CONSTANTS.cs` |

`FMOD_Studio_System_Create` **must** reject a `headerversion` it does not
recognise (real FMOD returns `FMOD_ERR_HEADER_MISMATCH`). `fmodvita` accepts
`0x00011014` only.

### 1.1 A third module: `fmod_SDL`

`Celeste.Audio` also declares

```csharp
[DllImport("fmod_SDL", CallingConvention = CallingConvention.Cdecl)]
private static extern void FMOD_SDL_Register(IntPtr system);
```

and calls it **only** when `SDL.SDL_GetPlatform().Equals("Linux")`. On the Vita the
SDL platform string must therefore not be `"Linux"`, or the loader will be asked for
a `fmod_SDL` module that does not exist. This is a constraint on the launcher/SDL
shim, not on `fmodvita`; it is recorded here because it is part of the same
P/Invoke surface. `fmodvita` does **not** export `FMOD_SDL_Register`.

---

## 2. Marshalling rules (how each C# type crosses the boundary)

These are the default `DllImport` marshalling rules for a 32-bit ARM EABI target,
which is what the Mono runtime in this port will apply. Every entry point uses the
platform default calling convention (`stdcall` on Windows == `cdecl` on ARM EABI);
none of the FMOD imports sets `CallingConvention`, so all are plain C functions.

| C# in the declaration | Native type | Size/align (armv7 EABI) | Notes |
|---|---|---|---|
| `RESULT` (return) | `FMOD_RESULT` (`int`) | 4/4 | enum, see §3.1 |
| `bool` (return) | `FMOD_BOOL` (`int`) | 4/4 | **4-byte Win32 `BOOL`**, not 1 byte. `UnmanagedType.Bool` is the default for `bool` in `DllImport`. |
| `bool` (parameter) | `FMOD_BOOL` (`int`) | 4/4 | same |
| `out bool` | `FMOD_BOOL *` | 4/4 | writes 4 bytes; writing 1 byte leaves 3 bytes of stack garbage that Mono will read |
| `int` / `out int` | `int` / `int *` | 4/4 | |
| `uint` / `out uint` / `ref uint` | `unsigned int` / `unsigned int *` | 4/4 | |
| `long` / `out long` | `long long` / `long long *` | 8/8 | |
| `ulong` / `out ulong` / `ulong[]` | `unsigned long long` (`*`) | 8/8 | AAPCS: 8-byte args are 8-byte aligned in registers/stack — matters for `FMOD_Channel_SetDelay`-style signatures |
| `float` / `out float` / `ref float` / `float[]` | `float` (`*`) | 4/4 | hard-float ABI: passed in `s0..s15` |
| `IntPtr` / `out IntPtr` / `IntPtr[]` | `void *` / `void **` | 4/4 | opaque handle |
| `byte[]` (in) | `const char *` | — | the wrapper builds `Encoding.UTF8.GetBytes(s + "\0")`, so it is a **NUL-terminated UTF-8 string**. Never assume ASCII. |
| `[Out] byte[]` | `char *` | — | caller-allocated output buffer; see §2.1 |
| `string` (in) | `const char *` | — | only `FMOD_Debug_Initialize`, `FMOD_Sound_GetTag`, `FMOD_Sound_AddSyncPoint` |
| `Guid` (by value) | `FMOD_GUID` (16 bytes) | 16/4 | `System.Guid` has the Windows `GUID` layout: `u32 Data1; u16 Data2; u16 Data3; u8 Data4[8]` — **`Data1..Data3` are little-endian integers**, `Data4` is a byte array |
| `ref Guid` / `out Guid` | `FMOD_GUID *` | 4/4 | |
| `VECTOR` / `ref VECTOR` / `VECTOR[]` | `FMOD_VECTOR` = `{float x,y,z}` (12 bytes) | 12/4 | |
| `ref _3D_ATTRIBUTES` | `FMOD_STUDIO_3D_ATTRIBUTES *` | 48 bytes | 4 × `FMOD_VECTOR`: `position, velocity, forward, up` |
| enums (`MODE`, `TIMEUNIT`, `INITFLAGS`, …) | `int` / `unsigned int` | 4/4 | `[Flags] : uint` enums are unsigned; plain enums are `int` |
| delegates (`EVENT_CALLBACK`, …) | function pointer | 4/4 | Mono allocates a reverse-P/Invoke thunk |
| `ref`/`out` struct | pointer to struct | 4/4 | layout must match field-for-field, `LayoutKind.Sequential` with default (pack=natural) packing |

### 2.1 The `[Out] byte[] path, int size, out int retrieved` idiom

Six entry points use it (`*_GetPath`, `FMOD_Studio_System_LookupPath`,
`FMOD_Studio_Bank_GetStringInfo`). The managed wrapper is:

```csharp
byte[] array = new byte[256];
RESULT r = FMOD_Studio_EventDescription_GetPath(rawPtr, array, array.Length, out retrieved);
if (r == RESULT.ERR_TRUNCATED) { array = new byte[retrieved]; r = ...(retry); }
if (r == RESULT.OK) path = Encoding.UTF8.GetString(array, 0, retrieved - 1);
```

The contract the implementation must honour exactly:

* `retrieved` is the number of bytes **including the NUL terminator** — the wrapper
  decodes `retrieved - 1` bytes. Returning the strlen instead truncates the last
  character of every path.
* When the buffer is too small, return `FMOD_ERR_TRUNCATED` **and** set `retrieved`
  to the full required size including NUL; otherwise the retry allocates a buffer
  that is still too small and the call fails forever.
* On `FMOD_OK` the buffer must be NUL-terminated within `size`.

### 2.2 Handle lifetime

`FMOD.HandleBase` / `FMOD.Studio.HandleBase` are thin wrappers over one `IntPtr`.
They are **not** finalizable and never free anything, so every handle we hand out
lives until the game explicitly releases it (`FMOD_Studio_EventInstance_Release`,
`FMOD_Studio_Bank_Unload`, `FMOD_Studio_System_Release`) — or forever.
`HandleBase.GetHashCode()` calls `rawPtr.ToInt32()`, and `operator==` compares
pointers, so **handle values must be stable and unique**: returning the same pointer
for two different live objects, or a different pointer for the same object, changes
game-visible behaviour (`Audio.cachedEventDescriptions` is keyed on path, but
`SoundSource` compares instances).

`FMOD.Studio.HandleBase.isValid()` calls the corresponding `*_IsValid` export.
Celeste never calls `isValid()`, so those 8 exports are declared-but-unused.

---

## 3. Enums and structs referenced by the ABI

Only the values below are load-bearing; they are transcribed from the decompiled
enums, where the ordinal *is* the wire value.

### 3.1 `FMOD_RESULT` (`FMOD.RESULT`)

Sequential from 0, no explicit values. Order (0…82):

```
OK, ERR_BADCOMMAND, ERR_CHANNEL_ALLOC, ERR_CHANNEL_STOLEN, ERR_DMA,
ERR_DSP_CONNECTION, ERR_DSP_DONTPROCESS, ERR_DSP_FORMAT, ERR_DSP_INUSE,
ERR_DSP_NOTFOUND, ERR_DSP_RESERVED, ERR_DSP_SILENCE, ERR_DSP_TYPE, ERR_FILE_BAD,
ERR_FILE_COULDNOTSEEK, ERR_FILE_DISKEJECTED, ERR_FILE_EOF, ERR_FILE_ENDOFDATA,
ERR_FILE_NOTFOUND, ERR_FORMAT, ERR_HEADER_MISMATCH, ERR_HTTP, ERR_HTTP_ACCESS,
ERR_HTTP_PROXY_AUTH, ERR_HTTP_SERVER_ERROR, ERR_HTTP_TIMEOUT, ERR_INITIALIZATION,
ERR_INITIALIZED, ERR_INTERNAL, ERR_INVALID_FLOAT, ERR_INVALID_HANDLE,
ERR_INVALID_PARAM, ERR_INVALID_POSITION, ERR_INVALID_SPEAKER, ERR_INVALID_SYNCPOINT,
ERR_INVALID_THREAD, ERR_INVALID_VECTOR, ERR_MAXAUDIBLE, ERR_MEMORY,
ERR_MEMORY_CANTPOINT, ERR_NEEDS3D, ERR_NEEDSHARDWARE, ERR_NET_CONNECT,
ERR_NET_SOCKET_ERROR, ERR_NET_URL, ERR_NET_WOULD_BLOCK, ERR_NOTREADY,
ERR_OUTPUT_ALLOCATED, ERR_OUTPUT_CREATEBUFFER, ERR_OUTPUT_DRIVERCALL,
ERR_OUTPUT_FORMAT, ERR_OUTPUT_INIT, ERR_OUTPUT_NODRIVERS, ERR_PLUGIN,
ERR_PLUGIN_MISSING, ERR_PLUGIN_RESOURCE, ERR_PLUGIN_VERSION, ERR_RECORD,
ERR_REVERB_CHANNELGROUP, ERR_REVERB_INSTANCE, ERR_SUBSOUNDS,
ERR_SUBSOUND_ALLOCATED, ERR_SUBSOUND_CANTMOVE, ERR_TAGNOTFOUND,
ERR_TOOMANYCHANNELS, ERR_TRUNCATED, ERR_UNIMPLEMENTED, ERR_UNINITIALIZED,
ERR_UNSUPPORTED, ERR_VERSION, ERR_EVENT_ALREADY_LOADED, ERR_EVENT_LIVEUPDATE_BUSY,
ERR_EVENT_LIVEUPDATE_MISMATCH, ERR_EVENT_LIVEUPDATE_TIMEOUT, ERR_EVENT_NOTFOUND,
ERR_STUDIO_UNINITIALIZED, ERR_STUDIO_NOT_LOADED, ERR_INVALID_STRING,
ERR_ALREADY_LOCKED, ERR_NOT_LOCKED, ERR_RECORD_DISCONNECTED, ERR_TOOMANYSAMPLES
```

Two values are behaviourally special in Celeste:

* `ERR_EVENT_NOTFOUND` (74) — `Audio.GetEventDescription` treats it as "no such
  event, return null" and **does not throw**. Every other non-OK result from
  `FMOD_Studio_System_GetEvent` throws `Exception("FMOD getEvent failed: …")` and
  kills the game. So an unknown event path must return exactly 74.
* `ERR_TRUNCATED` (65) — drives the two-pass `getPath` idiom (§2.1).

Everything else that Celeste checks goes through `Audio.CheckFmod`, which throws on
any non-`OK`. The calls routed through `CheckFmod` are
`FMOD_Studio_System_Create`, `_Initialize`, `_LoadBankFile`, `_Update`,
`_UnloadAll`, `_Release`. **Those six must return `FMOD_OK` or the game aborts.**

Four of the six always do. Two can legitimately fail, and it is worth being
explicit about the consequence rather than implying they cannot:

* `_Initialize` returns `FMOD_ERR_OUTPUT_INIT` if `sceAudioOutOpenPort` or
  `pthread_create` fails, `FMOD_ERR_MEMORY` on an allocation failure, and
  `FMOD_ERR_INITIALIZED` if called twice. That is the correct and honest
  behaviour — reporting `FMOD_OK` with no working mixer would be worse — but the
  practical consequence on hardware is that **an audio-port failure makes
  `CheckFmod` throw inside `Audio.Init` and the game does not start.** There is no
  silent-audio fallback, by design; both failure paths log a line saying there
  will be no audio.
* `_LoadBankFile` returns a real error for a missing or malformed bank, and
  refuses `DECOMPRESS_SAMPLES`.

Note that `_Initialize` failing is *not* how a missing Vorbis sidecar presents:
the sidecar is loaded during `_LoadBankFile` and its absence does not fail the
load. It surfaces later, per sound, as `FMOD_ERR_FORMAT` from
`fsb5_decoder_open` — which `Audio.Play` does not route through `CheckFmod`, so
the game runs mute rather than aborting. See §6.5.

### 3.2 Studio enums

```c
FMOD_STUDIO_LOAD_BANK_FLAGS  : uint  NORMAL=0, NONBLOCKING=1, DECOMPRESS_SAMPLES=2
FMOD_STUDIO_INITFLAGS        : uint  NORMAL=0, LIVEUPDATE=1, ALLOW_MISSING_PLUGINS=2,
                                     SYNCHRONOUS_UPDATE=4, DEFERRED_CALLBACKS=8,
                                     LOAD_FROM_UPDATE=0x10
FMOD_STUDIO_PLAYBACK_STATE   : int   PLAYING=0, SUSTAINING=1, STOPPED=2, STARTING=3, STOPPING=4
FMOD_STUDIO_STOP_MODE        : int   ALLOWFADEOUT=0, IMMEDIATE=1
FMOD_STUDIO_LOADING_STATE    : int   UNLOADING=0, UNLOADED=1, LOADING=2, LOADED=3, ERROR=4
FMOD_STUDIO_EVENT_PROPERTY   : int   CHANNELPRIORITY=0, SCHEDULE_DELAY=1,
                                     SCHEDULE_LOOKAHEAD=2, MINIMUM_DISTANCE=3,
                                     MAXIMUM_DISTANCE=4
FMOD_STUDIO_PARAMETER_TYPE   : int   GAME_CONTROLLED=0, AUTOMATIC_DISTANCE=1,
                                     AUTOMATIC_EVENT_CONE_ANGLE=2,
                                     AUTOMATIC_EVENT_ORIENTATION=3,
                                     AUTOMATIC_DIRECTION=4, AUTOMATIC_ELEVATION=5,
                                     AUTOMATIC_LISTENER_ORIENTATION=6
FMOD_STUDIO_USER_PROPERTY_TYPE : int INTEGER=0, BOOLEAN=1, FLOAT=2, STRING=3
FMOD_STUDIO_INSTANCETYPE     : int   NONE=0, SYSTEM=1, EVENTDESCRIPTION=2,
                                     EVENTINSTANCE=3, PARAMETERINSTANCE=4, BUS=5,
                                     VCA=6, BANK=7, COMMANDREPLAY=8
FMOD_STUDIO_EVENT_CALLBACK_TYPE : uint CREATED=1, DESTROYED=2, STARTING=4, STARTED=8,
                                     RESTARTED=0x10, STOPPED=0x20, START_FAILED=0x40,
                                     CREATE_PROGRAMMER_SOUND=0x80,
                                     DESTROY_PROGRAMMER_SOUND=0x100,
                                     PLUGIN_CREATED=0x200, PLUGIN_DESTROYED=0x400,
                                     TIMELINE_MARKER=0x800, TIMELINE_BEAT=0x1000,
                                     SOUND_PLAYED=0x2000, SOUND_STOPPED=0x4000,
                                     REAL_TO_VIRTUAL=0x8000, VIRTUAL_TO_REAL=0x10000,
                                     ALL=0xFFFFFFFF
FMOD_STUDIO_SYSTEM_CALLBACK_TYPE : uint PREUPDATE=1, POSTUPDATE=2, BANK_UNLOAD=4,
                                     ALL=0xFFFFFFFF
FMOD_STUDIO_LOAD_MEMORY_MODE : int   LOAD_MEMORY=0, LOAD_MEMORY_POINT=1
FMOD_STUDIO_LOAD_MEMORY_ALIGNMENT : 0x20
FMOD_STUDIO_COMMANDCAPTURE_FLAGS / COMMANDREPLAY_FLAGS : uint bitflags (unused by Celeste)
```

### 3.3 Core enums used by called entry points

```c
FMOD_INITFLAGS : uint  NORMAL=0, STREAM_FROM_UPDATE=1, MIX_FROM_UPDATE=2,
                       _3D_RIGHTHANDED=4, CHANNEL_LOWPASS=0x100,
                       CHANNEL_DISTANCEFILTER=0x200, PROFILE_ENABLE=0x10000,
                       VOL0_BECOMES_VIRTUAL=0x20000, GEOMETRY_USECLOSEST=0x40000,
                       PREFER_DOLBY_DOWNMIX=0x80000, THREAD_UNSAFE=0x100000,
                       PROFILE_METER_ALL=0x200000, DISABLE_SRS_HIGHPASSFILTER=0x400000
```

`Celeste.Audio.Init` passes `FMOD_STUDIO_INIT_NORMAL` (or `LIVEUPDATE` when
`Settings.LaunchWithFMODLiveUpdate`), `FMOD_INIT_NORMAL`, `maxchannels = 1024`,
`extradriverdata = NULL`.

### 3.4 Structs whose layout is load-bearing

```c
typedef struct { float x, y, z; } FMOD_VECTOR;                           /* 12 */
typedef struct { FMOD_VECTOR position, velocity, forward, up; }
        FMOD_STUDIO_3D_ATTRIBUTES;                                        /* 48 */
typedef struct { unsigned int Data1; unsigned short Data2, Data3;
                 unsigned char Data4[8]; } FMOD_GUID;                     /* 16 */
typedef struct { int cbsize, commandqueuesize, handleinitialsize,
                 studioupdateperiod, idlesampledatapoolsize,
                 streamingscheduledelay; } FMOD_STUDIO_ADVANCEDSETTINGS;  /* 24 */
typedef struct { float dspusage, streamusage, geometryusage, updateusage,
                 studiousage; } FMOD_STUDIO_CPU_USAGE;                    /* 20 */
typedef struct { int currentusage, peakusage, capacity, stallcount;
                 float stalltime; } FMOD_STUDIO_BUFFER_INFO;              /* 20 */
typedef struct { FMOD_STUDIO_BUFFER_INFO studiocommandqueue, studiohandle; }
        FMOD_STUDIO_BUFFER_USAGE;                                         /* 40 */
typedef struct { const char *name; int index; float minimum, maximum,
                 defaultvalue; int type; }
        FMOD_STUDIO_PARAMETER_DESCRIPTION;                                /* 24 */
typedef struct { const char *name; int type;
                 union { int intvalue; FMOD_BOOL boolvalue;
                         float floatvalue; const char *stringvalue; }; }
        FMOD_STUDIO_USER_PROPERTY;                                        /* 12 */
typedef struct { const char *name; int position; }
        FMOD_STUDIO_TIMELINE_MARKER_PROPERTIES;                           /* 8 */
typedef struct { int bar, beat, position; float tempo;
                 int timesignatureupper, timesignaturelower; }
        FMOD_STUDIO_TIMELINE_BEAT_PROPERTIES;                             /* 24 */
typedef struct { int size; void *userdata; int userdatalength;
                 FMOD_FILE_OPEN_CALLBACK opencallback; ... }
        FMOD_STUDIO_BANK_INFO;                                            /* 28 */
```

`FMOD_STUDIO_ADVANCEDSETTINGS.cbsize` and `FMOD_STUDIO_BANK_INFO.size` are set by
the wrapper from `Marshal.SizeOf`, i.e. **24** and **28** on a 32-bit target.
An implementation that validates `cbsize` must accept those values.

`FMOD_STUDIO_SOUND_INFO` (`SOUND_INFO_INTERNAL`) is
`{ void *name_or_data; FMOD_MODE mode; FMOD_CREATESOUNDEXINFO exinfo; int subsoundindex; }`
where `FMOD_CREATESOUNDEXINFO` is the full 1.10 struct (see `FMOD/CREATESOUNDEXINFO.cs`,
`cbsize` first). Celeste never calls `getSoundInfo`, so `fmodvita` returns
`FMOD_ERR_UNIMPLEMENTED` rather than risk a wrong layout.

---

## 4. What Celeste actually calls

489 entry points are **declared** by the bindings compiled into `Celeste.exe`
(320 in `fmod`, 169 in `fmodstudio`). Mono resolves a P/Invoke lazily, on first
call, so only the calls the game actually makes have to work; the rest must exist
as symbols only if something reaches them.

**35 of the 489 are reachable from vanilla Celeste's own code.** All 35 are in
`fmodstudio`. **Zero core (`fmod`) entry points are called** — Celeste's only use
of the core API is `FMOD.Studio.System.getLowLevelSystem()` (which is
`FMOD_Studio_System_GetLowLevelSystem`, a *studio* export) followed by
`system.getRaw()`, which is pure managed code, and then `FMOD_SDL_Register` on Linux
only.

The complete called set, with where it is called from:

| Entry point | Call site in Celeste |
|---|---|
| `FMOD_Studio_System_Create` | `Audio.Init` — via `CheckFmod`, **must return OK** |
| `FMOD_Studio_System_GetLowLevelSystem` | `Audio.Init` — result only used for `FMOD_SDL_Register` on Linux |
| `FMOD_Studio_System_Initialize` | `Audio.Init` — via `CheckFmod`, **must return OK** |
| `FMOD_Studio_System_SetListenerAttributes` | `Audio.SetListenerPosition` (listener 0) |
| `FMOD_Studio_System_Update` | `Audio.Update`, every frame — via `CheckFmod` |
| `FMOD_Studio_System_UnloadAll` | `Audio.Unload` — via `CheckFmod` |
| `FMOD_Studio_System_Release` | `Audio.Unload` — via `CheckFmod` |
| `FMOD_Studio_System_LoadBankFile` | `Audio.Banks.Load` ×7 files — via `CheckFmod`, **must return OK** |
| `FMOD_Studio_System_GetEvent` | `Audio.GetEventDescription`, `Audio.CreateSnapshot` |
| `FMOD_Studio_System_GetBus` | `Audio.BusPaused/BusMuted/BusStopAll` |
| `FMOD_Studio_System_GetVCA` | `Audio.VCAVolume` |
| `FMOD_Studio_Bank_LoadSampleData` | `Audio.Banks.Load` — return ignored |
| `FMOD_Studio_EventDescription_GetPath` | `Audio.GetEventName`, `Commands` debug cmd |
| `FMOD_Studio_EventDescription_CreateInstance` | `Audio.CreateInstance`, `Audio.CreateSnapshot`, `SoundSource.Play` |
| `FMOD_Studio_EventDescription_Is3D` | `Audio.CreateInstance`, `SoundSource.Play` |
| `FMOD_Studio_EventDescription_IsOneshot` | `SoundSource.Play` |
| `FMOD_Studio_EventDescription_LoadSampleData` | `Audio.GetEventDescription` (on every cache miss) |
| `FMOD_Studio_EventDescription_UnloadSampleData` | `Audio.ReleaseUnusedDescriptions` |
| `FMOD_Studio_EventDescription_GetInstanceCount` | `Audio.ReleaseUnusedDescriptions`, `Commands` |
| `FMOD_Studio_EventInstance_Start` | `Audio.Play/Loop/SetMusic/…`, `SoundSource.Play`, snapshots |
| `FMOD_Studio_EventInstance_Stop` | `Audio.Stop`, `Audio.EndSnapshot` |
| `FMOD_Studio_EventInstance_Release` | `Audio.Play` (fire-and-forget), `Audio.Stop`, `SoundSource.Update` |
| `FMOD_Studio_EventInstance_SetPaused` | `Audio.Pause/Resume`, `SoundSource.Pause/Resume` |
| `FMOD_Studio_EventInstance_GetPaused` | `SoundSource.Resume` |
| `FMOD_Studio_EventInstance_SetParameterValue` | everywhere (`Audio.SetParameter`, `SoundSource.Param`, …) |
| `FMOD_Studio_EventInstance_GetPlaybackState` | `Audio.IsPlaying`, `SoundSource.Update`/`InstancePlaying` |
| `FMOD_Studio_EventInstance_Set3DAttributes` | `Audio.Position` |
| `FMOD_Studio_EventInstance_GetDescription` | `Audio.GetEventName` |
| `FMOD_Studio_EventInstance_TriggerCue` | `CS00_Ending` (sustain-point release on the prologue music) |
| `FMOD_Studio_Bus_SetPaused` / `_GetPaused` | `Audio.PauseMusic/PauseGameplaySfx/PauseUISfx` |
| `FMOD_Studio_Bus_SetMute` | `Audio.BusMuted` |
| `FMOD_Studio_Bus_StopAllEvents` | `Audio.BusStopAll` |
| `FMOD_Studio_VCA_SetVolume` / `_GetVolume` | `Audio.MusicVolume`, `Audio.SfxVolume` |

### 4.1 Object paths Celeste hard-codes

```
bus:/music            bus:/music/stings     bus:/gameplay_sfx     bus:/ui_sfx
vca:/music            vca:/gameplay_sfx     vca:/ui_sfx
snapshot:/underwater  snapshot:/music_mains_mute
```

All nine exist in the decoded string table (§6.2), so `GetBus`/`GetVCA`/`GetEvent`
for them must succeed.

### 4.2 The `music.bank` memory problem

`Audio.Banks.Load` calls `bank.loadSampleData()` on every bank. `music.bank` alone
is **393 MB** and the Vita has ~340 MB usable. `FMOD_Studio_Bank_LoadSampleData`
must therefore be a **no-op that returns `FMOD_OK`** (the return value is ignored
anyway), with sample data streamed from disk on demand instead. Same for
`FMOD_Studio_EventDescription_LoadSampleData`, which `Audio.GetEventDescription`
calls on every cache miss.

Returning `FMOD_OK` without doing the named work is correct rather than dishonest
here: the contract "the samples are now resident" is replaced by "the samples are
reachable", which is what the game actually depends on. §7.1 lists all eleven
sites of that shape, and the check that keeps the list honest.

---

## 5. Semantics `fmodvita` does not reproduce

Recorded here so the boundary is explicit. Each item is either honestly degraded
(marked `/* DEGRADED: */` at the implementation site) or returns
`FMOD_ERR_UNIMPLEMENTED`. **§7 is the authoritative per-entry-point version of
this table**; what follows is the summary. `test/audit-disclosure.py` prints the
live inventory with real line numbers, and fails if any exported entry point
returns `FMOD_OK` from a body that does nothing.

| Feature | Decision |
|---|---|
| 3-D positioning / attenuation / panning curves | **DEGRADED.** `Set3DAttributes` and `SetListenerAttributes` are stored in full and readable back, but only the horizontal offset is used, as a pan over one screen width. There is **no distance attenuation**: Celeste's listener sits at `z = −345` with events at `z = 0`, so every event is ≥ 345 units away and any plausible authored min/max pair would silence the game. The authored curves live in parameter-automation chunks that are not decoded. See §7.3. |
| DSP effects (reverb, EQ, compressor, …) | **Not implemented.** Bus effect chains (`BEFX`/`PEFX`/`SEFX` chunks) are parsed as opaque. `FMOD_DSP_*` returns `FMOD_ERR_UNIMPLEMENTED`. |
| Snapshots | **DEGRADED.** A snapshot event instance is a real instance with no audio and no mixer overrides; `start`/`stop`/`getPlaybackState` behave correctly so `Audio.MusicUnderwater` and `music_mains_mute` do not desync, but the mix does not actually change. |
| Nested-event instruments | **Not implemented.** An event whose instrument is another event resolves to no wave and plays nothing. Four of 819 events are affected and all four are named in §6.4; three of them also drive a snapshot, which is the row above. |
| Parameter automation curves | **DEGRADED.** `SetParameterValue` stores the value per instance and it is readable back; nothing is automated from it, and an unknown parameter name cannot be distinguished from a real one. Parameter-driven multi-sound selection becomes the uniform random pick below. |
| Event timelines, transitions, sustain points | **DEGRADED.** `TriggerCue` is accepted and recorded (so `CS00_Ending` progresses) but there is no sustain point to release. |
| Multi-instrument round-robin / random playlists | **Implemented** (uniform random over the event's resolved wave set) — this is the one graph behaviour that is reconstructed, see §6.4. Exact for the 526 single-wave events and for genuine alternatives; wrong for the 289 multi-wave events whose entries are parameter-selected or layered. |
| Track layering | **Not implemented.** An instance drives exactly one mixer voice, so an event authoring several simultaneous tracks plays one of them. 31 of `music.bank`'s 60 events are affected; this is the largest remaining audio-fidelity gap (§6.4). |
| `CommandReplay`, live update, command capture | **Not implemented**, `FMOD_ERR_UNIMPLEMENTED`. `LIVEUPDATE` in `Initialize` is accepted and ignored. |
| Core API (`fmod`) | **Not implemented.** All 320 core exports return `FMOD_ERR_UNIMPLEMENTED`; they exist only so a lazy P/Invoke resolve cannot fail with `EntryPointNotFoundException`. `FMOD_System_Create` returns `FMOD_ERR_UNIMPLEMENTED`; `FMOD_Studio_System_GetLowLevelSystem` returns a non-NULL opaque token so `Audio.Init` can carry on. |

---

## 6. Bank container format (reverse-engineered from the user's banks)

`fmodvita` has to read the banks itself. Everything below was derived by inspecting
the user's own files; it is recorded because it is part of the contract between
`bank.c` and the data.

### 6.1 Outer container

A `.bank` is a RIFF file with form type `FEV `. Chunks are the usual
`{ char id[4]; u32 size; }` with `LIST` chunks carrying a 4CC form type. Word
padding applies. Top level:

```
RIFF 'FEV '
  'FMT '  8 bytes   -> u32 version = 0x67 (103), u32 = 0x63 (99)
  LIST 'PROJ'
    'BNKI' 32       -> bank GUID (16) + 3×u32 + u32 count
    LIST 'IBSS' … 'MODS'   (26 object lists, see below)
    'SNDH' 12       -> u16, u16, u32 fsbFileOffset, u32 fsbSize
    'STDT' n        -> string table (only non-empty in a .strings.bank)
    'STBL' 0
    'HASH' n
    'DEL ' 'MUTE' 'REFI'
  'SND ' n          -> zero padding, then the FSB5 at the absolute offset SNDH gives
```

Object lists and their per-entry chunk ids:

| LIST | Entry | Body chunk | Meaning |
|---|---|---|---|
| `EVTS` | `EVNT` | `EVTB` | event descriptions |
| `TLNS` | `TLNE`* | `TLNB` | timelines |
| `MODS` | `MODU` | `MODB` | timeline modules (sound/instrument placements) |
| `WAIS` | `WAIT` | `WAIB` | single-sound (wave) instruments |
| `MUIS` | `MUIT` | `MUIB`,`PLST` | multi-sound instruments + playlist |
| `EVIS` | `EVIT` | `EVIB` | nested-event instruments |
| `PRIS` | — | — | programmer instruments |
| `WAVS` | — | `WAV ` | wave assets → FSB5 subsound index |
| `IBSS`/`GBSS`/`MBSS`/`RBSS` | `IBUS`/… | `IBSB`,`GBSB`,`MBSB`,`BUS ` | mixer input/group/master/return buses |
| `VCAS` | — | — | VCAs |
| `SNAS` | `SNAP` | `SNAB` | snapshots |
| `PRMS`,`CTRS`,`CRVS`,`MPGS`,`PMLS` | — | `PRMB`,`CTRO`,`CURV`,… | parameters, controls, curves, parameter maps |
| `BEFX`,`PEFX`,`SEFX`,`SCFX` | — | `BEFB`,`PMEF`,… | effect chains |

`SNDH` gives the FSB5's **absolute file offset** and size directly, which is the
only thing `bank.c` needs from the `SND ` chunk.

### 6.2 `STDT` — the string table (fully decoded)

Present only in `Master Bank.strings.bank`. It is a case-folding radix trie plus a
GUID array plus a fragment blob. Layout, all little-endian:

```
u32  unknown (= 1)
u32  unknown (low 16 bits = 0x0BE5 = 3045 = number of u32 words in the record array)
     -- not relied on; the record/GUID/blob boundaries are derived by traversal
node[nrec]                 /* 8 bytes each */
    u32 w0:  bits 0..23  = byte offset of this edge's label in the fragment blob,
                           0xFFFFFF = no label (root, and the empty edge used when a
                           string is a proper prefix of another)
             bits 24..31 = tolower(first byte of the label), 0 = no label
    u32 w1:  bits 0..23  = childCount ? index of first child node : string index
             bits 24..31 = childCount (0 => this node terminates a string)
u32  padding
FMOD_GUID guid[nstr]       /* 16 bytes each, sorted ascending by the raw bytes,
                              index-parallel to the string index in w1 */
u16  padding
char blob[]                /* NUL-terminated label fragments, in trie pre-order */
```

Derivation used by `bank.c` (self-validating, no magic constants):

1. `nrec` = 1 + max node index reachable from node 0; `nstr` = 1 + max string index.
2. `guidBase = recordBase + nrec*8 + 4`; `blobBase = guidBase + nstr*16 + 2`.
3. Validate: for every node with a label, `blob[off-1] == 0` (or `off == 0`) and
   `tolower(blob[off]) == w0>>24`. If validation fails the table is rejected with
   `FMOD_ERR_FILE_BAD` rather than guessed at.

The label byte is `tolower`'d, which is why FMOD path lookup is case-insensitive
and why the reconstructed path for `bank:/music` comes back as `bank:/Music` — the
`'m'`/`'M'` edge is shared and keeps the first-authored casing. Lookup must
therefore compare case-insensitively (ASCII only — `tolower` here is `+32` for
`A`–`Z`, nothing else; `'_' | 0x20` would be wrong).

Verified against the user's `Master Bank.strings.bank`: 1522 nodes, **996 strings,
all distinct**, blob at `0x6F76`, GUID array at `0x3134`. Breakdown:
810 `event:/`, 118 `bus:/`, 58 `snapshot:/`, 7 `bank:/`, 3 `vca:/`. Every one of the
nine paths in §4.1 resolves exactly.

### 6.3 `FSB5` sample container

At the offset `SNDH` gives. Version 1 header is 60 bytes:

```
char magic[4] = "FSB5"; u32 version = 1; u32 numSamples; u32 sampleHeadersSize;
u32 nameTableSize; u32 dataSize; u32 mode; u8 zero[8]; u8 hash[16]; u8 dummy[8];
```

`mode = 15` = Vorbis for all six Celeste banks. Sample headers follow, then the
name table (`u32 offsets[numSamples]` then NUL-terminated names, offsets relative
to the name-table base), then the sample data.

Sample header — one `u64`, then optional chunks:

```
u64 v:  bit0        hasChunks
        bits 1..4   frequency index (1:8000 2:11000 3:11025 4:16000 5:22050
                                    6:24000 7:32000 8:44100 9:48000 10:96000)
        bits 5..6   channels - 1
        bits 7..34  dataOffset / 16
        bits 34..63 sample count (frames)
u32 chunk: bit0 hasNext, bits 1..24 size, bits 25..31 type
           type 1 CHANNELS, 2 FREQUENCY, 3 LOOP, 6 XMASEEK, 7 DSPCOEFF,
                9 ATRAC9CFG, 10 XWMADATA, 11 VORBISDATA, 13 (undocumented, 4-byte float
                — observed as a peak/gain value)
```

Celeste's banks: all 48 000 Hz, mono or stereo, `VORBISDATA` = `u32 crc32` followed
by a seek table of `u32 pairs {granulePos, byteOffset}`.

### 6.4 Event → sample resolution

Every object chunk begins with its own 16-byte GUID, and cross-references are
stored as raw 16-byte GUIDs embedded at layout-dependent offsets that are *not*
documented anywhere. `bank.c` therefore builds the reference graph by **GUID
scanning**: index every object by its leading GUID, then scan for 16-byte windows
that match a known object GUID. A false positive requires a random 128-bit
collision, so this is exact in practice, and it needs no knowledge of the
individual struct layouts.

An event's wave set is then a breadth-first search from its `EVTB` GUID, collecting
every `WAV ` object reached. `WAV ` is 30 bytes:
`GUID(16), u32 (=12), u16, u32 subsoundIndex, u32`.

#### An object is its enclosing `LIST`, not its body chunk

The scanned region is the thing this got wrong for a long time, so it is worth
stating precisely. Objects in the `PROJ` metadata are **not** self-contained
chunks. Each one is wrapped in its own singular `LIST`, and its data is spread
across siblings inside that wrapper:

```
LIST MUIS                      <- the set of multi-instruments
  LCNT
  LIST MUIT                    <- ONE multi-instrument
    MUIB   16 bytes            <- nothing but its own GUID
    PLST   variable            <- the playlist: GUID + weight per entry
    INST   123 bytes           <- placement, and the GUID of its output bus
    LIST PRPS                  <- property overrides
```

`MUIB` is *only* its GUID. A multi-instrument's entire playlist lives in the
`PLST` **sibling**, and each playlist entry names a `WAIB`, which in turn is
`GUID(16) + the GUID of its WAV`. Scanning only the body chunk therefore walks
`EVTB → … → MUIB` and stops dead. Measured over the user's six banks, that cost
**176 of 819 addressable non-snapshot events (21.5%)** their entire wave set —
including `event:/char/madeline/footstep`, `event:/char/badeline/handhold`,
`event:/char/oshiro/boss_charge` and `event:/game/03_resort/door_wood_open`.

So `FV_Object` carries `scanOff`/`scanLen` — the payload of the enclosing `LIST`
— and `build_edges()` scans that. One list in the format breaks the
one-object-per-`LIST` rule: `LIST WAVS` holds all N `WAV ` chunks flat. Scanning
it per wave would make every wave reference every other (N² edges, N = 3464 in
`sfx.bank`), so `restrict_scan_ranges()` counts objects per enclosing `LIST` and
demotes any list holding more than one back to body-only scanning.

The recognised chunk families are `EVTB SNAB WAV IBSB GBSB MBSB VCAB TLNB MODB
WAIB MUIB EVIB PRIB TRNB PMLB PRMB BEFB SNDB MPGB SPIB RBSB SEFB`. `RBSB` (return
bus) and `SEFB` (send effect) are classed `FV_OBJ_OTHER`, not `FV_OBJ_BUS`, so a
return can be walked through without winning an event's output-bus race.

#### Snapshots occupy two objects, only one of which is addressable

A snapshot is an event description as far as the API is concerned
(`System_GetEvent("snapshot:/underwater")` returns one), but in the bank it is
**two** objects with **different** GUIDs:

* an `EVTB` whose leading GUID is the one in the string table, i.e. the object
  that carries the `snapshot:/…` path; and
* a `SNAB` holding the snapshot-specific mixer overrides, whose GUID is **not**
  in the string table at all.

Measured on `Master Bank.bank`: 69 `EVTB` + 58 `SNAB` = 127 objects of event kind,
of which 58 `EVTB` carry `snapshot:/` paths, 11 carry `event:/` paths, and all 58
`SNAB` are pathless. `EVTB` and `SNAB` GUID sets are disjoint (verified).

The consequence for the ABI: **an object is only an addressable event description
if its GUID is in the string table.** `bank.c` builds an `FV_EventInfo` for every
`EVTB`/`SNAB`, so its `eventCount` is the raw object count; `studio_api.c` filters
on `stringIndex >= 0` in `Bank_GetEventCount`/`GetEventList` and in
`System_GetEvent`, so the pathless `SNAB` bodies are never exposed. Getting this
wrong would double-count every snapshot.

#### Verified per-bank numbers

Measured by `test/host_bank_test.c` against the user's own banks (§8). `raw` is
`bank.c`'s object count, `addressable` is what the ABI exposes.

`addressable` is what the ABI exposes; `→ wave` counts non-snapshot events that
resolve to at least one wave. The `body-only` column is what the same code
produced before the enclosing-`LIST` fix above, kept because the size of that gap
is the main reason to trust the current numbers over an earlier draft's.

| bank | raw | addressable | events | snapshots | → wave | body-only | FSB5 samples | samples reached |
|---|---|---|---|---|---|---|---|---|
| `Master Bank` | 127 | 69 | 11 | 58 | **11** | 9 | 15 | 15 / 15 (100%) |
| `ui` | 106 | 105 | 104 | 1 | **104** | 93 | 150 | 150 / 150 (100%) |
| `sfx` | 608 | 527 | 506 | 21 | **504** | 374 | 3464 | 3464 / 3464 (100%) |
| `music` | 104 | 70 | 60 | 10 | **60** | 60 | 647 | 647 / 647 (100%) |
| `dlc_music` | 27 | 16 | 13 | 3 | **13** | 13 | 34 | 34 / 34 (100%) |
| `dlc_sfx` | 162 | 135 | 125 | 10 | **123** | 94 | 659 | 659 / 659 (100%) |
| **total** | | **922** | **819** | **103** | **815** | 643 | **4969** | **4969 (100%)** |

The last column is the oracle, not the decoration: **every FSB5 sample in every
bank is reachable from at least one event.** No authored content is orphaned by
the walk. Under body-only scanning that figure was 60.0 / 61.3 / 61.6 / 100 /
100 / 58.4 % — which is how a 21.5% silence rate hid behind per-bank counts that
had been fitted to the parser's own output. `test/host_bank_test.c` asserts the
100% directly, so the gap cannot come back unnoticed.

Four non-snapshot events out of 819 still resolve to no wave, and all four were
checked individually — they reach only snapshots and/or nested events, and none
has a matching sample anywhere in the banks:

| event | bank | what it reaches instead |
|---|---|---|
| `event:/state/underwater` | `sfx` | 1 snapshot, 1 nested event |
| `event:/state/cafe_computer_active` | `dlc_sfx` | 1 snapshot, 1 nested event |
| `event:/new_content/timeline_bubble_to_remembered` | `dlc_sfx` | 3 snapshots, 4 nested events |
| `event:/game/09_core/final_heart_get` | `sfx` | nothing; no sample of that name exists in any bank |

These are named individually in the harness's expectation table, so a *new*
silent event fails the run instead of hiding inside a tolerance. They are still
a real limitation: nested-event instruments are not played and snapshots apply no
mixer overrides (§5), so these four events do nothing at all.

#### Output-bus resolution

**Every non-snapshot description in every bank resolves an output bus — count
zero, in all six.** An earlier draft claimed 17 unresolved in `Master Bank`; that
was wrong. All 17 of those bus-less `Master Bank` descriptions are snapshots, and
snapshots have no output bus of their own. Re-measured, split by kind:

| bank | snapshots with no bus | **events** with no bus |
|---|---|---|
| `Master Bank` | 3 | **0** |
| `ui` | 1 | **0** |
| `sfx` | 21 | **0** |
| `music` | 10 | **0** |
| `dlc_music` | 3 | **0** |
| `dlc_sfx` | 10 | **0** |

So `Bus_SetPaused`/`SetMute` and VCA volume reach every audible event in the
game. The harness check that used to cover this asserted `nobus <= snapshots`,
which passes identically whether the bus-less descriptions are snapshots or
audible events — it could not detect the condition its own message named. It now
counts the two separately and requires the event count to be zero.

The resolved buses are specific, not generic: `event:/char/madeline/footstep` →
`bus:/gameplay_sfx/char/madeline`, `event:/game/03_resort/door_wood_open` →
`bus:/gameplay_sfx/game/chapters/03_resort`, `event:/music/lvl1/main` →
`bus:/music/tunes/mains/lvl1`.

#### Spot checks

All confirmed by `test/host_bank_test.c`, which requires **every** wave of the
event to match, not just the first — checking only `waves[0]` would pass an
over-connected graph that had picked up a neighbouring event's samples, which is
the failure mode on the other side of this fix.

| event | waves | every sample named |
|---|---|---|
| `event:/ui/main/postcard_ch3_in` | 1 | `ui_main_postcard_ch3_in` |
| `event:/ui/postgame/crystal_heart` | 1 | `ui_postgame_crystalheart` |
| `event:/ui/world_map/whoosh/700ms_forward` | 3 | `ui_world_whoosh_0700ms_forward_0*` |
| `event:/char/madeline/footstep` | 221 | `char_mad_foot_*` |
| `event:/char/badeline/handhold` | 5 | `char_bad_handhold_all_0*` |
| `event:/game/03_resort/door_wood_open` | 4 | `game_03_door_wood_open_0*` |
| `event:/music/lvl1/main` | 3 | `mus_lvl1_main_*` (perc / synths / piano) |

Note the whoosh row: the sample names are zero-padded (`0700ms`) where the event
path is not (`700ms`), so that pair also guards against anyone "fixing" wave
resolution by matching on names instead of walking the graph.

The 221 footstep waves are not over-connection — they are the real set, one group
per surface (`char_mad_foot_00_dirt_*` … `char_mad_foot_10_wetgrass_*`), selected
at run time by the `surface_index` parameter. Every one of the 221 shares the
`char_mad_foot_` prefix; nothing from another event leaks in.

#### What the wave set still does not give

The ordering, layering, loop regions, per-module volume/pitch and parameter
conditions the timeline encodes are **not** decoded. An event that authors five
layered stems and an event that authors five random one-shots look identical to a
GUID-graph BFS. `bank.c` records the set; `studio_api.c` picks **one entry
uniformly at random** per instance (marked `DEGRADED` at its selection site).

Measured over the 815 events that resolve:

| | events | playback |
|---|---|---|
| exactly one wave | **526** | exact |
| more than one wave | **289** | one picked at random |

For the 526 single-wave events — most of Celeste's SFX — this is exactly right.
For the other 289 the consequences differ in kind, and the fix for the two is
different work:

* **Alternatives** (a multi-instrument playlist: 5 `door_wood_open` takes) —
  random choice is what FMOD does too, so this is *correct*.
* **Parameter-selected groups** (`footstep`'s 221 waves across 11 surfaces) —
  random choice plays the wrong surface. Correcting it needs the parameter →
  playlist-condition mapping in the `PRMB`/`CTRL`/`CURV`/`MAP` chunks, which are
  not decoded.
* **Layers** (`event:/music/lvl1/main`'s perc + synths + piano) — random choice
  plays one stem where three should sound together. **31 of `music.bank`'s 60
  events are multi-wave**, so this is audible throughout the game. Correcting it
  needs per-track grouping in `FV_EventInfo` and more than one voice per
  instance, and is the single largest remaining audio-fidelity item.

### 6.5 FSB5 Vorbis and the missing setup packet

FSB5 Vorbis data is **headerless**: each packet stream omits the three Vorbis
header packets. The `VORBISDATA` chunk stores only a `crc32` that identifies which
setup (codebook) packet FMOD's own encoder used; the packet itself lives inside
FMOD's binary, not in the bank. There is no way to derive it from the crc32.

`fsb5.c` therefore:

* synthesises the **identification** packet from the FSB5 metadata (channels, rate,
  blocksizes) and an empty **comment** packet — both fully determined; and
* looks the **setup** packet up in a registry keyed by crc32
  (`fsb5_register_vorbis_setup`). The registry must be populated at startup from a
  sidecar file staged next to the banks by the packaging step, extracted from the
  **user's own** FMOD library. Nothing is redistributed.
* If the crc32 for a sample is not registered, decoding fails with
  `FMOD_ERR_FORMAT`. It does not silently produce silence.

Celeste's banks use very few distinct setup packets (one per channel count /
quality). Over all 4969 samples in the user's six banks exactly two are needed:
`0xC55EFA16` (mono 48 kHz) and `0xA4F666FC` (stereo 48 kHz). Channel count and crc
correlate perfectly, with no exceptions.

#### Where the setup packets live, and the blocksizes

Located in the user's own `fmod64.dll` (FMOD 1.10.x, PE32+). `.rdata` holds a table
of 32-byte records:

```
struct { void *packet;      /* 8 bytes, VA -- needs the PE section table  */
         uint32 size;
         uint32 crc32;
         uint8  reserved[16]; }   /* always zero */
```

`test/extract_vorbis_setup.py` walks it, but **validates every candidate record
rather than trusting a fixed offset**: the pointer must resolve through the section
table to a file offset whose first seven bytes are `0x05 "vorbis"`, which is how a
Vorbis setup packet always begins. In the user's library this finds **32 packets**
(2182–5824 bytes each), including both crcs Celeste needs.

The **blocksizes are `256` short / `2048` long.** Be precise about where that
comes from, because it is the one number here that is not read out of the user's
data: they are **hardcoded constants** in `test/extract_vorbis_setup.py`
(`BLOCKSIZE_SHORT`/`BLOCKSIZE_LONG`), written into the sidecar, and applied
uniformly to all 32 extracted packets. Nothing in the bank or in FMOD's record
table states them — they belong to the Vorbis identification packet, which
`fsb5.c` synthesises. `fsb5.c` only validates them structurally (power of two,
64…8192, short ≤ long).

What justifies the constants is downstream, not upstream:
`test/host_decode_test.c` decodes every sample and compares the decoded frame
count against the FSB5 sample table. A wrong blocksize pair changes the decoded
length, and all 150 `ui.bank` samples match exactly.

And the coverage is total, which the "2 of 32 packets are exercised" framing
undersells: **all six banks together need only two distinct setup crcs across all
4969 samples** — `0xC55EFA16` (mono, 3983 samples) and `0xA4F666FC` (stereo, 986)
— and the 150-sample `ui.bank` decode exercises both. So the blocksizes are
decode-verified for 100% of what Celeste needs, not for a sample of it. The
remaining 30 extracted packets are staged for robustness and are never used.

Sidecar format (`FVVS`, little-endian), read by `vorbis_setup.c`:

```
 0  char   magic[4] = "FVVS"
 4  u32    version  = 1
 8  u32    count
12  entry[count]:  u32 crc32, u32 blocksizeShort, u32 blocksizeLong,
                   u32 packetLen, u8 packet[packetLen]
```

The reader rejects any entry whose packet does not begin `0x05 "vorbis"`, and a
missing or malformed sidecar is an error, never a silent fallback to silence.

#### Packaging requirement (open blocker)

`fmod_vorbis_setup.bin` must be generated on the user's machine from the user's
own FMOD library and staged **in the same directory as the banks**, because
`fv_load_vorbis_setup_sidecar()` derives its path from whichever bank path the
game hands it. Nothing is redistributed: the sidecar is built from files the user
already owns.

As of this revision `tools/package.py` contains **no reference to the sidecar**,
so a package built today ships without it and the game runs completely mute (it
does not abort — see §3.1). The step needed is:

```
python3 src/fmodvita/test/extract_vorbis_setup.py         <user's fmod64.dll>  <staging>/Content/FMOD/Desktop/fmod_vorbis_setup.bin
```

`tools/package.py` is outside `src/fmodvita`, so this document records the
requirement rather than implementing it.

#### Lifetime: the registry is dropped on `System_Release`

`FMOD_Studio_System_Release` calls `fsb5_registry_free()`, which frees every
registered setup packet. Anything that guards the sidecar load on "have we tried
before" therefore breaks re-initialisation permanently — and `Audio.Unload` →
`UnloadAll` + `Release` followed by a fresh `Audio.Init` is a real Celeste path
(Everest reload, language change). The guard is the registry's **actual
contents**:

* `fsb5_vorbis_setup_count() > 0` → nothing to do;
* empty → load again, so a re-initialised system repopulates it;
* a failed path is memoised so six banks in a sidecar-less directory log once
  rather than six times, and `fv_vorbis_setup_forget()` clears that memo. It is
  called next to `fsb5_registry_free()`.

`FMODVita_LoadVorbisSetupFile` remains available to load an explicit path with no
guard at all.

---

## 7. Implementation status, entry point by entry point

`src/fmodvita` defines **all 491 FMOD-namespace symbols** (320 `fmod` + 169
`fmodstudio` + 2 `fmodvita` extensions), because Mono resolves a P/Invoke lazily
on first call: a missing symbol becomes an `EntryPointNotFoundException` at an
arbitrary later moment rather than a clean startup failure.

`libfmodvita.a` exports **534** `T` symbols, not 491. The other 43 are internal
helpers that cross a translation unit and therefore cannot be `static`
(`util.c` → everything, `fsb5.c` → `bank.c`, `mixer.c` → `studio_api.c`). They
are namespace-collision surface at the final link, and the mitigation is that
every one of them carries an `fv_` or `fsb5_` prefix.
`test/audit-symbols.sh` fails if an unprefixed non-FMOD symbol ever appears, and
also checks the export list against the FMOD names in the user's own
`Celeste.exe`.

Every FMOD entry point falls into exactly one of four categories, and each of the
middle two is marked in the source so the inventory can be generated rather than
maintained by hand (`test/audit-disclosure.py`).

**Real** — implemented against decoded bank data or actual mixer state.
**`NO-OP`** — returns success or a fixed answer without doing the named work,
because in this design the named work is genuinely empty (§7.1). Eleven sites.
**`DEGRADED`** — does something useful but not what FMOD would do, or answers from
a heuristic rather than decoded data (§7.3). Fourteen sites.
**Refused** — returns a real `FMOD_ERR_UNIMPLEMENTED` (§7.4).

Nothing returns `FMOD_OK` for work it did not do outside the eleven `NO-OP` sites,
and that is checked rather than asserted: `audit-disclosure.py` exits non-zero if
any exported entry point returns `FMOD_OK` from a body that only validates its
arguments.

### 7.1 Returns success or a fixed answer without doing the named work

There are **eleven** such sites, not one — an earlier draft of this document said
"the one exception" and cited two line numbers that pointed at unrelated
functions. To stop that recurring, this list is no longer written by hand. Each
site carries a `/* NO-OP: … */` marker in the source, and
`test/audit-disclosure.py` extracts them with their real line numbers:

```
$ python3 test/audit-disclosure.py
```

Its `SILENT STUBS` section is the check that matters: it finds any **exported**
entry point whose body is nothing but argument validation and `return FMOD_OK`
with no marker, and exits non-zero if there are any. There are currently none.

The eleven fall into three groups, and in every one of them the named work is
genuinely empty in this design rather than skipped:

**Sample residency (6 sites).** `Bank_LoadSampleData`, `Bank_UnloadSampleData`,
`EventDescription_LoadSampleData`, `EventDescription_UnloadSampleData`,
`Bank_GetSampleLoadingState`, `EventDescription_GetSampleLoadingState`.
`music.bank` alone is 393 MB against ~340 MB of usable RAM (§4.2), so residency is
impossible; everything streams from disk. "The samples are now resident" is
replaced by "the samples are reachable", which is what the game depends on, and
the state getters report `LOADED` because a caller polling for `LOADED` would
otherwise spin forever. `EventDescription_LoadSampleData` is on Celeste's real
call path — `Audio.GetEventDescription` calls it on every cache miss — so its
return value has to be `FMOD_OK`.

**Nothing queued to flush (2 sites).** `System_FlushCommands` and
`System_FlushSampleLoading`. Every entry point here executes synchronously and
nothing is ever preloaded, so there is no command queue and no async load.

**Fixed answers that are factually true of this implementation (3 sites).**
`Bank_GetLoadingState` → `LOADED` (bank loading is synchronous, so a live handle
is never in another state); `EventDescription_IsStream` → true (nothing is ever
resident); `EventInstance_IsVirtual` → false (there is no virtual-voice tier —
`fv_mixer_start` refuses when all 24 voices are busy rather than virtualising).

Distinguish these from §7.3's `DEGRADED` sites, which *guess*
(`Is3D`, `IsOneshot`) rather than report an empty operation.

### 7.2 Real

| Area | Notes |
|---|---|
| `System_Create` / `Initialize` / `Release` / `Update` | `Create` enforces `headerversion == 0x00011014` and returns `FMOD_ERR_HEADER_MISMATCH` otherwise. `Update` reaps finished voices and destroys released instances. |
| `System_LoadBankFile` | Real parse. Adopts the string table when the `.strings` bank arrives and re-links every already-loaded bank — Celeste loads `Master Bank.bank` **before** `Master Bank.strings.bank`, so without the re-link the master bank's events would never resolve a path. |
| `System_GetEvent` / `GetBus` / `GetVCA` / `GetBank` (+ `…ByID`) | String-table lookup, case-insensitive, `{guid}` strings also accepted. Returns exactly `FMOD_ERR_EVENT_NOTFOUND` when absent — anything else makes `Audio.GetEventDescription` throw. |
| `System_LookupID` / `LookupPath` / `ParseID` | Real, from the string table. |
| `System_GetBankCount` / `GetBankList`, `Bank_GetEventCount` / `GetEventList` / `GetBusCount` / `GetBusList` / `GetVCACount` / `GetVCAList` / `GetStringCount` / `GetStringInfo` / `GetID` / `GetPath` / `Unload` | Real. Lists filter to addressable objects (§6.4) and return `FMOD_ERR_TRUNCATED` on a short buffer. `GetVCACount`/`GetVCAList` used to refuse; they are real now that `VCAB` is decoded (§7.3). |
| `EventDescription_GetID` / `GetPath` / `IsSnapshot` / `CreateInstance` / `GetInstanceCount` / `GetInstanceList` / `ReleaseAllInstances` / `Get`+`SetUserData` | Real. |
| `EventDescription_IsStream` | Real, and always true: nothing is ever resident. |
| `EventInstance_Start` / `Stop` / `Release` / `GetPlaybackState` / `Get`+`SetPaused` / `Get`+`SetVolume` / `Get`+`SetPitch` / `GetDescription` / `IsVirtual` / `Get`+`SetUserData` | Real against mixer voice state. `Release` follows FMOD's deferred-destroy semantics, which Celeste's `Audio.Play` (`start()` then `release()`) depends on. `IsVirtual` is really always false — the mixer has no virtual tier. |
| `Bus_GetID` / `GetPath` / `Get`+`SetVolume` / `Get`+`SetPaused` / `Get`+`SetMute` / `StopAllEvents` | Real, and they reach live voices: an instance's gain and pause state are recomputed as the product over every instantiated bus that contains its output bus path, so `bus:/music` correctly covers `bus:/music/stings`. `bus:/` is treated as the master bus. |
| `VCA_GetID` / `GetPath` / `Get`+`SetVolume` | Real storage, applied through the mapping in 7.3. |
| `System_FlushCommands` / `FlushSampleLoading` | Genuinely `FMOD_OK`: every call is synchronous, so there is never a queue to flush. Listed as `NO-OP` in §7.1 rather than here, because they do no work — the work is empty. |

### 7.3 DEGRADED, and exactly what is lost

| Behaviour | What is done instead | What is lost |
|---|---|---|
| Looping, and `EventDescription_IsOneshot` | A heuristic on the event path: `event:/music/…`, `event:/env/amb/…`, or a name containing `_loop`, `_idle` or `/amb` loops; everything else is one-shot. | The authored loop regions and sustain points live in the timeline chunks `bank.c` does not decode. A wrong answer is audible. The heuristic covers all 60 `music.bank` events and the ambience beds. `SoundSource` only uses `IsOneshot` to decide whether to auto-release a stopped instance, so an over-eager "one-shot" costs at most an early release of something already silent. |
| ~~VCA → bus routing~~ **now real** | Decoded from the `VCAB` chunk, not guessed. See the note under this table. | *(was: `vca:/x` controls `bus:/x`)* |
| 3-D positioning, and `EventDescription_Is3D` | `Is3D` returns true for every non-snapshot event. `Set3DAttributes` is stored in full and readable back, but only `position.x` reaches the mixer, as a pan over one screen width (320 units) with `L=√(1−t)`, `R=√(1+t)` clamped to unity. **No distance attenuation at all.** | Celeste puts the listener at `z = −345` and its events at `z = 0`, so every event is ≥ 345 units away; applying any plausible authored min/max distance pair to those numbers would silence the entire game. Distance is therefore ignored deliberately. Velocity, orientation, cones and the authored rolloff curves are not modelled. `Is3D` guesses "yes" because Celeste only supplies a position for world-space sounds, so a false positive costs nothing while a false negative would flatten all positional audio to dead centre. |
| Multi-sound events | One entry is chosen uniformly at random per instance from the resolved wave set. | Playlist ordering, layering and parameter-driven selection (§6.4). Exact for the **526** single-wave events; the other **289** get a random pick, which is correct for alternatives, wrong-surface for parameter-selected groups, and one-stem-of-N for the **31 of 60** `music.bank` events that are layered. |
| `EventInstance_Set`/`GetParameterValue` (by name) | Value is stored per instance and reads back. `Set` returns `FMOD_OK` for any name. | The authored parameter list is in the `PRMB`/`CURV` chunks, so an unknown name cannot be told from a real one, and **nothing is automated from the value**. Celeste ignores this call's result. |
| Snapshots | A snapshot instance is a real instance with no audio that reports `PLAYING` until stopped. | The mixer overrides it names are not applied, so the mix does not actually change. It behaves correctly as an object so `Audio.MusicUnderwater` and `snapshot:/music_mains_mute` do not desync from the game's own state. |
| `EventInstance_TriggerCue` | Accepted and counted. | There is no sustain point to release, because there is no timeline. `CS00_Ending` progresses rather than failing. |
| `EventInstance_Stop(ALLOWFADEOUT)` | A 20 ms mixer ramp. | Not the event's authored AHDSR release. `IMMEDIATE` is exact. |
| `System_Set`/`GetAdvancedSettings`, `Set`/`GetListenerWeight`, `SetNumListeners`, `EventInstance_Set`/`GetListenerMask` | Stored and reported back faithfully. | Nothing acts on them: only listener 0 pans, and there is no command queue or pool to size. |

#### VCA → bus routing is decoded now, not guessed

This used to be a leaf-name guess (`vca:/x` drives `bus:/x`) on the belief that
the `VCAS` list carried no decodable body. It does:

```
LIST VCAS
  LCNT
  LIST VCA
    VCAB   46..62 bytes   <- vca:/ path GUID at +0, then the bus:/ GUIDs it drives
```

`VCAB` is now an object kind (`FV_OBJ_VCA`), and `vca_decode_buses()` reads the
real mapping. Measured on `Master Bank`, which is the only bank of the six that
defines any VCA:

| VCA | buses it drives |
|---|---|
| `vca:/music` | `bus:/music` |
| `vca:/ui_sfx` | `bus:/ui_sfx` |
| `vca:/gameplay_sfx` | `bus:/gameplay_sfx`, **`bus:/Reverb_Dash_Assist`** |

The third is the one the guess got wrong: `vca:/gameplay_sfx` drives two buses,
and the old code only knew about one. (In practice the reverb bus carries no audio
here because there is no DSP graph, so the audible difference today is nil — but
the data was there and the code was guessing at it.)

`VCAB` is kept a distinct kind from `FV_OBJ_BUS` so it cannot win an event's
output-bus race in `resolve_event()`; recognising it changes not one event's
resolved bus, verified by diffing all 922 descriptions with and without.
The leaf-name guess survives only as a fallback for a VCA with no `VCAB`, and
logs a line saying so.

### 7.4 Refused with `FMOD_ERR_UNIMPLEMENTED`

Counted from the sources by `test/audit-disclosure.py`: **321** in `core_api.c`
(320 entry points, all routed through the one `fv_core_unimpl()` helper) and
**62** in `studio_api.c` (was 64 before `Bank_GetVCACount`/`GetVCAList` became
real). None of them fakes a success, and none writes to an
out-parameter on the failure path.

* **The entire core API** — all 320 `fmod` exports. Celeste calls none of them.
  `System_GetLowLevelSystem` hands back a non-NULL opaque token so `Audio.Init`
  carries on, and every `FMOD_System_*` call on it refuses.
* **`CommandReplay` (22) plus `System_StartCommandCapture` /
  `StopCommandCapture` / `LoadCommandReplay`** — journalling every API call with a
  stable handle↔index mapping. No valid handle can exist, so `CommandReplay_IsValid`
  returns false.
* **`ParameterInstance` (4) and `EventInstance_GetParameter`/`GetParameterByIndex`/
  `GetParameterCount`, `EventDescription_GetParameter`/`GetParameterByIndex`/
  `GetParameterCount`** — these describe the event's *authored* parameter list, and
  reporting a count of 0 would assert that Celeste's events have no parameters,
  which is false. Set/get by name works; index space does not.
* **`*_SetCallback` (system, description, instance)** — storing a callback that
  never fires is worse than refusing it: a caller waiting for `STOPPED`,
  `TIMELINE_MARKER` or `CREATE_PROGRAMMER_SOUND` would wait forever with no
  indication why.
* **`EventDescription_GetLength` / `GetMinimumDistance` / `GetMaximumDistance` /
  `GetSoundSize` / `HasCue` / `GetUserProperty*`, `EventInstance_Get`/`SetProperty` /
  `Get`/`SetReverbLevel` / `Get`/`SetTimelinePosition`** — every one of these
  reports authored data in chunks that are not decoded. Handing back a plausible
  number would be a different quantity wearing this one's name.
* **`Bus_GetChannelGroup` / `LockChannelGroup` / `UnlockChannelGroup`,
  `EventInstance_GetChannelGroup`, `System_GetSoundInfo`** — these return core
  objects, and the core API does not exist.
* **`System_GetCPUUsage` / `GetBufferUsage` / `ResetBufferUsage`** — nothing
  measures its own CPU time or has a command queue; zeros would read as "idle".
* ~~**`Bank_GetVCACount` / `GetVCAList`**~~ — **no longer refused.** These are
  real as of the `VCAB` decode (§7.3). The old justification ("the `VCAS` list has
  no per-entry body chunk `bank.c` recognises") was wrong: it has `VCAB`, in the
  same shape as the bus chunks that were already handled.
* **`System_LoadBankMemory` / `LoadBankCustom`** — `bank.c` and `fsb5.c` stream from
  a file descriptor precisely so a 393 MB bank never has to be resident.
  `LoadBankFile` with `DECOMPRESS_SAMPLES` is refused for the same reason.

### 7.5 Handle lifetime

`FMOD.HandleBase` is a raw pointer that C# compares and hashes, is never
finalized, and frees nothing (§2.2). Celeste caches event descriptions **forever**
(`Audio.cachedEventDescriptions` is only ever pruned, never cleared, including
across `unloadAll`) and releases event instances the instant it starts them. So:

* **Systems, banks, descriptions, buses and VCAs are allocated once and their
  structs are never freed** — only their payload is freed and their tag set to
  dead. All are bounded (7 banks, ≤ 868 addressable descriptions, ~120 buses, 3
  VCAs), so a stale pointer from the game reliably reports
  `FMOD_ERR_INVALID_HANDLE` instead of reading freed memory. This is what makes
  Celeste's cache surviving `unloadAll` safe rather than a use-after-free.
* **Event instances are unbounded over a session**, so each is split into an 8-byte
  handle cell that is never freed or reused plus a body that is freed when the
  instance dies. A stale instance pointer stays safe to dereference for the life of
  the process, and can never be silently recycled into a *different* live sound —
  which would let a stale `setParameterValue` or `stop()` hit the wrong voice. The
  cost is 8 bytes per instance ever created, and a note is logged at 100 000.

### 7.6 Threading

Celeste drives the whole Studio API from its main thread, and the mixer thread
never touches a Studio object — it only reads the scalar voice parameters
`mixer.c` owns, published by a single store. So `studio_api.c` takes no lock. A
caller driving it from two threads would corrupt the object lists; that is a caller
bug, not a race being hidden.

### 7.7 Audio output timing

`mixer.c` owns one `sceAudioOut` BGM port: 48 kHz, stereo, S16, grain 1024 frames
(≈21.3 ms), 24 voices. Volume is left at the port default, which
`psp2/audioout.h` documents as `SCE_AUDIO_OUT_MAX_VOL`, so no
`sceAudioOutSetVolume` call is needed.

`sceAudioOutOutput` is a **blocking** call: it returns once the *previously*
submitted buffer has drained, which means the buffer just submitted is still being
read by the hardware when the call returns. Writing the next block into that same
memory corrupts audio that has not played yet. The mix thread therefore rotates
**three** output buffers (`OUT_BUFFERS`) — never refilling the one in flight.
Three rather than two costs 4 KB and tolerates the first iteration, when there is
nothing queued to block on.

This was a real bug, not a hypothetical: the mixer single-buffered until the
revision that added §8.4. It is also the clearest illustration of why §8.3 calls
`mixer.c` unexercised rather than sound — no test would have caught it, and none
does now.

---

## 8. Verification

Compilation is necessary but proves nothing about the reverse-engineered container
work, so the layers that are pure data parsing — `bank.c`, `fsb5.c`,
`vorbis_setup.c`, `util.c` — are also built and run **on the host against the
user's own banks**. They touch nothing Vita-specific; their only I/O is through
`util.c`'s `open`/`read`/`lseek` wrappers. `mixer.c`, `core_api.c` and
`studio_api.c` need `psp2/audioout.h` and pthreads and are excluded, so a pass here
says the parsing and decoding are right, **not** that the ABI layer behaves.

```
src/fmodvita/test/run-host-test.sh          builds and runs both harnesses
src/fmodvita/test/host_bank_test.c          container + string table + event graph
src/fmodvita/test/host_decode_test.c        real Vorbis decode
src/fmodvita/test/extract_vorbis_setup.py   FVVS sidecar from the user's fmod64.dll
src/fmodvita/test/audit-disclosure.py       NO-OP / DEGRADED inventory + silent-stub check
src/fmodvita/test/audit-symbols.sh          archive exports vs Celeste.exe imports
```

### 8.1 Oracles vs regression locks

This distinction is the reason an earlier draft of §6.4 was wrong by a factor of
13, so it is now explicit in the harness's own comments.

A **regression lock** pins a number the code currently produces, so a change has
to be deliberate. It says nothing about whether the number is *right*. Every
per-bank count in §6.4 is one of these — and the previous version of the harness
hardcoded `sfx.bank`'s wave-resolution figure at 374 while 132 of its events were
silently failing to resolve, which asserted the bug as the expected answer.

An **oracle** is a property that is independently true of the data, fitted to
nothing. The harness now has four:

1. **Every FSB5 sample is reachable from some event** — 4969 / 4969 across the six
   banks. This is the check that catches a hole in the event→wave walk; under the
   old body-only scan it read 60–62% in four of the six banks.
2. **Every non-snapshot description resolves an output bus** — count zero, split
   from the snapshot count so the assertion can actually detect what it names.
3. **Every wave of a named event matches that event's sample-name prefix** — all
   221 of `footstep`'s, not just the first, so over-connection fails too.
4. **No exported entry point returns `FMOD_OK` from a body that only validates its
   arguments** — `audit-disclosure.py`, which exits non-zero if one appears.

### 8.2 Current status against the user's install

All **117** host checks pass, plus both audits.

* **String table**: 996 entries, 1522 trie nodes, none empty, kinds exactly
  810 `event:` / 58 `snapshot:` / 118 `bus:` / 3 `vca:` / 7 `bank:`. All nine paths
  Celeste hard-codes resolve. Lookup is case-insensitive; path→GUID→path round
  trips.
* **All six banks**: addressable-description, event, snapshot and FSB5 sample
  counts match §6.4; **815 of 819** events resolve to a wave, the four that do not
  are named individually, and **100% of samples in all six banks are reachable**.
* **Output bus**: zero audible events without one, in every bank.
* **VCA**: 3 `VCAB` chunks across all six banks, matching the 3 `vca:` string-table
  paths, each naming the bus of the same leaf name in its own body.
* **`music.bank` (393 MB)**: parses with a 391 MB sample area never read into RAM.
* **Vorbis decode**: all 150 `ui.bank` samples decode to finite, non-silent audio,
  and every decoded frame count matches the FSB5 sample table exactly — which is
  what pins the blocksizes to 256/2048 for both of the two crcs Celeste needs.
  Rewind is deterministic. A `music.bank` sample streams and decodes the same way.
* **Honest-failure contract**: with no setup packet registered,
  `fsb5_decoder_open` returns `FMOD_ERR_FORMAT`, never silence. A missing or
  bad-magic sidecar is an error.
* **Symbols**: `libfmodvita.a` exports 534 `T`; all 489 FMOD names referenced by
  the user's own `Celeste.exe` are present (`FMOD_SDL_Register` excluded on
  purpose, §1.1); all 43 internal helpers carry an `fv_`/`fsb5_` prefix.

Target build: all seven translation units compile clean for `arm-vita-eabi` with
`-Wall -Wextra` (Cortex-A9, armv7-a, NEON, hard float, `-mword-relocations`,
`-O2`), and `libfmodvita.a` links into a static ARM EABI5 executable that calls the
entry points Celeste uses, with **no strong undefined symbols**, resolving
libvorbis, libogg, pthreads and the Sce stubs.

### 8.3 What is still not verified

Nothing here has run on Vita hardware.

* **`mixer.c` has no automated coverage at all.** It cannot be host-tested as
  written because it opens a real `sceAudioOut` port. Reviewed, not exercised — and
  review did find a real defect in it (the single-buffer bug, §8.4), so do not read
  "reviewed" as "sound".
* **`studio_api.c` has no automated coverage.** The host harnesses deliberately
  exclude it (pthreads + psp2 headers). Its logic above `bank.c` — instance
  lifetime, bus gain products, the pan law, parameter storage — is reviewed only.
  `audit-disclosure.py` checks its *disclosure* discipline, not its behaviour.
* **Playback end to end has never happened.** No sound has been produced by this
  code on any target.

### 8.4 Defects found by review since the last revision

Recorded because both were in code this document previously described only as
"reviewed", and one of them would have been audible on the first boot.

* **The mixer single-buffered its output.** `sceAudioOutOutput` is documented as
  blocking until the *previously* submitted buffer has drained, so when it returns
  the hardware is still reading the buffer just handed to it. The mix thread wrote
  into that same buffer immediately, corrupting audio that had not played yet —
  continuously, on every block. It now rotates three buffers (`OUT_BUFFERS`).
* **Audio died permanently after any re-init.** `System_Release` calls
  `fsb5_registry_free()`, which drops every Vorbis setup packet, but the sidecar
  loader guarded on a file-static "have we tried once" flag that was never reset.
  So `Create → Initialize → LoadBankFile → UnloadAll → Release → Create →
  Initialize → LoadBankFile` left the registry empty, every `fsb5_decoder_open`
  returned `FMOD_ERR_FORMAT`, and the process had no audio for the rest of its
  life — with no error the game could see. Since `Audio.Unload` → `UnloadAll` +
  `Release` is a real Celeste call path (Everest reload, language change), this was
  reachable in normal play. The guard is now the registry's actual contents
  (`fsb5_vorbis_setup_count() > 0`), with a separate memo so a genuinely missing
  sidecar is still only logged once per attempt-path;
  `fv_vorbis_setup_forget()` is called next to `fsb5_registry_free()`.

---

## 9. Complete entry-point inventory

489 entry points. `Called` = reachable from vanilla `Celeste.exe` game code.
The managed declaration column is the verbatim decompiled `extern` line, which is
the authoritative marshalling description.

### FMOD.Channel  — `fmod`  (19 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Channel_SetFrequency(void *channel, float frequency)` | — | `RESULT FMOD_Channel_SetFrequency(IntPtr channel, float frequency);` |
| `FMOD_RESULT FMOD_Channel_GetFrequency(void *channel, float *frequency)` | — | `RESULT FMOD_Channel_GetFrequency(IntPtr channel, out float frequency);` |
| `FMOD_RESULT FMOD_Channel_SetPriority(void *channel, int priority)` | — | `RESULT FMOD_Channel_SetPriority(IntPtr channel, int priority);` |
| `FMOD_RESULT FMOD_Channel_GetPriority(void *channel, int *priority)` | — | `RESULT FMOD_Channel_GetPriority(IntPtr channel, out int priority);` |
| `FMOD_RESULT FMOD_Channel_SetChannelGroup(void *channel, void *channelgroup)` | — | `RESULT FMOD_Channel_SetChannelGroup(IntPtr channel, IntPtr channelgroup);` |
| `FMOD_RESULT FMOD_Channel_GetChannelGroup(void *channel, void **channelgroup)` | — | `RESULT FMOD_Channel_GetChannelGroup(IntPtr channel, out IntPtr channelgroup);` |
| `FMOD_RESULT FMOD_Channel_IsVirtual(void *channel, FMOD_BOOL *isvirtual)` | — | `RESULT FMOD_Channel_IsVirtual(IntPtr channel, out bool isvirtual);` |
| `FMOD_RESULT FMOD_Channel_GetCurrentSound(void *channel, void **sound)` | — | `RESULT FMOD_Channel_GetCurrentSound(IntPtr channel, out IntPtr sound);` |
| `FMOD_RESULT FMOD_Channel_GetIndex(void *channel, int *index)` | — | `RESULT FMOD_Channel_GetIndex(IntPtr channel, out int index);` |
| `FMOD_RESULT FMOD_Channel_SetPosition(void *channel, unsigned int position, FMOD_TIMEUNIT postype)` | — | `RESULT FMOD_Channel_SetPosition(IntPtr channel, uint position, TIMEUNIT postype);` |
| `FMOD_RESULT FMOD_Channel_GetPosition(void *channel, unsigned int *position, FMOD_TIMEUNIT postype)` | — | `RESULT FMOD_Channel_GetPosition(IntPtr channel, out uint position, TIMEUNIT postype);` |
| `FMOD_RESULT FMOD_Channel_SetMode(void *channel, FMOD_MODE mode)` | — | `RESULT FMOD_Channel_SetMode(IntPtr channel, MODE mode);` |
| `FMOD_RESULT FMOD_Channel_GetMode(void *channel, FMOD_MODE *mode)` | — | `RESULT FMOD_Channel_GetMode(IntPtr channel, out MODE mode);` |
| `FMOD_RESULT FMOD_Channel_SetLoopCount(void *channel, int loopcount)` | — | `RESULT FMOD_Channel_SetLoopCount(IntPtr channel, int loopcount);` |
| `FMOD_RESULT FMOD_Channel_GetLoopCount(void *channel, int *loopcount)` | — | `RESULT FMOD_Channel_GetLoopCount(IntPtr channel, out int loopcount);` |
| `FMOD_RESULT FMOD_Channel_SetLoopPoints(void *channel, unsigned int loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int loopend, FMOD_TIMEUNIT loopendtype)` | — | `RESULT FMOD_Channel_SetLoopPoints(IntPtr channel, uint loopstart, TIMEUNIT loopstarttype, uint loopend, TIMEUNIT loopendtype);` |
| `FMOD_RESULT FMOD_Channel_GetLoopPoints(void *channel, unsigned int *loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int *loopend, FMOD_TIMEUNIT loopendtype)` | — | `RESULT FMOD_Channel_GetLoopPoints(IntPtr channel, out uint loopstart, TIMEUNIT loopstarttype, out uint loopend, TIMEUNIT loopendtype);` |
| `FMOD_RESULT FMOD_Channel_SetUserData(void *channel, void *userdata)` | — | `RESULT FMOD_Channel_SetUserData(IntPtr channel, IntPtr userdata);` |
| `FMOD_RESULT FMOD_Channel_GetUserData(void *channel, void **userdata)` | — | `RESULT FMOD_Channel_GetUserData(IntPtr channel, out IntPtr userdata);` |

### FMOD.ChannelGroup  — `fmod`  (69 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_ChannelGroup_Stop(void *channelgroup)` | — | `RESULT FMOD_ChannelGroup_Stop(IntPtr channelgroup);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetPaused(void *channelgroup, FMOD_BOOL paused)` | — | `RESULT FMOD_ChannelGroup_SetPaused(IntPtr channelgroup, bool paused);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetPaused(void *channelgroup, FMOD_BOOL *paused)` | — | `RESULT FMOD_ChannelGroup_GetPaused(IntPtr channelgroup, out bool paused);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetVolume(void *channelgroup, float *volume)` | — | `RESULT FMOD_ChannelGroup_GetVolume(IntPtr channelgroup, out float volume);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetVolumeRamp(void *channelgroup, FMOD_BOOL ramp)` | — | `RESULT FMOD_ChannelGroup_SetVolumeRamp(IntPtr channelgroup, bool ramp);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetVolumeRamp(void *channelgroup, FMOD_BOOL *ramp)` | — | `RESULT FMOD_ChannelGroup_GetVolumeRamp(IntPtr channelgroup, out bool ramp);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetAudibility(void *channelgroup, float *audibility)` | — | `RESULT FMOD_ChannelGroup_GetAudibility(IntPtr channelgroup, out float audibility);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetPitch(void *channelgroup, float pitch)` | — | `RESULT FMOD_ChannelGroup_SetPitch(IntPtr channelgroup, float pitch);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetPitch(void *channelgroup, float *pitch)` | — | `RESULT FMOD_ChannelGroup_GetPitch(IntPtr channelgroup, out float pitch);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetMute(void *channelgroup, FMOD_BOOL mute)` | — | `RESULT FMOD_ChannelGroup_SetMute(IntPtr channelgroup, bool mute);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetMute(void *channelgroup, FMOD_BOOL *mute)` | — | `RESULT FMOD_ChannelGroup_GetMute(IntPtr channelgroup, out bool mute);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetReverbProperties(void *channelgroup, int instance, float wet)` | — | `RESULT FMOD_ChannelGroup_SetReverbProperties(IntPtr channelgroup, int instance, float wet);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetReverbProperties(void *channelgroup, int instance, float *wet)` | — | `RESULT FMOD_ChannelGroup_GetReverbProperties(IntPtr channelgroup, int instance, out float wet);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetLowPassGain(void *channelgroup, float gain)` | — | `RESULT FMOD_ChannelGroup_SetLowPassGain(IntPtr channelgroup, float gain);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetLowPassGain(void *channelgroup, float *gain)` | — | `RESULT FMOD_ChannelGroup_GetLowPassGain(IntPtr channelgroup, out float gain);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetMode(void *channelgroup, FMOD_MODE mode)` | — | `RESULT FMOD_ChannelGroup_SetMode(IntPtr channelgroup, MODE mode);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetMode(void *channelgroup, FMOD_MODE *mode)` | — | `RESULT FMOD_ChannelGroup_GetMode(IntPtr channelgroup, out MODE mode);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetCallback(void *channelgroup, FMOD_CHANNEL_CALLBACK callback)` | — | `RESULT FMOD_ChannelGroup_SetCallback(IntPtr channelgroup, CHANNEL_CALLBACK callback);` |
| `FMOD_RESULT FMOD_ChannelGroup_IsPlaying(void *channelgroup, FMOD_BOOL *isplaying)` | — | `RESULT FMOD_ChannelGroup_IsPlaying(IntPtr channelgroup, out bool isplaying);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetPan(void *channelgroup, float pan)` | — | `RESULT FMOD_ChannelGroup_SetPan(IntPtr channelgroup, float pan);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetMixLevelsOutput(void *channelgroup, float frontleft, float frontright, float center, float lfe, float surroundleft, float surroundright, float backleft, float backright)` | — | `RESULT FMOD_ChannelGroup_SetMixLevelsOutput(IntPtr channelgroup, float frontleft, float frontright, float center, float lfe, float surroundleft, float surroundright, float backleft, float backright);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetMixLevelsInput(void *channelgroup, float *levels, int numlevels)` | — | `RESULT FMOD_ChannelGroup_SetMixLevelsInput(IntPtr channelgroup, float[] levels, int numlevels);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetMixMatrix(void *channelgroup, float *matrix, int outchannels, int inchannels, int inchannel_hop)` | — | `RESULT FMOD_ChannelGroup_SetMixMatrix(IntPtr channelgroup, float[] matrix, int outchannels, int inchannels, int inchannel_hop);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetMixMatrix(void *channelgroup, float *matrix, int *outchannels, int *inchannels, int inchannel_hop)` | — | `RESULT FMOD_ChannelGroup_GetMixMatrix(IntPtr channelgroup, float[] matrix, out int outchannels, out int inchannels, int inchannel_hop);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetDSPClock(void *channelgroup, unsigned long long *dspclock, unsigned long long *parentclock)` | — | `RESULT FMOD_ChannelGroup_GetDSPClock(IntPtr channelgroup, out ulong dspclock, out ulong parentclock);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetDelay(void *channelgroup, unsigned long long dspclock_start, unsigned long long dspclock_end, FMOD_BOOL stopchannels)` | — | `RESULT FMOD_ChannelGroup_SetDelay(IntPtr channelgroup, ulong dspclock_start, ulong dspclock_end, bool stopchannels);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetDelay(void *channelgroup, unsigned long long *dspclock_start, unsigned long long *dspclock_end, FMOD_BOOL *stopchannels)` | — | `RESULT FMOD_ChannelGroup_GetDelay(IntPtr channelgroup, out ulong dspclock_start, out ulong dspclock_end, out bool stopchannels);` |
| `FMOD_RESULT FMOD_ChannelGroup_AddFadePoint(void *channelgroup, unsigned long long dspclock, float volume)` | — | `RESULT FMOD_ChannelGroup_AddFadePoint(IntPtr channelgroup, ulong dspclock, float volume);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetFadePointRamp(void *channelgroup, unsigned long long dspclock, float volume)` | — | `RESULT FMOD_ChannelGroup_SetFadePointRamp(IntPtr channelgroup, ulong dspclock, float volume);` |
| `FMOD_RESULT FMOD_ChannelGroup_RemoveFadePoints(void *channelgroup, unsigned long long dspclock_start, unsigned long long dspclock_end)` | — | `RESULT FMOD_ChannelGroup_RemoveFadePoints(IntPtr channelgroup, ulong dspclock_start, ulong dspclock_end);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetFadePoints(void *channelgroup, unsigned int *numpoints, unsigned long long *point_dspclock, float *point_volume)` | — | `RESULT FMOD_ChannelGroup_GetFadePoints(IntPtr channelgroup, ref uint numpoints, ulong[] point_dspclock, float[] point_volume);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DAttributes(void *channelgroup, const FMOD_VECTOR *pos, const FMOD_VECTOR *vel, const FMOD_VECTOR *alt_pan_pos)` | — | `RESULT FMOD_ChannelGroup_Set3DAttributes(IntPtr channelgroup, ref VECTOR pos, ref VECTOR vel, ref VECTOR alt_pan_pos);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DAttributes(void *channelgroup, FMOD_VECTOR *pos, FMOD_VECTOR *vel, FMOD_VECTOR *alt_pan_pos)` | — | `RESULT FMOD_ChannelGroup_Get3DAttributes(IntPtr channelgroup, out VECTOR pos, out VECTOR vel, out VECTOR alt_pan_pos);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DMinMaxDistance(void *channelgroup, float mindistance, float maxdistance)` | — | `RESULT FMOD_ChannelGroup_Set3DMinMaxDistance(IntPtr channelgroup, float mindistance, float maxdistance);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DMinMaxDistance(void *channelgroup, float *mindistance, float *maxdistance)` | — | `RESULT FMOD_ChannelGroup_Get3DMinMaxDistance(IntPtr channelgroup, out float mindistance, out float maxdistance);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DConeSettings(void *channelgroup, float insideconeangle, float outsideconeangle, float outsidevolume)` | — | `RESULT FMOD_ChannelGroup_Set3DConeSettings(IntPtr channelgroup, float insideconeangle, float outsideconeangle, float outsidevolume);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DConeSettings(void *channelgroup, float *insideconeangle, float *outsideconeangle, float *outsidevolume)` | — | `RESULT FMOD_ChannelGroup_Get3DConeSettings(IntPtr channelgroup, out float insideconeangle, out float outsideconeangle, out float outsidevolume);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DConeOrientation(void *channelgroup, const FMOD_VECTOR *orientation)` | — | `RESULT FMOD_ChannelGroup_Set3DConeOrientation(IntPtr channelgroup, ref VECTOR orientation);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DConeOrientation(void *channelgroup, FMOD_VECTOR *orientation)` | — | `RESULT FMOD_ChannelGroup_Get3DConeOrientation(IntPtr channelgroup, out VECTOR orientation);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DCustomRolloff(void *channelgroup, const FMOD_VECTOR *points, int numpoints)` | — | `RESULT FMOD_ChannelGroup_Set3DCustomRolloff(IntPtr channelgroup, ref VECTOR points, int numpoints);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DCustomRolloff(void *channelgroup, void **points, int *numpoints)` | — | `RESULT FMOD_ChannelGroup_Get3DCustomRolloff(IntPtr channelgroup, out IntPtr points, out int numpoints);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DOcclusion(void *channelgroup, float directocclusion, float reverbocclusion)` | — | `RESULT FMOD_ChannelGroup_Set3DOcclusion(IntPtr channelgroup, float directocclusion, float reverbocclusion);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DOcclusion(void *channelgroup, float *directocclusion, float *reverbocclusion)` | — | `RESULT FMOD_ChannelGroup_Get3DOcclusion(IntPtr channelgroup, out float directocclusion, out float reverbocclusion);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DSpread(void *channelgroup, float angle)` | — | `RESULT FMOD_ChannelGroup_Set3DSpread(IntPtr channelgroup, float angle);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DSpread(void *channelgroup, float *angle)` | — | `RESULT FMOD_ChannelGroup_Get3DSpread(IntPtr channelgroup, out float angle);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DLevel(void *channelgroup, float level)` | — | `RESULT FMOD_ChannelGroup_Set3DLevel(IntPtr channelgroup, float level);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DLevel(void *channelgroup, float *level)` | — | `RESULT FMOD_ChannelGroup_Get3DLevel(IntPtr channelgroup, out float level);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DDopplerLevel(void *channelgroup, float level)` | — | `RESULT FMOD_ChannelGroup_Set3DDopplerLevel(IntPtr channelgroup, float level);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DDopplerLevel(void *channelgroup, float *level)` | — | `RESULT FMOD_ChannelGroup_Get3DDopplerLevel(IntPtr channelgroup, out float level);` |
| `FMOD_RESULT FMOD_ChannelGroup_Set3DDistanceFilter(void *channelgroup, FMOD_BOOL custom, float customLevel, float centerFreq)` | — | `RESULT FMOD_ChannelGroup_Set3DDistanceFilter(IntPtr channelgroup, bool custom, float customLevel, float centerFreq);` |
| `FMOD_RESULT FMOD_ChannelGroup_Get3DDistanceFilter(void *channelgroup, FMOD_BOOL *custom, float *customLevel, float *centerFreq)` | — | `RESULT FMOD_ChannelGroup_Get3DDistanceFilter(IntPtr channelgroup, out bool custom, out float customLevel, out float centerFreq);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetSystemObject(void *channelgroup, void **system)` | — | `RESULT FMOD_ChannelGroup_GetSystemObject(IntPtr channelgroup, out IntPtr system);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetVolume(void *channelgroup, float volume)` | — | `RESULT FMOD_ChannelGroup_SetVolume(IntPtr channelgroup, float volume);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetDSP(void *channelgroup, int index, void **dsp)` | — | `RESULT FMOD_ChannelGroup_GetDSP(IntPtr channelgroup, int index, out IntPtr dsp);` |
| `FMOD_RESULT FMOD_ChannelGroup_AddDSP(void *channelgroup, int index, void *dsp)` | — | `RESULT FMOD_ChannelGroup_AddDSP(IntPtr channelgroup, int index, IntPtr dsp);` |
| `FMOD_RESULT FMOD_ChannelGroup_RemoveDSP(void *channelgroup, void *dsp)` | — | `RESULT FMOD_ChannelGroup_RemoveDSP(IntPtr channelgroup, IntPtr dsp);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetNumDSPs(void *channelgroup, int *numdsps)` | — | `RESULT FMOD_ChannelGroup_GetNumDSPs(IntPtr channelgroup, out int numdsps);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetDSPIndex(void *channelgroup, void *dsp, int index)` | — | `RESULT FMOD_ChannelGroup_SetDSPIndex(IntPtr channelgroup, IntPtr dsp, int index);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetDSPIndex(void *channelgroup, void *dsp, int *index)` | — | `RESULT FMOD_ChannelGroup_GetDSPIndex(IntPtr channelgroup, IntPtr dsp, out int index);` |
| `FMOD_RESULT FMOD_ChannelGroup_SetUserData(void *channelgroup, void *userdata)` | — | `RESULT FMOD_ChannelGroup_SetUserData(IntPtr channelgroup, IntPtr userdata);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetUserData(void *channelgroup, void **userdata)` | — | `RESULT FMOD_ChannelGroup_GetUserData(IntPtr channelgroup, out IntPtr userdata);` |
| `FMOD_RESULT FMOD_ChannelGroup_Release(void *channelgroup)` | — | `RESULT FMOD_ChannelGroup_Release(IntPtr channelgroup);` |
| `FMOD_RESULT FMOD_ChannelGroup_AddGroup(void *channelgroup, void *group, FMOD_BOOL propagatedspclock, void **connection)` | — | `RESULT FMOD_ChannelGroup_AddGroup(IntPtr channelgroup, IntPtr group, bool propagatedspclock, out IntPtr connection);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetNumGroups(void *channelgroup, int *numgroups)` | — | `RESULT FMOD_ChannelGroup_GetNumGroups(IntPtr channelgroup, out int numgroups);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetGroup(void *channelgroup, int index, void **group)` | — | `RESULT FMOD_ChannelGroup_GetGroup(IntPtr channelgroup, int index, out IntPtr group);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetParentGroup(void *channelgroup, void **group)` | — | `RESULT FMOD_ChannelGroup_GetParentGroup(IntPtr channelgroup, out IntPtr group);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetName(void *channelgroup, void *name, int namelen)` | — | `RESULT FMOD_ChannelGroup_GetName(IntPtr channelgroup, IntPtr name, int namelen);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetNumChannels(void *channelgroup, int *numchannels)` | — | `RESULT FMOD_ChannelGroup_GetNumChannels(IntPtr channelgroup, out int numchannels);` |
| `FMOD_RESULT FMOD_ChannelGroup_GetChannel(void *channelgroup, int index, void **channel)` | — | `RESULT FMOD_ChannelGroup_GetChannel(IntPtr channelgroup, int index, out IntPtr channel);` |

### FMOD.DSP  — `fmod`  (40 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_DSP_Release(void *dsp)` | — | `RESULT FMOD_DSP_Release(IntPtr dsp);` |
| `FMOD_RESULT FMOD_DSP_GetSystemObject(void *dsp, void **system)` | — | `RESULT FMOD_DSP_GetSystemObject(IntPtr dsp, out IntPtr system);` |
| `FMOD_RESULT FMOD_DSP_AddInput(void *dsp, void *target, void **connection, FMOD_DSPCONNECTION_TYPE type)` | — | `RESULT FMOD_DSP_AddInput(IntPtr dsp, IntPtr target, out IntPtr connection, DSPCONNECTION_TYPE type);` |
| `FMOD_RESULT FMOD_DSP_DisconnectFrom(void *dsp, void *target, void *connection)` | — | `RESULT FMOD_DSP_DisconnectFrom(IntPtr dsp, IntPtr target, IntPtr connection);` |
| `FMOD_RESULT FMOD_DSP_DisconnectAll(void *dsp, FMOD_BOOL inputs, FMOD_BOOL outputs)` | — | `RESULT FMOD_DSP_DisconnectAll(IntPtr dsp, bool inputs, bool outputs);` |
| `FMOD_RESULT FMOD_DSP_GetNumInputs(void *dsp, int *numinputs)` | — | `RESULT FMOD_DSP_GetNumInputs(IntPtr dsp, out int numinputs);` |
| `FMOD_RESULT FMOD_DSP_GetNumOutputs(void *dsp, int *numoutputs)` | — | `RESULT FMOD_DSP_GetNumOutputs(IntPtr dsp, out int numoutputs);` |
| `FMOD_RESULT FMOD_DSP_GetInput(void *dsp, int index, void **input, void **inputconnection)` | — | `RESULT FMOD_DSP_GetInput(IntPtr dsp, int index, out IntPtr input, out IntPtr inputconnection);` |
| `FMOD_RESULT FMOD_DSP_GetOutput(void *dsp, int index, void **output, void **outputconnection)` | — | `RESULT FMOD_DSP_GetOutput(IntPtr dsp, int index, out IntPtr output, out IntPtr outputconnection);` |
| `FMOD_RESULT FMOD_DSP_SetActive(void *dsp, FMOD_BOOL active)` | — | `RESULT FMOD_DSP_SetActive(IntPtr dsp, bool active);` |
| `FMOD_RESULT FMOD_DSP_GetActive(void *dsp, FMOD_BOOL *active)` | — | `RESULT FMOD_DSP_GetActive(IntPtr dsp, out bool active);` |
| `FMOD_RESULT FMOD_DSP_SetBypass(void *dsp, FMOD_BOOL bypass)` | — | `RESULT FMOD_DSP_SetBypass(IntPtr dsp, bool bypass);` |
| `FMOD_RESULT FMOD_DSP_GetBypass(void *dsp, FMOD_BOOL *bypass)` | — | `RESULT FMOD_DSP_GetBypass(IntPtr dsp, out bool bypass);` |
| `FMOD_RESULT FMOD_DSP_SetWetDryMix(void *dsp, float prewet, float postwet, float dry)` | — | `RESULT FMOD_DSP_SetWetDryMix(IntPtr dsp, float prewet, float postwet, float dry);` |
| `FMOD_RESULT FMOD_DSP_GetWetDryMix(void *dsp, float *prewet, float *postwet, float *dry)` | — | `RESULT FMOD_DSP_GetWetDryMix(IntPtr dsp, out float prewet, out float postwet, out float dry);` |
| `FMOD_RESULT FMOD_DSP_SetChannelFormat(void *dsp, FMOD_CHANNELMASK channelmask, int numchannels, FMOD_SPEAKERMODE source_speakermode)` | — | `RESULT FMOD_DSP_SetChannelFormat(IntPtr dsp, CHANNELMASK channelmask, int numchannels, SPEAKERMODE source_speakermode);` |
| `FMOD_RESULT FMOD_DSP_GetChannelFormat(void *dsp, FMOD_CHANNELMASK *channelmask, int *numchannels, FMOD_SPEAKERMODE *source_speakermode)` | — | `RESULT FMOD_DSP_GetChannelFormat(IntPtr dsp, out CHANNELMASK channelmask, out int numchannels, out SPEAKERMODE source_speakermode);` |
| `FMOD_RESULT FMOD_DSP_GetOutputChannelFormat(void *dsp, FMOD_CHANNELMASK inmask, int inchannels, FMOD_SPEAKERMODE inspeakermode, FMOD_CHANNELMASK *outmask, int *outchannels, FMOD_SPEAKERMODE *outspeakermode)` | — | `RESULT FMOD_DSP_GetOutputChannelFormat(IntPtr dsp, CHANNELMASK inmask, int inchannels, SPEAKERMODE inspeakermode, out CHANNELMASK outmask, out int outchannels, out SPEAKERMODE outspeakermode);` |
| `FMOD_RESULT FMOD_DSP_Reset(void *dsp)` | — | `RESULT FMOD_DSP_Reset(IntPtr dsp);` |
| `FMOD_RESULT FMOD_DSP_SetParameterFloat(void *dsp, int index, float value)` | — | `RESULT FMOD_DSP_SetParameterFloat(IntPtr dsp, int index, float value);` |
| `FMOD_RESULT FMOD_DSP_SetParameterInt(void *dsp, int index, int value)` | — | `RESULT FMOD_DSP_SetParameterInt(IntPtr dsp, int index, int value);` |
| `FMOD_RESULT FMOD_DSP_SetParameterBool(void *dsp, int index, FMOD_BOOL value)` | — | `RESULT FMOD_DSP_SetParameterBool(IntPtr dsp, int index, bool value);` |
| `FMOD_RESULT FMOD_DSP_SetParameterData(void *dsp, int index, void *data, unsigned int length)` | — | `RESULT FMOD_DSP_SetParameterData(IntPtr dsp, int index, IntPtr data, uint length);` |
| `FMOD_RESULT FMOD_DSP_GetParameterFloat(void *dsp, int index, float *value, void *valuestr, int valuestrlen)` | — | `RESULT FMOD_DSP_GetParameterFloat(IntPtr dsp, int index, out float value, IntPtr valuestr, int valuestrlen);` |
| `FMOD_RESULT FMOD_DSP_GetParameterInt(void *dsp, int index, int *value, void *valuestr, int valuestrlen)` | — | `RESULT FMOD_DSP_GetParameterInt(IntPtr dsp, int index, out int value, IntPtr valuestr, int valuestrlen);` |
| `FMOD_RESULT FMOD_DSP_GetParameterBool(void *dsp, int index, FMOD_BOOL *value, void *valuestr, int valuestrlen)` | — | `RESULT FMOD_DSP_GetParameterBool(IntPtr dsp, int index, out bool value, IntPtr valuestr, int valuestrlen);` |
| `FMOD_RESULT FMOD_DSP_GetParameterData(void *dsp, int index, void **data, unsigned int *length, void *valuestr, int valuestrlen)` | — | `RESULT FMOD_DSP_GetParameterData(IntPtr dsp, int index, out IntPtr data, out uint length, IntPtr valuestr, int valuestrlen);` |
| `FMOD_RESULT FMOD_DSP_GetNumParameters(void *dsp, int *numparams)` | — | `RESULT FMOD_DSP_GetNumParameters(IntPtr dsp, out int numparams);` |
| `FMOD_RESULT FMOD_DSP_GetParameterInfo(void *dsp, int index, void **desc)` | — | `RESULT FMOD_DSP_GetParameterInfo(IntPtr dsp, int index, out IntPtr desc);` |
| `FMOD_RESULT FMOD_DSP_GetDataParameterIndex(void *dsp, int datatype, int *index)` | — | `RESULT FMOD_DSP_GetDataParameterIndex(IntPtr dsp, int datatype, out int index);` |
| `FMOD_RESULT FMOD_DSP_ShowConfigDialog(void *dsp, void *hwnd, FMOD_BOOL show)` | — | `RESULT FMOD_DSP_ShowConfigDialog(IntPtr dsp, IntPtr hwnd, bool show);` |
| `FMOD_RESULT FMOD_DSP_GetInfo(void *dsp, void *name, unsigned int *version, int *channels, int *configwidth, int *configheight)` | — | `RESULT FMOD_DSP_GetInfo(IntPtr dsp, IntPtr name, out uint version, out int channels, out int configwidth, out int configheight);` |
| `FMOD_RESULT FMOD_DSP_GetType(void *dsp, FMOD_DSP_TYPE *type)` | — | `RESULT FMOD_DSP_GetType(IntPtr dsp, out DSP_TYPE type);` |
| `FMOD_RESULT FMOD_DSP_GetIdle(void *dsp, FMOD_BOOL *idle)` | — | `RESULT FMOD_DSP_GetIdle(IntPtr dsp, out bool idle);` |
| `FMOD_RESULT FMOD_DSP_SetUserData(void *dsp, void *userdata)` | — | `RESULT FMOD_DSP_SetUserData(IntPtr dsp, IntPtr userdata);` |
| `FMOD_RESULT FMOD_DSP_GetUserData(void *dsp, void **userdata)` | — | `RESULT FMOD_DSP_GetUserData(IntPtr dsp, out IntPtr userdata);` |
| `FMOD_RESULT FMOD_DSP_SetMeteringEnabled(void *dsp, FMOD_BOOL inputEnabled, FMOD_BOOL outputEnabled)` | — | `public static extern RESULT FMOD_DSP_SetMeteringEnabled(IntPtr dsp, bool inputEnabled, bool outputEnabled);` |
| `FMOD_RESULT FMOD_DSP_GetMeteringEnabled(void *dsp, FMOD_BOOL *inputEnabled, FMOD_BOOL *outputEnabled)` | — | `public static extern RESULT FMOD_DSP_GetMeteringEnabled(IntPtr dsp, out bool inputEnabled, out bool outputEnabled);` |
| `FMOD_RESULT FMOD_DSP_GetMeteringInfo(void *dsp, FMOD_DSP_METERING_INFO *inputInfo, FMOD_DSP_METERING_INFO *outputInfo)` | — | `public static extern RESULT FMOD_DSP_GetMeteringInfo(IntPtr dsp, [Out] DSP_METERING_INFO inputInfo, [Out] DSP_METERING_INFO outputInfo);` |
| `FMOD_RESULT FMOD_DSP_GetCPUUsage(void *dsp, unsigned int *exclusive, unsigned int *inclusive)` | — | `public static extern RESULT FMOD_DSP_GetCPUUsage(IntPtr dsp, out uint exclusive, out uint inclusive);` |

### FMOD.DSPConnection  — `fmod`  (9 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_DSPConnection_GetInput(void *dspconnection, void **input)` | — | `RESULT FMOD_DSPConnection_GetInput(IntPtr dspconnection, out IntPtr input);` |
| `FMOD_RESULT FMOD_DSPConnection_GetOutput(void *dspconnection, void **output)` | — | `RESULT FMOD_DSPConnection_GetOutput(IntPtr dspconnection, out IntPtr output);` |
| `FMOD_RESULT FMOD_DSPConnection_SetMix(void *dspconnection, float volume)` | — | `RESULT FMOD_DSPConnection_SetMix(IntPtr dspconnection, float volume);` |
| `FMOD_RESULT FMOD_DSPConnection_GetMix(void *dspconnection, float *volume)` | — | `RESULT FMOD_DSPConnection_GetMix(IntPtr dspconnection, out float volume);` |
| `FMOD_RESULT FMOD_DSPConnection_SetMixMatrix(void *dspconnection, float *matrix, int outchannels, int inchannels, int inchannel_hop)` | — | `RESULT FMOD_DSPConnection_SetMixMatrix(IntPtr dspconnection, float[] matrix, int outchannels, int inchannels, int inchannel_hop);` |
| `FMOD_RESULT FMOD_DSPConnection_GetMixMatrix(void *dspconnection, float *matrix, int *outchannels, int *inchannels, int inchannel_hop)` | — | `RESULT FMOD_DSPConnection_GetMixMatrix(IntPtr dspconnection, float[] matrix, out int outchannels, out int inchannels, int inchannel_hop);` |
| `FMOD_RESULT FMOD_DSPConnection_GetType(void *dspconnection, FMOD_DSPCONNECTION_TYPE *type)` | — | `RESULT FMOD_DSPConnection_GetType(IntPtr dspconnection, out DSPCONNECTION_TYPE type);` |
| `FMOD_RESULT FMOD_DSPConnection_SetUserData(void *dspconnection, void *userdata)` | — | `RESULT FMOD_DSPConnection_SetUserData(IntPtr dspconnection, IntPtr userdata);` |
| `FMOD_RESULT FMOD_DSPConnection_GetUserData(void *dspconnection, void **userdata)` | — | `RESULT FMOD_DSPConnection_GetUserData(IntPtr dspconnection, out IntPtr userdata);` |

### FMOD.Debug  — `fmod`  (1 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Debug_Initialize(FMOD_DEBUG_FLAGS flags, FMOD_DEBUG_MODE mode, FMOD_DEBUG_CALLBACK callback, const char *filename)` | — | `RESULT FMOD_Debug_Initialize(DEBUG_FLAGS flags, DEBUG_MODE mode, DEBUG_CALLBACK callback, string filename);` |

### FMOD.System  — `fmod`  (91 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_System_Create(void **system)` | — | `RESULT FMOD_System_Create(out IntPtr system);` |
| `FMOD_RESULT FMOD_System_Release(void *system)` | — | `RESULT FMOD_System_Release(IntPtr system);` |
| `FMOD_RESULT FMOD_System_SetOutput(void *system, FMOD_OUTPUTTYPE output)` | — | `RESULT FMOD_System_SetOutput(IntPtr system, OUTPUTTYPE output);` |
| `FMOD_RESULT FMOD_System_GetOutput(void *system, FMOD_OUTPUTTYPE *output)` | — | `RESULT FMOD_System_GetOutput(IntPtr system, out OUTPUTTYPE output);` |
| `FMOD_RESULT FMOD_System_GetNumDrivers(void *system, int *numdrivers)` | — | `RESULT FMOD_System_GetNumDrivers(IntPtr system, out int numdrivers);` |
| `FMOD_RESULT FMOD_System_GetDriverInfo(void *system, int id, void *name, int namelen, FMOD_GUID *guid, int *systemrate, FMOD_SPEAKERMODE *speakermode, int *speakermodechannels)` | — | `RESULT FMOD_System_GetDriverInfo(IntPtr system, int id, IntPtr name, int namelen, out Guid guid, out int systemrate, out SPEAKERMODE speakermode, out int speakermodechannels);` |
| `FMOD_RESULT FMOD_System_SetDriver(void *system, int driver)` | — | `RESULT FMOD_System_SetDriver(IntPtr system, int driver);` |
| `FMOD_RESULT FMOD_System_GetDriver(void *system, int *driver)` | — | `RESULT FMOD_System_GetDriver(IntPtr system, out int driver);` |
| `FMOD_RESULT FMOD_System_SetSoftwareChannels(void *system, int numsoftwarechannels)` | — | `RESULT FMOD_System_SetSoftwareChannels(IntPtr system, int numsoftwarechannels);` |
| `FMOD_RESULT FMOD_System_GetSoftwareChannels(void *system, int *numsoftwarechannels)` | — | `RESULT FMOD_System_GetSoftwareChannels(IntPtr system, out int numsoftwarechannels);` |
| `FMOD_RESULT FMOD_System_SetSoftwareFormat(void *system, int samplerate, FMOD_SPEAKERMODE speakermode, int numrawspeakers)` | — | `RESULT FMOD_System_SetSoftwareFormat(IntPtr system, int samplerate, SPEAKERMODE speakermode, int numrawspeakers);` |
| `FMOD_RESULT FMOD_System_GetSoftwareFormat(void *system, int *samplerate, FMOD_SPEAKERMODE *speakermode, int *numrawspeakers)` | — | `RESULT FMOD_System_GetSoftwareFormat(IntPtr system, out int samplerate, out SPEAKERMODE speakermode, out int numrawspeakers);` |
| `FMOD_RESULT FMOD_System_SetDSPBufferSize(void *system, unsigned int bufferlength, int numbuffers)` | — | `RESULT FMOD_System_SetDSPBufferSize(IntPtr system, uint bufferlength, int numbuffers);` |
| `FMOD_RESULT FMOD_System_GetDSPBufferSize(void *system, unsigned int *bufferlength, int *numbuffers)` | — | `RESULT FMOD_System_GetDSPBufferSize(IntPtr system, out uint bufferlength, out int numbuffers);` |
| `FMOD_RESULT FMOD_System_SetFileSystem(void *system, FMOD_FILE_OPENCALLBACK useropen, FMOD_FILE_CLOSECALLBACK userclose, FMOD_FILE_READCALLBACK userread, FMOD_FILE_SEEKCALLBACK userseek, FMOD_FILE_ASYNCREADCALLBACK userasyncread, FMOD_FILE_ASYNCCANCELCALLBACK userasynccancel, int blockalign)` | — | `RESULT FMOD_System_SetFileSystem(IntPtr system, FILE_OPENCALLBACK useropen, FILE_CLOSECALLBACK userclose, FILE_READCALLBACK userread, FILE_SEEKCALLBACK userseek, FILE_ASYNCREADCALLBACK userasyncread, FILE_ASYNCCANCELCALLBACK userasynccancel, int blockalign);` |
| `FMOD_RESULT FMOD_System_AttachFileSystem(void *system, FMOD_FILE_OPENCALLBACK useropen, FMOD_FILE_CLOSECALLBACK userclose, FMOD_FILE_READCALLBACK userread, FMOD_FILE_SEEKCALLBACK userseek)` | — | `RESULT FMOD_System_AttachFileSystem(IntPtr system, FILE_OPENCALLBACK useropen, FILE_CLOSECALLBACK userclose, FILE_READCALLBACK userread, FILE_SEEKCALLBACK userseek);` |
| `FMOD_RESULT FMOD_System_SetPluginPath(void *system, const char *path)` | — | `RESULT FMOD_System_SetPluginPath(IntPtr system, byte[] path);` |
| `FMOD_RESULT FMOD_System_LoadPlugin(void *system, const char *filename, unsigned int *handle, unsigned int priority)` | — | `RESULT FMOD_System_LoadPlugin(IntPtr system, byte[] filename, out uint handle, uint priority);` |
| `FMOD_RESULT FMOD_System_UnloadPlugin(void *system, unsigned int handle)` | — | `RESULT FMOD_System_UnloadPlugin(IntPtr system, uint handle);` |
| `FMOD_RESULT FMOD_System_GetNumNestedPlugins(void *system, unsigned int handle, int *count)` | — | `RESULT FMOD_System_GetNumNestedPlugins(IntPtr system, uint handle, out int count);` |
| `FMOD_RESULT FMOD_System_GetNestedPlugin(void *system, unsigned int handle, int index, unsigned int *nestedhandle)` | — | `RESULT FMOD_System_GetNestedPlugin(IntPtr system, uint handle, int index, out uint nestedhandle);` |
| `FMOD_RESULT FMOD_System_GetNumPlugins(void *system, FMOD_PLUGINTYPE plugintype, int *numplugins)` | — | `RESULT FMOD_System_GetNumPlugins(IntPtr system, PLUGINTYPE plugintype, out int numplugins);` |
| `FMOD_RESULT FMOD_System_GetPluginHandle(void *system, FMOD_PLUGINTYPE plugintype, int index, unsigned int *handle)` | — | `RESULT FMOD_System_GetPluginHandle(IntPtr system, PLUGINTYPE plugintype, int index, out uint handle);` |
| `FMOD_RESULT FMOD_System_GetPluginInfo(void *system, unsigned int handle, FMOD_PLUGINTYPE *plugintype, void *name, int namelen, unsigned int *version)` | — | `RESULT FMOD_System_GetPluginInfo(IntPtr system, uint handle, out PLUGINTYPE plugintype, IntPtr name, int namelen, out uint version);` |
| `FMOD_RESULT FMOD_System_CreateDSPByPlugin(void *system, unsigned int handle, void **dsp)` | — | `RESULT FMOD_System_CreateDSPByPlugin(IntPtr system, uint handle, out IntPtr dsp);` |
| `FMOD_RESULT FMOD_System_SetOutputByPlugin(void *system, unsigned int handle)` | — | `RESULT FMOD_System_SetOutputByPlugin(IntPtr system, uint handle);` |
| `FMOD_RESULT FMOD_System_GetOutputByPlugin(void *system, unsigned int *handle)` | — | `RESULT FMOD_System_GetOutputByPlugin(IntPtr system, out uint handle);` |
| `FMOD_RESULT FMOD_System_GetDSPInfoByPlugin(void *system, unsigned int handle, void **description)` | — | `RESULT FMOD_System_GetDSPInfoByPlugin(IntPtr system, uint handle, out IntPtr description);` |
| `FMOD_RESULT FMOD_System_RegisterDSP(void *system, FMOD_DSP_DESCRIPTION *description, unsigned int *handle)` | — | `RESULT FMOD_System_RegisterDSP(IntPtr system, ref DSP_DESCRIPTION description, out uint handle);` |
| `FMOD_RESULT FMOD_System_Init(void *system, int maxchannels, FMOD_INITFLAGS flags, void *extradriverdata)` | — | `RESULT FMOD_System_Init(IntPtr system, int maxchannels, INITFLAGS flags, IntPtr extradriverdata);` |
| `FMOD_RESULT FMOD_System_Close(void *system)` | — | `RESULT FMOD_System_Close(IntPtr system);` |
| `FMOD_RESULT FMOD_System_Update(void *system)` | — | `RESULT FMOD_System_Update(IntPtr system);` |
| `FMOD_RESULT FMOD_System_SetAdvancedSettings(void *system, FMOD_ADVANCEDSETTINGS *settings)` | — | `RESULT FMOD_System_SetAdvancedSettings(IntPtr system, ref ADVANCEDSETTINGS settings);` |
| `FMOD_RESULT FMOD_System_GetAdvancedSettings(void *system, FMOD_ADVANCEDSETTINGS *settings)` | — | `RESULT FMOD_System_GetAdvancedSettings(IntPtr system, ref ADVANCEDSETTINGS settings);` |
| `FMOD_RESULT FMOD_System_Set3DRolloffCallback(void *system, FMOD_CB_3D_ROLLOFFCALLBACK callback)` | — | `RESULT FMOD_System_Set3DRolloffCallback(IntPtr system, CB_3D_ROLLOFFCALLBACK callback);` |
| `FMOD_RESULT FMOD_System_MixerSuspend(void *system)` | — | `RESULT FMOD_System_MixerSuspend(IntPtr system);` |
| `FMOD_RESULT FMOD_System_MixerResume(void *system)` | — | `RESULT FMOD_System_MixerResume(IntPtr system);` |
| `FMOD_RESULT FMOD_System_GetDefaultMixMatrix(void *system, FMOD_SPEAKERMODE sourcespeakermode, FMOD_SPEAKERMODE targetspeakermode, float *matrix, int matrixhop)` | — | `RESULT FMOD_System_GetDefaultMixMatrix(IntPtr system, SPEAKERMODE sourcespeakermode, SPEAKERMODE targetspeakermode, float[] matrix, int matrixhop);` |
| `FMOD_RESULT FMOD_System_GetSpeakerModeChannels(void *system, FMOD_SPEAKERMODE mode, int *channels)` | — | `RESULT FMOD_System_GetSpeakerModeChannels(IntPtr system, SPEAKERMODE mode, out int channels);` |
| `FMOD_RESULT FMOD_System_SetCallback(void *system, FMOD_SYSTEM_CALLBACK callback, FMOD_SYSTEM_CALLBACK_TYPE callbackmask)` | — | `RESULT FMOD_System_SetCallback(IntPtr system, SYSTEM_CALLBACK callback, SYSTEM_CALLBACK_TYPE callbackmask);` |
| `FMOD_RESULT FMOD_System_SetSpeakerPosition(void *system, FMOD_SPEAKER speaker, float x, float y, FMOD_BOOL active)` | — | `RESULT FMOD_System_SetSpeakerPosition(IntPtr system, SPEAKER speaker, float x, float y, bool active);` |
| `FMOD_RESULT FMOD_System_GetSpeakerPosition(void *system, FMOD_SPEAKER speaker, float *x, float *y, FMOD_BOOL *active)` | — | `RESULT FMOD_System_GetSpeakerPosition(IntPtr system, SPEAKER speaker, out float x, out float y, out bool active);` |
| `FMOD_RESULT FMOD_System_Set3DSettings(void *system, float dopplerscale, float distancefactor, float rolloffscale)` | — | `RESULT FMOD_System_Set3DSettings(IntPtr system, float dopplerscale, float distancefactor, float rolloffscale);` |
| `FMOD_RESULT FMOD_System_Get3DSettings(void *system, float *dopplerscale, float *distancefactor, float *rolloffscale)` | — | `RESULT FMOD_System_Get3DSettings(IntPtr system, out float dopplerscale, out float distancefactor, out float rolloffscale);` |
| `FMOD_RESULT FMOD_System_Set3DNumListeners(void *system, int numlisteners)` | — | `RESULT FMOD_System_Set3DNumListeners(IntPtr system, int numlisteners);` |
| `FMOD_RESULT FMOD_System_Get3DNumListeners(void *system, int *numlisteners)` | — | `RESULT FMOD_System_Get3DNumListeners(IntPtr system, out int numlisteners);` |
| `FMOD_RESULT FMOD_System_Set3DListenerAttributes(void *system, int listener, const FMOD_VECTOR *pos, const FMOD_VECTOR *vel, const FMOD_VECTOR *forward, const FMOD_VECTOR *up)` | — | `RESULT FMOD_System_Set3DListenerAttributes(IntPtr system, int listener, ref VECTOR pos, ref VECTOR vel, ref VECTOR forward, ref VECTOR up);` |
| `FMOD_RESULT FMOD_System_Get3DListenerAttributes(void *system, int listener, FMOD_VECTOR *pos, FMOD_VECTOR *vel, FMOD_VECTOR *forward, FMOD_VECTOR *up)` | — | `RESULT FMOD_System_Get3DListenerAttributes(IntPtr system, int listener, out VECTOR pos, out VECTOR vel, out VECTOR forward, out VECTOR up);` |
| `FMOD_RESULT FMOD_System_SetStreamBufferSize(void *system, unsigned int filebuffersize, FMOD_TIMEUNIT filebuffersizetype)` | — | `RESULT FMOD_System_SetStreamBufferSize(IntPtr system, uint filebuffersize, TIMEUNIT filebuffersizetype);` |
| `FMOD_RESULT FMOD_System_GetStreamBufferSize(void *system, unsigned int *filebuffersize, FMOD_TIMEUNIT *filebuffersizetype)` | — | `RESULT FMOD_System_GetStreamBufferSize(IntPtr system, out uint filebuffersize, out TIMEUNIT filebuffersizetype);` |
| `FMOD_RESULT FMOD_System_GetVersion(void *system, unsigned int *version)` | — | `RESULT FMOD_System_GetVersion(IntPtr system, out uint version);` |
| `FMOD_RESULT FMOD_System_GetOutputHandle(void *system, void **handle)` | — | `RESULT FMOD_System_GetOutputHandle(IntPtr system, out IntPtr handle);` |
| `FMOD_RESULT FMOD_System_GetChannelsPlaying(void *system, int *channels, int *realchannels)` | — | `RESULT FMOD_System_GetChannelsPlaying(IntPtr system, out int channels, out int realchannels);` |
| `FMOD_RESULT FMOD_System_GetCPUUsage(void *system, float *dsp, float *stream, float *geometry, float *update, float *total)` | — | `RESULT FMOD_System_GetCPUUsage(IntPtr system, out float dsp, out float stream, out float geometry, out float update, out float total);` |
| `FMOD_RESULT FMOD_System_GetFileUsage(void *system, long long *sampleBytesRead, long long *streamBytesRead, long long *otherBytesRead)` | — | `RESULT FMOD_System_GetFileUsage(IntPtr system, out long sampleBytesRead, out long streamBytesRead, out long otherBytesRead);` |
| `FMOD_RESULT FMOD_System_GetSoundRAM(void *system, int *currentalloced, int *maxalloced, int *total)` | — | `RESULT FMOD_System_GetSoundRAM(IntPtr system, out int currentalloced, out int maxalloced, out int total);` |
| `FMOD_RESULT FMOD_System_CreateSound(void *system, const char *name_or_data, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO *exinfo, void **sound)` | — | `RESULT FMOD_System_CreateSound(IntPtr system, byte[] name_or_data, MODE mode, ref CREATESOUNDEXINFO exinfo, out IntPtr sound);` |
| `FMOD_RESULT FMOD_System_CreateStream(void *system, const char *name_or_data, FMOD_MODE mode, FMOD_CREATESOUNDEXINFO *exinfo, void **sound)` | — | `RESULT FMOD_System_CreateStream(IntPtr system, byte[] name_or_data, MODE mode, ref CREATESOUNDEXINFO exinfo, out IntPtr sound);` |
| `FMOD_RESULT FMOD_System_CreateDSP(void *system, FMOD_DSP_DESCRIPTION *description, void **dsp)` | — | `RESULT FMOD_System_CreateDSP(IntPtr system, ref DSP_DESCRIPTION description, out IntPtr dsp);` |
| `FMOD_RESULT FMOD_System_CreateDSPByType(void *system, FMOD_DSP_TYPE type, void **dsp)` | — | `RESULT FMOD_System_CreateDSPByType(IntPtr system, DSP_TYPE type, out IntPtr dsp);` |
| `FMOD_RESULT FMOD_System_CreateChannelGroup(void *system, const char *name, void **channelgroup)` | — | `RESULT FMOD_System_CreateChannelGroup(IntPtr system, byte[] name, out IntPtr channelgroup);` |
| `FMOD_RESULT FMOD_System_CreateSoundGroup(void *system, const char *name, void **soundgroup)` | — | `RESULT FMOD_System_CreateSoundGroup(IntPtr system, byte[] name, out IntPtr soundgroup);` |
| `FMOD_RESULT FMOD_System_CreateReverb3D(void *system, void **reverb)` | — | `RESULT FMOD_System_CreateReverb3D(IntPtr system, out IntPtr reverb);` |
| `FMOD_RESULT FMOD_System_PlaySound(void *system, void *sound, void *channelGroup, FMOD_BOOL paused, void **channel)` | — | `RESULT FMOD_System_PlaySound(IntPtr system, IntPtr sound, IntPtr channelGroup, bool paused, out IntPtr channel);` |
| `FMOD_RESULT FMOD_System_PlayDSP(void *system, void *dsp, void *channelGroup, FMOD_BOOL paused, void **channel)` | — | `RESULT FMOD_System_PlayDSP(IntPtr system, IntPtr dsp, IntPtr channelGroup, bool paused, out IntPtr channel);` |
| `FMOD_RESULT FMOD_System_GetChannel(void *system, int channelid, void **channel)` | — | `RESULT FMOD_System_GetChannel(IntPtr system, int channelid, out IntPtr channel);` |
| `FMOD_RESULT FMOD_System_GetMasterChannelGroup(void *system, void **channelgroup)` | — | `RESULT FMOD_System_GetMasterChannelGroup(IntPtr system, out IntPtr channelgroup);` |
| `FMOD_RESULT FMOD_System_GetMasterSoundGroup(void *system, void **soundgroup)` | — | `RESULT FMOD_System_GetMasterSoundGroup(IntPtr system, out IntPtr soundgroup);` |
| `FMOD_RESULT FMOD_System_AttachChannelGroupToPort(void *system, unsigned int portType, unsigned long long portIndex, void *channelgroup, FMOD_BOOL passThru)` | — | `RESULT FMOD_System_AttachChannelGroupToPort(IntPtr system, uint portType, ulong portIndex, IntPtr channelgroup, bool passThru);` |
| `FMOD_RESULT FMOD_System_DetachChannelGroupFromPort(void *system, void *channelgroup)` | — | `RESULT FMOD_System_DetachChannelGroupFromPort(IntPtr system, IntPtr channelgroup);` |
| `FMOD_RESULT FMOD_System_SetReverbProperties(void *system, int instance, FMOD_REVERB_PROPERTIES *prop)` | — | `RESULT FMOD_System_SetReverbProperties(IntPtr system, int instance, ref REVERB_PROPERTIES prop);` |
| `FMOD_RESULT FMOD_System_GetReverbProperties(void *system, int instance, FMOD_REVERB_PROPERTIES *prop)` | — | `RESULT FMOD_System_GetReverbProperties(IntPtr system, int instance, out REVERB_PROPERTIES prop);` |
| `FMOD_RESULT FMOD_System_LockDSP(void *system)` | — | `RESULT FMOD_System_LockDSP(IntPtr system);` |
| `FMOD_RESULT FMOD_System_UnlockDSP(void *system)` | — | `RESULT FMOD_System_UnlockDSP(IntPtr system);` |
| `FMOD_RESULT FMOD_System_GetRecordNumDrivers(void *system, int *numdrivers, int *numconnected)` | — | `RESULT FMOD_System_GetRecordNumDrivers(IntPtr system, out int numdrivers, out int numconnected);` |
| `FMOD_RESULT FMOD_System_GetRecordDriverInfo(void *system, int id, void *name, int namelen, FMOD_GUID *guid, int *systemrate, FMOD_SPEAKERMODE *speakermode, int *speakermodechannels, FMOD_DRIVER_STATE *state)` | — | `RESULT FMOD_System_GetRecordDriverInfo(IntPtr system, int id, IntPtr name, int namelen, out Guid guid, out int systemrate, out SPEAKERMODE speakermode, out int speakermodechannels, out DRIVER_STATE state);` |
| `FMOD_RESULT FMOD_System_GetRecordPosition(void *system, int id, unsigned int *position)` | — | `RESULT FMOD_System_GetRecordPosition(IntPtr system, int id, out uint position);` |
| `FMOD_RESULT FMOD_System_RecordStart(void *system, int id, void *sound, FMOD_BOOL loop)` | — | `RESULT FMOD_System_RecordStart(IntPtr system, int id, IntPtr sound, bool loop);` |
| `FMOD_RESULT FMOD_System_RecordStop(void *system, int id)` | — | `RESULT FMOD_System_RecordStop(IntPtr system, int id);` |
| `FMOD_RESULT FMOD_System_IsRecording(void *system, int id, FMOD_BOOL *recording)` | — | `RESULT FMOD_System_IsRecording(IntPtr system, int id, out bool recording);` |
| `FMOD_RESULT FMOD_System_CreateGeometry(void *system, int maxpolygons, int maxvertices, void **geometry)` | — | `RESULT FMOD_System_CreateGeometry(IntPtr system, int maxpolygons, int maxvertices, out IntPtr geometry);` |
| `FMOD_RESULT FMOD_System_SetGeometrySettings(void *system, float maxworldsize)` | — | `RESULT FMOD_System_SetGeometrySettings(IntPtr system, float maxworldsize);` |
| `FMOD_RESULT FMOD_System_GetGeometrySettings(void *system, float *maxworldsize)` | — | `RESULT FMOD_System_GetGeometrySettings(IntPtr system, out float maxworldsize);` |
| `FMOD_RESULT FMOD_System_LoadGeometry(void *system, void *data, int datasize, void **geometry)` | — | `RESULT FMOD_System_LoadGeometry(IntPtr system, IntPtr data, int datasize, out IntPtr geometry);` |
| `FMOD_RESULT FMOD_System_GetGeometryOcclusion(void *system, const FMOD_VECTOR *listener, const FMOD_VECTOR *source, float *direct, float *reverb)` | — | `RESULT FMOD_System_GetGeometryOcclusion(IntPtr system, ref VECTOR listener, ref VECTOR source, out float direct, out float reverb);` |
| `FMOD_RESULT FMOD_System_SetNetworkProxy(void *system, const char *proxy)` | — | `RESULT FMOD_System_SetNetworkProxy(IntPtr system, byte[] proxy);` |
| `FMOD_RESULT FMOD_System_GetNetworkProxy(void *system, void *proxy, int proxylen)` | — | `RESULT FMOD_System_GetNetworkProxy(IntPtr system, IntPtr proxy, int proxylen);` |
| `FMOD_RESULT FMOD_System_SetNetworkTimeout(void *system, int timeout)` | — | `RESULT FMOD_System_SetNetworkTimeout(IntPtr system, int timeout);` |
| `FMOD_RESULT FMOD_System_GetNetworkTimeout(void *system, int *timeout)` | — | `RESULT FMOD_System_GetNetworkTimeout(IntPtr system, out int timeout);` |
| `FMOD_RESULT FMOD_System_SetUserData(void *system, void *userdata)` | — | `RESULT FMOD_System_SetUserData(IntPtr system, IntPtr userdata);` |
| `FMOD_RESULT FMOD_System_GetUserData(void *system, void **userdata)` | — | `RESULT FMOD_System_GetUserData(IntPtr system, out IntPtr userdata);` |

### FMOD.Geometry  — `fmod`  (20 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Geometry_Release(void *geometry)` | — | `RESULT FMOD_Geometry_Release(IntPtr geometry);` |
| `FMOD_RESULT FMOD_Geometry_AddPolygon(void *geometry, float directocclusion, float reverbocclusion, FMOD_BOOL doublesided, int numvertices, FMOD_VECTOR *vertices, int *polygonindex)` | — | `RESULT FMOD_Geometry_AddPolygon(IntPtr geometry, float directocclusion, float reverbocclusion, bool doublesided, int numvertices, VECTOR[] vertices, out int polygonindex);` |
| `FMOD_RESULT FMOD_Geometry_GetNumPolygons(void *geometry, int *numpolygons)` | — | `RESULT FMOD_Geometry_GetNumPolygons(IntPtr geometry, out int numpolygons);` |
| `FMOD_RESULT FMOD_Geometry_GetMaxPolygons(void *geometry, int *maxpolygons, int *maxvertices)` | — | `RESULT FMOD_Geometry_GetMaxPolygons(IntPtr geometry, out int maxpolygons, out int maxvertices);` |
| `FMOD_RESULT FMOD_Geometry_GetPolygonNumVertices(void *geometry, int index, int *numvertices)` | — | `RESULT FMOD_Geometry_GetPolygonNumVertices(IntPtr geometry, int index, out int numvertices);` |
| `FMOD_RESULT FMOD_Geometry_SetPolygonVertex(void *geometry, int index, int vertexindex, const FMOD_VECTOR *vertex)` | — | `RESULT FMOD_Geometry_SetPolygonVertex(IntPtr geometry, int index, int vertexindex, ref VECTOR vertex);` |
| `FMOD_RESULT FMOD_Geometry_GetPolygonVertex(void *geometry, int index, int vertexindex, FMOD_VECTOR *vertex)` | — | `RESULT FMOD_Geometry_GetPolygonVertex(IntPtr geometry, int index, int vertexindex, out VECTOR vertex);` |
| `FMOD_RESULT FMOD_Geometry_SetPolygonAttributes(void *geometry, int index, float directocclusion, float reverbocclusion, FMOD_BOOL doublesided)` | — | `RESULT FMOD_Geometry_SetPolygonAttributes(IntPtr geometry, int index, float directocclusion, float reverbocclusion, bool doublesided);` |
| `FMOD_RESULT FMOD_Geometry_GetPolygonAttributes(void *geometry, int index, float *directocclusion, float *reverbocclusion, FMOD_BOOL *doublesided)` | — | `RESULT FMOD_Geometry_GetPolygonAttributes(IntPtr geometry, int index, out float directocclusion, out float reverbocclusion, out bool doublesided);` |
| `FMOD_RESULT FMOD_Geometry_SetActive(void *geometry, FMOD_BOOL active)` | — | `RESULT FMOD_Geometry_SetActive(IntPtr geometry, bool active);` |
| `FMOD_RESULT FMOD_Geometry_GetActive(void *geometry, FMOD_BOOL *active)` | — | `RESULT FMOD_Geometry_GetActive(IntPtr geometry, out bool active);` |
| `FMOD_RESULT FMOD_Geometry_SetRotation(void *geometry, const FMOD_VECTOR *forward, const FMOD_VECTOR *up)` | — | `RESULT FMOD_Geometry_SetRotation(IntPtr geometry, ref VECTOR forward, ref VECTOR up);` |
| `FMOD_RESULT FMOD_Geometry_GetRotation(void *geometry, FMOD_VECTOR *forward, FMOD_VECTOR *up)` | — | `RESULT FMOD_Geometry_GetRotation(IntPtr geometry, out VECTOR forward, out VECTOR up);` |
| `FMOD_RESULT FMOD_Geometry_SetPosition(void *geometry, const FMOD_VECTOR *position)` | — | `RESULT FMOD_Geometry_SetPosition(IntPtr geometry, ref VECTOR position);` |
| `FMOD_RESULT FMOD_Geometry_GetPosition(void *geometry, FMOD_VECTOR *position)` | — | `RESULT FMOD_Geometry_GetPosition(IntPtr geometry, out VECTOR position);` |
| `FMOD_RESULT FMOD_Geometry_SetScale(void *geometry, const FMOD_VECTOR *scale)` | — | `RESULT FMOD_Geometry_SetScale(IntPtr geometry, ref VECTOR scale);` |
| `FMOD_RESULT FMOD_Geometry_GetScale(void *geometry, FMOD_VECTOR *scale)` | — | `RESULT FMOD_Geometry_GetScale(IntPtr geometry, out VECTOR scale);` |
| `FMOD_RESULT FMOD_Geometry_Save(void *geometry, void *data, int *datasize)` | — | `RESULT FMOD_Geometry_Save(IntPtr geometry, IntPtr data, out int datasize);` |
| `FMOD_RESULT FMOD_Geometry_SetUserData(void *geometry, void *userdata)` | — | `RESULT FMOD_Geometry_SetUserData(IntPtr geometry, IntPtr userdata);` |
| `FMOD_RESULT FMOD_Geometry_GetUserData(void *geometry, void **userdata)` | — | `RESULT FMOD_Geometry_GetUserData(IntPtr geometry, out IntPtr userdata);` |

### FMOD.Memory  — `fmod`  (2 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Memory_Initialize(void *poolmem, int poollen, FMOD_MEMORY_ALLOC_CALLBACK useralloc, FMOD_MEMORY_REALLOC_CALLBACK userrealloc, FMOD_MEMORY_FREE_CALLBACK userfree, FMOD_MEMORY_TYPE memtypeflags)` | — | `RESULT FMOD_Memory_Initialize(IntPtr poolmem, int poollen, MEMORY_ALLOC_CALLBACK useralloc, MEMORY_REALLOC_CALLBACK userrealloc, MEMORY_FREE_CALLBACK userfree, MEMORY_TYPE memtypeflags);` |
| `FMOD_RESULT FMOD_Memory_GetStats(int *currentalloced, int *maxalloced, FMOD_BOOL blocking)` | — | `RESULT FMOD_Memory_GetStats(out int currentalloced, out int maxalloced, bool blocking);` |

### FMOD.Reverb3D  — `fmod`  (9 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Reverb3D_Release(void *reverb)` | — | `RESULT FMOD_Reverb3D_Release(IntPtr reverb);` |
| `FMOD_RESULT FMOD_Reverb3D_Set3DAttributes(void *reverb, const FMOD_VECTOR *position, float mindistance, float maxdistance)` | — | `RESULT FMOD_Reverb3D_Set3DAttributes(IntPtr reverb, ref VECTOR position, float mindistance, float maxdistance);` |
| `FMOD_RESULT FMOD_Reverb3D_Get3DAttributes(void *reverb, const FMOD_VECTOR *position, float *mindistance, float *maxdistance)` | — | `RESULT FMOD_Reverb3D_Get3DAttributes(IntPtr reverb, ref VECTOR position, ref float mindistance, ref float maxdistance);` |
| `FMOD_RESULT FMOD_Reverb3D_SetProperties(void *reverb, FMOD_REVERB_PROPERTIES *properties)` | — | `RESULT FMOD_Reverb3D_SetProperties(IntPtr reverb, ref REVERB_PROPERTIES properties);` |
| `FMOD_RESULT FMOD_Reverb3D_GetProperties(void *reverb, FMOD_REVERB_PROPERTIES *properties)` | — | `RESULT FMOD_Reverb3D_GetProperties(IntPtr reverb, ref REVERB_PROPERTIES properties);` |
| `FMOD_RESULT FMOD_Reverb3D_SetActive(void *reverb, FMOD_BOOL active)` | — | `RESULT FMOD_Reverb3D_SetActive(IntPtr reverb, bool active);` |
| `FMOD_RESULT FMOD_Reverb3D_GetActive(void *reverb, FMOD_BOOL *active)` | — | `RESULT FMOD_Reverb3D_GetActive(IntPtr reverb, out bool active);` |
| `FMOD_RESULT FMOD_Reverb3D_SetUserData(void *reverb, void *userdata)` | — | `RESULT FMOD_Reverb3D_SetUserData(IntPtr reverb, IntPtr userdata);` |
| `FMOD_RESULT FMOD_Reverb3D_GetUserData(void *reverb, void **userdata)` | — | `RESULT FMOD_Reverb3D_GetUserData(IntPtr reverb, out IntPtr userdata);` |

### FMOD.Sound  — `fmod`  (43 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Sound_Release(void *sound)` | — | `RESULT FMOD_Sound_Release(IntPtr sound);` |
| `FMOD_RESULT FMOD_Sound_GetSystemObject(void *sound, void **system)` | — | `RESULT FMOD_Sound_GetSystemObject(IntPtr sound, out IntPtr system);` |
| `FMOD_RESULT FMOD_Sound_Lock(void *sound, unsigned int offset, unsigned int length, void **ptr1, void **ptr2, unsigned int *len1, unsigned int *len2)` | — | `RESULT FMOD_Sound_Lock(IntPtr sound, uint offset, uint length, out IntPtr ptr1, out IntPtr ptr2, out uint len1, out uint len2);` |
| `FMOD_RESULT FMOD_Sound_Unlock(void *sound, void *ptr1, void *ptr2, unsigned int len1, unsigned int len2)` | — | `RESULT FMOD_Sound_Unlock(IntPtr sound, IntPtr ptr1, IntPtr ptr2, uint len1, uint len2);` |
| `FMOD_RESULT FMOD_Sound_SetDefaults(void *sound, float frequency, int priority)` | — | `RESULT FMOD_Sound_SetDefaults(IntPtr sound, float frequency, int priority);` |
| `FMOD_RESULT FMOD_Sound_GetDefaults(void *sound, float *frequency, int *priority)` | — | `RESULT FMOD_Sound_GetDefaults(IntPtr sound, out float frequency, out int priority);` |
| `FMOD_RESULT FMOD_Sound_Set3DMinMaxDistance(void *sound, float min, float max)` | — | `RESULT FMOD_Sound_Set3DMinMaxDistance(IntPtr sound, float min, float max);` |
| `FMOD_RESULT FMOD_Sound_Get3DMinMaxDistance(void *sound, float *min, float *max)` | — | `RESULT FMOD_Sound_Get3DMinMaxDistance(IntPtr sound, out float min, out float max);` |
| `FMOD_RESULT FMOD_Sound_Set3DConeSettings(void *sound, float insideconeangle, float outsideconeangle, float outsidevolume)` | — | `RESULT FMOD_Sound_Set3DConeSettings(IntPtr sound, float insideconeangle, float outsideconeangle, float outsidevolume);` |
| `FMOD_RESULT FMOD_Sound_Get3DConeSettings(void *sound, float *insideconeangle, float *outsideconeangle, float *outsidevolume)` | — | `RESULT FMOD_Sound_Get3DConeSettings(IntPtr sound, out float insideconeangle, out float outsideconeangle, out float outsidevolume);` |
| `FMOD_RESULT FMOD_Sound_Set3DCustomRolloff(void *sound, const FMOD_VECTOR *points, int numpoints)` | — | `RESULT FMOD_Sound_Set3DCustomRolloff(IntPtr sound, ref VECTOR points, int numpoints);` |
| `FMOD_RESULT FMOD_Sound_Get3DCustomRolloff(void *sound, void **points, int *numpoints)` | — | `RESULT FMOD_Sound_Get3DCustomRolloff(IntPtr sound, out IntPtr points, out int numpoints);` |
| `FMOD_RESULT FMOD_Sound_GetSubSound(void *sound, int index, void **subsound)` | — | `RESULT FMOD_Sound_GetSubSound(IntPtr sound, int index, out IntPtr subsound);` |
| `FMOD_RESULT FMOD_Sound_GetSubSoundParent(void *sound, void **parentsound)` | — | `RESULT FMOD_Sound_GetSubSoundParent(IntPtr sound, out IntPtr parentsound);` |
| `FMOD_RESULT FMOD_Sound_GetName(void *sound, void *name, int namelen)` | — | `RESULT FMOD_Sound_GetName(IntPtr sound, IntPtr name, int namelen);` |
| `FMOD_RESULT FMOD_Sound_GetLength(void *sound, unsigned int *length, FMOD_TIMEUNIT lengthtype)` | — | `RESULT FMOD_Sound_GetLength(IntPtr sound, out uint length, TIMEUNIT lengthtype);` |
| `FMOD_RESULT FMOD_Sound_GetFormat(void *sound, FMOD_SOUND_TYPE *type, FMOD_SOUND_FORMAT *format, int *channels, int *bits)` | — | `RESULT FMOD_Sound_GetFormat(IntPtr sound, out SOUND_TYPE type, out SOUND_FORMAT format, out int channels, out int bits);` |
| `FMOD_RESULT FMOD_Sound_GetNumSubSounds(void *sound, int *numsubsounds)` | — | `RESULT FMOD_Sound_GetNumSubSounds(IntPtr sound, out int numsubsounds);` |
| `FMOD_RESULT FMOD_Sound_GetNumTags(void *sound, int *numtags, int *numtagsupdated)` | — | `RESULT FMOD_Sound_GetNumTags(IntPtr sound, out int numtags, out int numtagsupdated);` |
| `FMOD_RESULT FMOD_Sound_GetTag(void *sound, const char *name, int index, FMOD_TAG *tag)` | — | `RESULT FMOD_Sound_GetTag(IntPtr sound, string name, int index, out TAG tag);` |
| `FMOD_RESULT FMOD_Sound_GetOpenState(void *sound, FMOD_OPENSTATE *openstate, unsigned int *percentbuffered, FMOD_BOOL *starving, FMOD_BOOL *diskbusy)` | — | `RESULT FMOD_Sound_GetOpenState(IntPtr sound, out OPENSTATE openstate, out uint percentbuffered, out bool starving, out bool diskbusy);` |
| `FMOD_RESULT FMOD_Sound_ReadData(void *sound, void *buffer, unsigned int length, unsigned int *read)` | — | `RESULT FMOD_Sound_ReadData(IntPtr sound, IntPtr buffer, uint length, out uint read);` |
| `FMOD_RESULT FMOD_Sound_SeekData(void *sound, unsigned int pcm)` | — | `RESULT FMOD_Sound_SeekData(IntPtr sound, uint pcm);` |
| `FMOD_RESULT FMOD_Sound_SetSoundGroup(void *sound, void *soundgroup)` | — | `RESULT FMOD_Sound_SetSoundGroup(IntPtr sound, IntPtr soundgroup);` |
| `FMOD_RESULT FMOD_Sound_GetSoundGroup(void *sound, void **soundgroup)` | — | `RESULT FMOD_Sound_GetSoundGroup(IntPtr sound, out IntPtr soundgroup);` |
| `FMOD_RESULT FMOD_Sound_GetNumSyncPoints(void *sound, int *numsyncpoints)` | — | `RESULT FMOD_Sound_GetNumSyncPoints(IntPtr sound, out int numsyncpoints);` |
| `FMOD_RESULT FMOD_Sound_GetSyncPoint(void *sound, int index, void **point)` | — | `RESULT FMOD_Sound_GetSyncPoint(IntPtr sound, int index, out IntPtr point);` |
| `FMOD_RESULT FMOD_Sound_GetSyncPointInfo(void *sound, void *point, void *name, int namelen, unsigned int *offset, FMOD_TIMEUNIT offsettype)` | — | `RESULT FMOD_Sound_GetSyncPointInfo(IntPtr sound, IntPtr point, IntPtr name, int namelen, out uint offset, TIMEUNIT offsettype);` |
| `FMOD_RESULT FMOD_Sound_AddSyncPoint(void *sound, unsigned int offset, FMOD_TIMEUNIT offsettype, const char *name, void **point)` | — | `RESULT FMOD_Sound_AddSyncPoint(IntPtr sound, uint offset, TIMEUNIT offsettype, string name, out IntPtr point);` |
| `FMOD_RESULT FMOD_Sound_DeleteSyncPoint(void *sound, void *point)` | — | `RESULT FMOD_Sound_DeleteSyncPoint(IntPtr sound, IntPtr point);` |
| `FMOD_RESULT FMOD_Sound_SetMode(void *sound, FMOD_MODE mode)` | — | `RESULT FMOD_Sound_SetMode(IntPtr sound, MODE mode);` |
| `FMOD_RESULT FMOD_Sound_GetMode(void *sound, FMOD_MODE *mode)` | — | `RESULT FMOD_Sound_GetMode(IntPtr sound, out MODE mode);` |
| `FMOD_RESULT FMOD_Sound_SetLoopCount(void *sound, int loopcount)` | — | `RESULT FMOD_Sound_SetLoopCount(IntPtr sound, int loopcount);` |
| `FMOD_RESULT FMOD_Sound_GetLoopCount(void *sound, int *loopcount)` | — | `RESULT FMOD_Sound_GetLoopCount(IntPtr sound, out int loopcount);` |
| `FMOD_RESULT FMOD_Sound_SetLoopPoints(void *sound, unsigned int loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int loopend, FMOD_TIMEUNIT loopendtype)` | — | `RESULT FMOD_Sound_SetLoopPoints(IntPtr sound, uint loopstart, TIMEUNIT loopstarttype, uint loopend, TIMEUNIT loopendtype);` |
| `FMOD_RESULT FMOD_Sound_GetLoopPoints(void *sound, unsigned int *loopstart, FMOD_TIMEUNIT loopstarttype, unsigned int *loopend, FMOD_TIMEUNIT loopendtype)` | — | `RESULT FMOD_Sound_GetLoopPoints(IntPtr sound, out uint loopstart, TIMEUNIT loopstarttype, out uint loopend, TIMEUNIT loopendtype);` |
| `FMOD_RESULT FMOD_Sound_GetMusicNumChannels(void *sound, int *numchannels)` | — | `RESULT FMOD_Sound_GetMusicNumChannels(IntPtr sound, out int numchannels);` |
| `FMOD_RESULT FMOD_Sound_SetMusicChannelVolume(void *sound, int channel, float volume)` | — | `RESULT FMOD_Sound_SetMusicChannelVolume(IntPtr sound, int channel, float volume);` |
| `FMOD_RESULT FMOD_Sound_GetMusicChannelVolume(void *sound, int channel, float *volume)` | — | `RESULT FMOD_Sound_GetMusicChannelVolume(IntPtr sound, int channel, out float volume);` |
| `FMOD_RESULT FMOD_Sound_SetMusicSpeed(void *sound, float speed)` | — | `RESULT FMOD_Sound_SetMusicSpeed(IntPtr sound, float speed);` |
| `FMOD_RESULT FMOD_Sound_GetMusicSpeed(void *sound, float *speed)` | — | `RESULT FMOD_Sound_GetMusicSpeed(IntPtr sound, out float speed);` |
| `FMOD_RESULT FMOD_Sound_SetUserData(void *sound, void *userdata)` | — | `RESULT FMOD_Sound_SetUserData(IntPtr sound, IntPtr userdata);` |
| `FMOD_RESULT FMOD_Sound_GetUserData(void *sound, void **userdata)` | — | `RESULT FMOD_Sound_GetUserData(IntPtr sound, out IntPtr userdata);` |

### FMOD.SoundGroup  — `fmod`  (17 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_SoundGroup_Release(void *soundgroup)` | — | `RESULT FMOD_SoundGroup_Release(IntPtr soundgroup);` |
| `FMOD_RESULT FMOD_SoundGroup_GetSystemObject(void *soundgroup, void **system)` | — | `RESULT FMOD_SoundGroup_GetSystemObject(IntPtr soundgroup, out IntPtr system);` |
| `FMOD_RESULT FMOD_SoundGroup_SetMaxAudible(void *soundgroup, int maxaudible)` | — | `RESULT FMOD_SoundGroup_SetMaxAudible(IntPtr soundgroup, int maxaudible);` |
| `FMOD_RESULT FMOD_SoundGroup_GetMaxAudible(void *soundgroup, int *maxaudible)` | — | `RESULT FMOD_SoundGroup_GetMaxAudible(IntPtr soundgroup, out int maxaudible);` |
| `FMOD_RESULT FMOD_SoundGroup_SetMaxAudibleBehavior(void *soundgroup, FMOD_SOUNDGROUP_BEHAVIOR behavior)` | — | `RESULT FMOD_SoundGroup_SetMaxAudibleBehavior(IntPtr soundgroup, SOUNDGROUP_BEHAVIOR behavior);` |
| `FMOD_RESULT FMOD_SoundGroup_GetMaxAudibleBehavior(void *soundgroup, FMOD_SOUNDGROUP_BEHAVIOR *behavior)` | — | `RESULT FMOD_SoundGroup_GetMaxAudibleBehavior(IntPtr soundgroup, out SOUNDGROUP_BEHAVIOR behavior);` |
| `FMOD_RESULT FMOD_SoundGroup_SetMuteFadeSpeed(void *soundgroup, float speed)` | — | `RESULT FMOD_SoundGroup_SetMuteFadeSpeed(IntPtr soundgroup, float speed);` |
| `FMOD_RESULT FMOD_SoundGroup_GetMuteFadeSpeed(void *soundgroup, float *speed)` | — | `RESULT FMOD_SoundGroup_GetMuteFadeSpeed(IntPtr soundgroup, out float speed);` |
| `FMOD_RESULT FMOD_SoundGroup_SetVolume(void *soundgroup, float volume)` | — | `RESULT FMOD_SoundGroup_SetVolume(IntPtr soundgroup, float volume);` |
| `FMOD_RESULT FMOD_SoundGroup_GetVolume(void *soundgroup, float *volume)` | — | `RESULT FMOD_SoundGroup_GetVolume(IntPtr soundgroup, out float volume);` |
| `FMOD_RESULT FMOD_SoundGroup_Stop(void *soundgroup)` | — | `RESULT FMOD_SoundGroup_Stop(IntPtr soundgroup);` |
| `FMOD_RESULT FMOD_SoundGroup_GetName(void *soundgroup, void *name, int namelen)` | — | `RESULT FMOD_SoundGroup_GetName(IntPtr soundgroup, IntPtr name, int namelen);` |
| `FMOD_RESULT FMOD_SoundGroup_GetNumSounds(void *soundgroup, int *numsounds)` | — | `RESULT FMOD_SoundGroup_GetNumSounds(IntPtr soundgroup, out int numsounds);` |
| `FMOD_RESULT FMOD_SoundGroup_GetSound(void *soundgroup, int index, void **sound)` | — | `RESULT FMOD_SoundGroup_GetSound(IntPtr soundgroup, int index, out IntPtr sound);` |
| `FMOD_RESULT FMOD_SoundGroup_GetNumPlaying(void *soundgroup, int *numplaying)` | — | `RESULT FMOD_SoundGroup_GetNumPlaying(IntPtr soundgroup, out int numplaying);` |
| `FMOD_RESULT FMOD_SoundGroup_SetUserData(void *soundgroup, void *userdata)` | — | `RESULT FMOD_SoundGroup_SetUserData(IntPtr soundgroup, IntPtr userdata);` |
| `FMOD_RESULT FMOD_SoundGroup_GetUserData(void *soundgroup, void **userdata)` | — | `RESULT FMOD_SoundGroup_GetUserData(IntPtr soundgroup, out IntPtr userdata);` |

### FMOD.Studio.Bank  — `fmodstudio`  (18 entry points, 1 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_BOOL FMOD_Studio_Bank_IsValid(void *bank)` | — | `bool FMOD_Studio_Bank_IsValid(IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetID(void *bank, FMOD_GUID *id)` | — | `RESULT FMOD_Studio_Bank_GetID(IntPtr bank, out Guid id);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetPath(void *bank, char *path, int size, int *retrieved)` | — | `RESULT FMOD_Studio_Bank_GetPath(IntPtr bank, [Out] byte[] path, int size, out int retrieved);` |
| `FMOD_RESULT FMOD_Studio_Bank_Unload(void *bank)` | — | `RESULT FMOD_Studio_Bank_Unload(IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_Bank_LoadSampleData(void *bank)` | YES | `RESULT FMOD_Studio_Bank_LoadSampleData(IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_Bank_UnloadSampleData(void *bank)` | — | `RESULT FMOD_Studio_Bank_UnloadSampleData(IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetLoadingState(void *bank, FMOD_STUDIO_LOADING_STATE *state)` | — | `RESULT FMOD_Studio_Bank_GetLoadingState(IntPtr bank, out LOADING_STATE state);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetSampleLoadingState(void *bank, FMOD_STUDIO_LOADING_STATE *state)` | — | `RESULT FMOD_Studio_Bank_GetSampleLoadingState(IntPtr bank, out LOADING_STATE state);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetStringCount(void *bank, int *count)` | — | `RESULT FMOD_Studio_Bank_GetStringCount(IntPtr bank, out int count);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetStringInfo(void *bank, int index, FMOD_GUID *id, char *path, int size, int *retrieved)` | — | `RESULT FMOD_Studio_Bank_GetStringInfo(IntPtr bank, int index, out Guid id, [Out] byte[] path, int size, out int retrieved);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetEventCount(void *bank, int *count)` | — | `RESULT FMOD_Studio_Bank_GetEventCount(IntPtr bank, out int count);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetEventList(void *bank, void **array, int capacity, int *count)` | — | `RESULT FMOD_Studio_Bank_GetEventList(IntPtr bank, IntPtr[] array, int capacity, out int count);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetBusCount(void *bank, int *count)` | — | `RESULT FMOD_Studio_Bank_GetBusCount(IntPtr bank, out int count);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetBusList(void *bank, void **array, int capacity, int *count)` | — | `RESULT FMOD_Studio_Bank_GetBusList(IntPtr bank, IntPtr[] array, int capacity, out int count);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetVCACount(void *bank, int *count)` | — | `RESULT FMOD_Studio_Bank_GetVCACount(IntPtr bank, out int count);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetVCAList(void *bank, void **array, int capacity, int *count)` | — | `RESULT FMOD_Studio_Bank_GetVCAList(IntPtr bank, IntPtr[] array, int capacity, out int count);` |
| `FMOD_RESULT FMOD_Studio_Bank_GetUserData(void *studiosystem, void **userdata)` | — | `RESULT FMOD_Studio_Bank_GetUserData(IntPtr studiosystem, out IntPtr userdata);` |
| `FMOD_RESULT FMOD_Studio_Bank_SetUserData(void *studiosystem, void *userdata)` | — | `RESULT FMOD_Studio_Bank_SetUserData(IntPtr studiosystem, IntPtr userdata);` |

### FMOD.Studio.Bus  — `fmodstudio`  (13 entry points, 4 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_BOOL FMOD_Studio_Bus_IsValid(void *bus)` | — | `bool FMOD_Studio_Bus_IsValid(IntPtr bus);` |
| `FMOD_RESULT FMOD_Studio_Bus_GetID(void *bus, FMOD_GUID *id)` | — | `RESULT FMOD_Studio_Bus_GetID(IntPtr bus, out Guid id);` |
| `FMOD_RESULT FMOD_Studio_Bus_GetPath(void *bus, char *path, int size, int *retrieved)` | — | `RESULT FMOD_Studio_Bus_GetPath(IntPtr bus, [Out] byte[] path, int size, out int retrieved);` |
| `FMOD_RESULT FMOD_Studio_Bus_GetVolume(void *bus, float *volume, float *finalvolume)` | — | `RESULT FMOD_Studio_Bus_GetVolume(IntPtr bus, out float volume, out float finalvolume);` |
| `FMOD_RESULT FMOD_Studio_Bus_SetVolume(void *bus, float volume)` | — | `RESULT FMOD_Studio_Bus_SetVolume(IntPtr bus, float volume);` |
| `FMOD_RESULT FMOD_Studio_Bus_GetPaused(void *bus, FMOD_BOOL *paused)` | YES | `RESULT FMOD_Studio_Bus_GetPaused(IntPtr bus, out bool paused);` |
| `FMOD_RESULT FMOD_Studio_Bus_SetPaused(void *bus, FMOD_BOOL paused)` | YES | `RESULT FMOD_Studio_Bus_SetPaused(IntPtr bus, bool paused);` |
| `FMOD_RESULT FMOD_Studio_Bus_GetMute(void *bus, FMOD_BOOL *mute)` | — | `RESULT FMOD_Studio_Bus_GetMute(IntPtr bus, out bool mute);` |
| `FMOD_RESULT FMOD_Studio_Bus_SetMute(void *bus, FMOD_BOOL mute)` | YES | `RESULT FMOD_Studio_Bus_SetMute(IntPtr bus, bool mute);` |
| `FMOD_RESULT FMOD_Studio_Bus_StopAllEvents(void *bus, FMOD_STUDIO_STOP_MODE mode)` | YES | `RESULT FMOD_Studio_Bus_StopAllEvents(IntPtr bus, STOP_MODE mode);` |
| `FMOD_RESULT FMOD_Studio_Bus_LockChannelGroup(void *bus)` | — | `RESULT FMOD_Studio_Bus_LockChannelGroup(IntPtr bus);` |
| `FMOD_RESULT FMOD_Studio_Bus_UnlockChannelGroup(void *bus)` | — | `RESULT FMOD_Studio_Bus_UnlockChannelGroup(IntPtr bus);` |
| `FMOD_RESULT FMOD_Studio_Bus_GetChannelGroup(void *bus, void **group)` | — | `RESULT FMOD_Studio_Bus_GetChannelGroup(IntPtr bus, out IntPtr group);` |

### FMOD.Studio.CommandReplay  — `fmodstudio`  (22 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_BOOL FMOD_Studio_CommandReplay_IsValid(void *replay)` | — | `bool FMOD_Studio_CommandReplay_IsValid(IntPtr replay);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetSystem(void *replay, void **system)` | — | `RESULT FMOD_Studio_CommandReplay_GetSystem(IntPtr replay, out IntPtr system);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetLength(void *replay, float *totalTime)` | — | `RESULT FMOD_Studio_CommandReplay_GetLength(IntPtr replay, out float totalTime);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandCount(void *replay, int *count)` | — | `RESULT FMOD_Studio_CommandReplay_GetCommandCount(IntPtr replay, out int count);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandInfo(void *replay, int commandIndex, FMOD_STUDIO_COMMAND_INFO_INTERNAL *info)` | — | `RESULT FMOD_Studio_CommandReplay_GetCommandInfo(IntPtr replay, int commandIndex, out COMMAND_INFO_INTERNAL info);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandString(void *replay, int commandIndex, char *description, int capacity)` | — | `RESULT FMOD_Studio_CommandReplay_GetCommandString(IntPtr replay, int commandIndex, [Out] byte[] description, int capacity);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetCommandAtTime(void *replay, float time, int *commandIndex)` | — | `RESULT FMOD_Studio_CommandReplay_GetCommandAtTime(IntPtr replay, float time, out int commandIndex);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SetBankPath(void *replay, const char *bankPath)` | — | `RESULT FMOD_Studio_CommandReplay_SetBankPath(IntPtr replay, byte[] bankPath);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_Start(void *replay)` | — | `RESULT FMOD_Studio_CommandReplay_Start(IntPtr replay);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_Stop(void *replay)` | — | `RESULT FMOD_Studio_CommandReplay_Stop(IntPtr replay);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SeekToTime(void *replay, float time)` | — | `RESULT FMOD_Studio_CommandReplay_SeekToTime(IntPtr replay, float time);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SeekToCommand(void *replay, int commandIndex)` | — | `RESULT FMOD_Studio_CommandReplay_SeekToCommand(IntPtr replay, int commandIndex);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetPaused(void *replay, FMOD_BOOL *paused)` | — | `RESULT FMOD_Studio_CommandReplay_GetPaused(IntPtr replay, out bool paused);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SetPaused(void *replay, FMOD_BOOL paused)` | — | `RESULT FMOD_Studio_CommandReplay_SetPaused(IntPtr replay, bool paused);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetPlaybackState(void *replay, FMOD_STUDIO_PLAYBACK_STATE *state)` | — | `RESULT FMOD_Studio_CommandReplay_GetPlaybackState(IntPtr replay, out PLAYBACK_STATE state);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetCurrentCommand(void *replay, int *commandIndex, float *currentTime)` | — | `RESULT FMOD_Studio_CommandReplay_GetCurrentCommand(IntPtr replay, out int commandIndex, out float currentTime);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_Release(void *replay)` | — | `RESULT FMOD_Studio_CommandReplay_Release(IntPtr replay);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SetFrameCallback(void *replay, FMOD_STUDIO_COMMANDREPLAY_FRAME_CALLBACK callback)` | — | `RESULT FMOD_Studio_CommandReplay_SetFrameCallback(IntPtr replay, COMMANDREPLAY_FRAME_CALLBACK callback);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SetLoadBankCallback(void *replay, FMOD_STUDIO_COMMANDREPLAY_LOAD_BANK_CALLBACK callback)` | — | `RESULT FMOD_Studio_CommandReplay_SetLoadBankCallback(IntPtr replay, COMMANDREPLAY_LOAD_BANK_CALLBACK callback);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SetCreateInstanceCallback(void *replay, FMOD_STUDIO_COMMANDREPLAY_CREATE_INSTANCE_CALLBACK callback)` | — | `RESULT FMOD_Studio_CommandReplay_SetCreateInstanceCallback(IntPtr replay, COMMANDREPLAY_CREATE_INSTANCE_CALLBACK callback);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_GetUserData(void *replay, void **userdata)` | — | `RESULT FMOD_Studio_CommandReplay_GetUserData(IntPtr replay, out IntPtr userdata);` |
| `FMOD_RESULT FMOD_Studio_CommandReplay_SetUserData(void *replay, void *userdata)` | — | `RESULT FMOD_Studio_CommandReplay_SetUserData(IntPtr replay, IntPtr userdata);` |

### FMOD.Studio.EventDescription  — `fmodstudio`  (28 entry points, 7 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_BOOL FMOD_Studio_EventDescription_IsValid(void *eventdescription)` | — | `bool FMOD_Studio_EventDescription_IsValid(IntPtr eventdescription);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetID(void *eventdescription, FMOD_GUID *id)` | — | `RESULT FMOD_Studio_EventDescription_GetID(IntPtr eventdescription, out Guid id);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetPath(void *eventdescription, char *path, int size, int *retrieved)` | YES | `RESULT FMOD_Studio_EventDescription_GetPath(IntPtr eventdescription, [Out] byte[] path, int size, out int retrieved);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetParameterCount(void *eventdescription, int *count)` | — | `RESULT FMOD_Studio_EventDescription_GetParameterCount(IntPtr eventdescription, out int count);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetParameterByIndex(void *eventdescription, int index, FMOD_STUDIO_PARAMETER_DESCRIPTION_INTERNAL *parameter)` | — | `RESULT FMOD_Studio_EventDescription_GetParameterByIndex(IntPtr eventdescription, int index, out PARAMETER_DESCRIPTION_INTERNAL parameter);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetParameter(void *eventdescription, const char *name, FMOD_STUDIO_PARAMETER_DESCRIPTION_INTERNAL *parameter)` | — | `RESULT FMOD_Studio_EventDescription_GetParameter(IntPtr eventdescription, byte[] name, out PARAMETER_DESCRIPTION_INTERNAL parameter);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetUserPropertyCount(void *eventdescription, int *count)` | — | `RESULT FMOD_Studio_EventDescription_GetUserPropertyCount(IntPtr eventdescription, out int count);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetUserPropertyByIndex(void *eventdescription, int index, FMOD_STUDIO_USER_PROPERTY_INTERNAL *property)` | — | `RESULT FMOD_Studio_EventDescription_GetUserPropertyByIndex(IntPtr eventdescription, int index, out USER_PROPERTY_INTERNAL property);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetUserProperty(void *eventdescription, const char *name, FMOD_STUDIO_USER_PROPERTY_INTERNAL *property)` | — | `RESULT FMOD_Studio_EventDescription_GetUserProperty(IntPtr eventdescription, byte[] name, out USER_PROPERTY_INTERNAL property);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetLength(void *eventdescription, int *length)` | — | `RESULT FMOD_Studio_EventDescription_GetLength(IntPtr eventdescription, out int length);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetMinimumDistance(void *eventdescription, float *distance)` | — | `RESULT FMOD_Studio_EventDescription_GetMinimumDistance(IntPtr eventdescription, out float distance);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetMaximumDistance(void *eventdescription, float *distance)` | — | `RESULT FMOD_Studio_EventDescription_GetMaximumDistance(IntPtr eventdescription, out float distance);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetSoundSize(void *eventdescription, float *size)` | — | `RESULT FMOD_Studio_EventDescription_GetSoundSize(IntPtr eventdescription, out float size);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_IsSnapshot(void *eventdescription, FMOD_BOOL *snapshot)` | — | `RESULT FMOD_Studio_EventDescription_IsSnapshot(IntPtr eventdescription, out bool snapshot);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_IsOneshot(void *eventdescription, FMOD_BOOL *oneshot)` | YES | `RESULT FMOD_Studio_EventDescription_IsOneshot(IntPtr eventdescription, out bool oneshot);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_IsStream(void *eventdescription, FMOD_BOOL *isStream)` | — | `RESULT FMOD_Studio_EventDescription_IsStream(IntPtr eventdescription, out bool isStream);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_Is3D(void *eventdescription, FMOD_BOOL *is3D)` | YES | `RESULT FMOD_Studio_EventDescription_Is3D(IntPtr eventdescription, out bool is3D);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_HasCue(void *eventdescription, FMOD_BOOL *cue)` | — | `RESULT FMOD_Studio_EventDescription_HasCue(IntPtr eventdescription, out bool cue);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_CreateInstance(void *eventdescription, void **instance)` | YES | `RESULT FMOD_Studio_EventDescription_CreateInstance(IntPtr eventdescription, out IntPtr instance);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetInstanceCount(void *eventdescription, int *count)` | YES | `RESULT FMOD_Studio_EventDescription_GetInstanceCount(IntPtr eventdescription, out int count);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetInstanceList(void *eventdescription, void **array, int capacity, int *count)` | — | `RESULT FMOD_Studio_EventDescription_GetInstanceList(IntPtr eventdescription, IntPtr[] array, int capacity, out int count);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_LoadSampleData(void *eventdescription)` | YES | `RESULT FMOD_Studio_EventDescription_LoadSampleData(IntPtr eventdescription);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_UnloadSampleData(void *eventdescription)` | YES | `RESULT FMOD_Studio_EventDescription_UnloadSampleData(IntPtr eventdescription);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetSampleLoadingState(void *eventdescription, FMOD_STUDIO_LOADING_STATE *state)` | — | `RESULT FMOD_Studio_EventDescription_GetSampleLoadingState(IntPtr eventdescription, out LOADING_STATE state);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_ReleaseAllInstances(void *eventdescription)` | — | `RESULT FMOD_Studio_EventDescription_ReleaseAllInstances(IntPtr eventdescription);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_SetCallback(void *eventdescription, FMOD_STUDIO_EVENT_CALLBACK callback, FMOD_STUDIO_EVENT_CALLBACK_TYPE callbackmask)` | — | `RESULT FMOD_Studio_EventDescription_SetCallback(IntPtr eventdescription, EVENT_CALLBACK callback, EVENT_CALLBACK_TYPE callbackmask);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_GetUserData(void *eventdescription, void **userdata)` | — | `RESULT FMOD_Studio_EventDescription_GetUserData(IntPtr eventdescription, out IntPtr userdata);` |
| `FMOD_RESULT FMOD_Studio_EventDescription_SetUserData(void *eventdescription, void *userdata)` | — | `RESULT FMOD_Studio_EventDescription_SetUserData(IntPtr eventdescription, IntPtr userdata);` |

### FMOD.Studio.EventInstance  — `fmodstudio`  (36 entry points, 10 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_BOOL FMOD_Studio_EventInstance_IsValid(void *_event)` | — | `bool FMOD_Studio_EventInstance_IsValid(IntPtr _event);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetDescription(void *_event, void **description)` | YES | `RESULT FMOD_Studio_EventInstance_GetDescription(IntPtr _event, out IntPtr description);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetVolume(void *_event, float *volume, float *finalvolume)` | — | `RESULT FMOD_Studio_EventInstance_GetVolume(IntPtr _event, out float volume, out float finalvolume);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetVolume(void *_event, float volume)` | — | `RESULT FMOD_Studio_EventInstance_SetVolume(IntPtr _event, float volume);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetPitch(void *_event, float *pitch, float *finalpitch)` | — | `RESULT FMOD_Studio_EventInstance_GetPitch(IntPtr _event, out float pitch, out float finalpitch);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetPitch(void *_event, float pitch)` | — | `RESULT FMOD_Studio_EventInstance_SetPitch(IntPtr _event, float pitch);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_Get3DAttributes(void *_event, FMOD_STUDIO_3D_ATTRIBUTES *attributes)` | — | `RESULT FMOD_Studio_EventInstance_Get3DAttributes(IntPtr _event, out _3D_ATTRIBUTES attributes);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_Set3DAttributes(void *_event, FMOD_STUDIO_3D_ATTRIBUTES *attributes)` | YES | `RESULT FMOD_Studio_EventInstance_Set3DAttributes(IntPtr _event, ref _3D_ATTRIBUTES attributes);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetListenerMask(void *_event, unsigned int *mask)` | — | `RESULT FMOD_Studio_EventInstance_GetListenerMask(IntPtr _event, out uint mask);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetListenerMask(void *_event, unsigned int mask)` | — | `RESULT FMOD_Studio_EventInstance_SetListenerMask(IntPtr _event, uint mask);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetProperty(void *_event, FMOD_STUDIO_EVENT_PROPERTY index, float *value)` | — | `RESULT FMOD_Studio_EventInstance_GetProperty(IntPtr _event, EVENT_PROPERTY index, out float value);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetProperty(void *_event, FMOD_STUDIO_EVENT_PROPERTY index, float value)` | — | `RESULT FMOD_Studio_EventInstance_SetProperty(IntPtr _event, EVENT_PROPERTY index, float value);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetReverbLevel(void *_event, int index, float *level)` | — | `RESULT FMOD_Studio_EventInstance_GetReverbLevel(IntPtr _event, int index, out float level);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetReverbLevel(void *_event, int index, float level)` | — | `RESULT FMOD_Studio_EventInstance_SetReverbLevel(IntPtr _event, int index, float level);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetPaused(void *_event, FMOD_BOOL *paused)` | YES | `RESULT FMOD_Studio_EventInstance_GetPaused(IntPtr _event, out bool paused);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetPaused(void *_event, FMOD_BOOL paused)` | YES | `RESULT FMOD_Studio_EventInstance_SetPaused(IntPtr _event, bool paused);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_Start(void *_event)` | YES | `RESULT FMOD_Studio_EventInstance_Start(IntPtr _event);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_Stop(void *_event, FMOD_STUDIO_STOP_MODE mode)` | YES | `RESULT FMOD_Studio_EventInstance_Stop(IntPtr _event, STOP_MODE mode);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetTimelinePosition(void *_event, int *position)` | — | `RESULT FMOD_Studio_EventInstance_GetTimelinePosition(IntPtr _event, out int position);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetTimelinePosition(void *_event, int position)` | — | `RESULT FMOD_Studio_EventInstance_SetTimelinePosition(IntPtr _event, int position);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetPlaybackState(void *_event, FMOD_STUDIO_PLAYBACK_STATE *state)` | YES | `RESULT FMOD_Studio_EventInstance_GetPlaybackState(IntPtr _event, out PLAYBACK_STATE state);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetChannelGroup(void *_event, void **group)` | — | `RESULT FMOD_Studio_EventInstance_GetChannelGroup(IntPtr _event, out IntPtr group);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_Release(void *_event)` | YES | `RESULT FMOD_Studio_EventInstance_Release(IntPtr _event);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_IsVirtual(void *_event, FMOD_BOOL *virtualstate)` | — | `RESULT FMOD_Studio_EventInstance_IsVirtual(IntPtr _event, out bool virtualstate);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetParameter(void *_event, const char *name, void **parameter)` | — | `RESULT FMOD_Studio_EventInstance_GetParameter(IntPtr _event, byte[] name, out IntPtr parameter);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetParameterByIndex(void *_event, int index, void **parameter)` | — | `RESULT FMOD_Studio_EventInstance_GetParameterByIndex(IntPtr _event, int index, out IntPtr parameter);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetParameterCount(void *_event, int *count)` | — | `RESULT FMOD_Studio_EventInstance_GetParameterCount(IntPtr _event, out int count);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetParameterValue(void *_event, const char *name, float *value, float *finalvalue)` | — | `RESULT FMOD_Studio_EventInstance_GetParameterValue(IntPtr _event, byte[] name, out float value, out float finalvalue);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValue(void *_event, const char *name, float value)` | YES | `RESULT FMOD_Studio_EventInstance_SetParameterValue(IntPtr _event, byte[] name, float value);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetParameterValueByIndex(void *_event, int index, float *value, float *finalvalue)` | — | `RESULT FMOD_Studio_EventInstance_GetParameterValueByIndex(IntPtr _event, int index, out float value, out float finalvalue);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValueByIndex(void *_event, int index, float value)` | — | `RESULT FMOD_Studio_EventInstance_SetParameterValueByIndex(IntPtr _event, int index, float value);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetParameterValuesByIndices(void *_event, int *indices, float *values, int count)` | — | `RESULT FMOD_Studio_EventInstance_SetParameterValuesByIndices(IntPtr _event, int[] indices, float[] values, int count);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_TriggerCue(void *_event)` | YES | `RESULT FMOD_Studio_EventInstance_TriggerCue(IntPtr _event);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetCallback(void *_event, FMOD_STUDIO_EVENT_CALLBACK callback, FMOD_STUDIO_EVENT_CALLBACK_TYPE callbackmask)` | — | `RESULT FMOD_Studio_EventInstance_SetCallback(IntPtr _event, EVENT_CALLBACK callback, EVENT_CALLBACK_TYPE callbackmask);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_GetUserData(void *_event, void **userdata)` | — | `RESULT FMOD_Studio_EventInstance_GetUserData(IntPtr _event, out IntPtr userdata);` |
| `FMOD_RESULT FMOD_Studio_EventInstance_SetUserData(void *_event, void *userdata)` | — | `RESULT FMOD_Studio_EventInstance_SetUserData(IntPtr _event, IntPtr userdata);` |

### FMOD.Studio.ParameterInstance  — `fmodstudio`  (4 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_BOOL FMOD_Studio_ParameterInstance_IsValid(void *parameter)` | — | `bool FMOD_Studio_ParameterInstance_IsValid(IntPtr parameter);` |
| `FMOD_RESULT FMOD_Studio_ParameterInstance_GetDescription(void *parameter, FMOD_STUDIO_PARAMETER_DESCRIPTION_INTERNAL *description)` | — | `RESULT FMOD_Studio_ParameterInstance_GetDescription(IntPtr parameter, out PARAMETER_DESCRIPTION_INTERNAL description);` |
| `FMOD_RESULT FMOD_Studio_ParameterInstance_GetValue(void *parameter, float *value)` | — | `RESULT FMOD_Studio_ParameterInstance_GetValue(IntPtr parameter, out float value);` |
| `FMOD_RESULT FMOD_Studio_ParameterInstance_SetValue(void *parameter, float value)` | — | `RESULT FMOD_Studio_ParameterInstance_SetValue(IntPtr parameter, float value);` |

### FMOD.Studio.System  — `fmodstudio`  (42 entry points, 11 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Studio_System_Create(void **studiosystem, unsigned int headerversion)` | YES | `RESULT FMOD_Studio_System_Create(out IntPtr studiosystem, uint headerversion);` |
| `FMOD_BOOL FMOD_Studio_System_IsValid(void *studiosystem)` | — | `bool FMOD_Studio_System_IsValid(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_SetAdvancedSettings(void *studiosystem, FMOD_STUDIO_ADVANCEDSETTINGS *settings)` | — | `RESULT FMOD_Studio_System_SetAdvancedSettings(IntPtr studiosystem, ref ADVANCEDSETTINGS settings);` |
| `FMOD_RESULT FMOD_Studio_System_GetAdvancedSettings(void *studiosystem, FMOD_STUDIO_ADVANCEDSETTINGS *settings)` | — | `RESULT FMOD_Studio_System_GetAdvancedSettings(IntPtr studiosystem, out ADVANCEDSETTINGS settings);` |
| `FMOD_RESULT FMOD_Studio_System_Initialize(void *studiosystem, int maxchannels, FMOD_STUDIO_INITFLAGS studioFlags, FMOD_INITFLAGS flags, void *extradriverdata)` | YES | `RESULT FMOD_Studio_System_Initialize(IntPtr studiosystem, int maxchannels, INITFLAGS studioFlags, FMOD.INITFLAGS flags, IntPtr extradriverdata);` |
| `FMOD_RESULT FMOD_Studio_System_Release(void *studiosystem)` | YES | `RESULT FMOD_Studio_System_Release(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_Update(void *studiosystem)` | YES | `RESULT FMOD_Studio_System_Update(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_GetLowLevelSystem(void *studiosystem, void **system)` | YES | `RESULT FMOD_Studio_System_GetLowLevelSystem(IntPtr studiosystem, out IntPtr system);` |
| `FMOD_RESULT FMOD_Studio_System_GetEvent(void *studiosystem, const char *path, void **description)` | YES | `RESULT FMOD_Studio_System_GetEvent(IntPtr studiosystem, byte[] path, out IntPtr description);` |
| `FMOD_RESULT FMOD_Studio_System_GetBus(void *studiosystem, const char *path, void **bus)` | YES | `RESULT FMOD_Studio_System_GetBus(IntPtr studiosystem, byte[] path, out IntPtr bus);` |
| `FMOD_RESULT FMOD_Studio_System_GetVCA(void *studiosystem, const char *path, void **vca)` | YES | `RESULT FMOD_Studio_System_GetVCA(IntPtr studiosystem, byte[] path, out IntPtr vca);` |
| `FMOD_RESULT FMOD_Studio_System_GetBank(void *studiosystem, const char *path, void **bank)` | — | `RESULT FMOD_Studio_System_GetBank(IntPtr studiosystem, byte[] path, out IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_System_GetEventByID(void *studiosystem, FMOD_GUID *guid, void **description)` | — | `RESULT FMOD_Studio_System_GetEventByID(IntPtr studiosystem, ref Guid guid, out IntPtr description);` |
| `FMOD_RESULT FMOD_Studio_System_GetBusByID(void *studiosystem, FMOD_GUID *guid, void **bus)` | — | `RESULT FMOD_Studio_System_GetBusByID(IntPtr studiosystem, ref Guid guid, out IntPtr bus);` |
| `FMOD_RESULT FMOD_Studio_System_GetVCAByID(void *studiosystem, FMOD_GUID *guid, void **vca)` | — | `RESULT FMOD_Studio_System_GetVCAByID(IntPtr studiosystem, ref Guid guid, out IntPtr vca);` |
| `FMOD_RESULT FMOD_Studio_System_GetBankByID(void *studiosystem, FMOD_GUID *guid, void **bank)` | — | `RESULT FMOD_Studio_System_GetBankByID(IntPtr studiosystem, ref Guid guid, out IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_System_GetSoundInfo(void *studiosystem, const char *key, FMOD_STUDIO_SOUND_INFO_INTERNAL *info)` | — | `RESULT FMOD_Studio_System_GetSoundInfo(IntPtr studiosystem, byte[] key, out SOUND_INFO_INTERNAL info);` |
| `FMOD_RESULT FMOD_Studio_System_LookupID(void *studiosystem, const char *path, FMOD_GUID *guid)` | — | `RESULT FMOD_Studio_System_LookupID(IntPtr studiosystem, byte[] path, out Guid guid);` |
| `FMOD_RESULT FMOD_Studio_System_LookupPath(void *studiosystem, FMOD_GUID *guid, char *path, int size, int *retrieved)` | — | `RESULT FMOD_Studio_System_LookupPath(IntPtr studiosystem, ref Guid guid, [Out] byte[] path, int size, out int retrieved);` |
| `FMOD_RESULT FMOD_Studio_System_GetNumListeners(void *studiosystem, int *numlisteners)` | — | `RESULT FMOD_Studio_System_GetNumListeners(IntPtr studiosystem, out int numlisteners);` |
| `FMOD_RESULT FMOD_Studio_System_SetNumListeners(void *studiosystem, int numlisteners)` | — | `RESULT FMOD_Studio_System_SetNumListeners(IntPtr studiosystem, int numlisteners);` |
| `FMOD_RESULT FMOD_Studio_System_GetListenerAttributes(void *studiosystem, int listener, FMOD_STUDIO_3D_ATTRIBUTES *attributes)` | — | `RESULT FMOD_Studio_System_GetListenerAttributes(IntPtr studiosystem, int listener, out _3D_ATTRIBUTES attributes);` |
| `FMOD_RESULT FMOD_Studio_System_SetListenerAttributes(void *studiosystem, int listener, FMOD_STUDIO_3D_ATTRIBUTES *attributes)` | YES | `RESULT FMOD_Studio_System_SetListenerAttributes(IntPtr studiosystem, int listener, ref _3D_ATTRIBUTES attributes);` |
| `FMOD_RESULT FMOD_Studio_System_GetListenerWeight(void *studiosystem, int listener, float *weight)` | — | `RESULT FMOD_Studio_System_GetListenerWeight(IntPtr studiosystem, int listener, out float weight);` |
| `FMOD_RESULT FMOD_Studio_System_SetListenerWeight(void *studiosystem, int listener, float weight)` | — | `RESULT FMOD_Studio_System_SetListenerWeight(IntPtr studiosystem, int listener, float weight);` |
| `FMOD_RESULT FMOD_Studio_System_LoadBankFile(void *studiosystem, const char *filename, FMOD_STUDIO_LOAD_BANK_FLAGS flags, void **bank)` | YES | `RESULT FMOD_Studio_System_LoadBankFile(IntPtr studiosystem, byte[] filename, LOAD_BANK_FLAGS flags, out IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_System_LoadBankMemory(void *studiosystem, const char *buffer, int length, FMOD_STUDIO_LOAD_MEMORY_MODE mode, FMOD_STUDIO_LOAD_BANK_FLAGS flags, void **bank)` | — | `RESULT FMOD_Studio_System_LoadBankMemory(IntPtr studiosystem, byte[] buffer, int length, LOAD_MEMORY_MODE mode, LOAD_BANK_FLAGS flags, out IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_System_LoadBankCustom(void *studiosystem, FMOD_STUDIO_BANK_INFO *info, FMOD_STUDIO_LOAD_BANK_FLAGS flags, void **bank)` | — | `RESULT FMOD_Studio_System_LoadBankCustom(IntPtr studiosystem, ref BANK_INFO info, LOAD_BANK_FLAGS flags, out IntPtr bank);` |
| `FMOD_RESULT FMOD_Studio_System_UnloadAll(void *studiosystem)` | YES | `RESULT FMOD_Studio_System_UnloadAll(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_FlushCommands(void *studiosystem)` | — | `RESULT FMOD_Studio_System_FlushCommands(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_FlushSampleLoading(void *studiosystem)` | — | `RESULT FMOD_Studio_System_FlushSampleLoading(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_StartCommandCapture(void *studiosystem, const char *path, FMOD_STUDIO_COMMANDCAPTURE_FLAGS flags)` | — | `RESULT FMOD_Studio_System_StartCommandCapture(IntPtr studiosystem, byte[] path, COMMANDCAPTURE_FLAGS flags);` |
| `FMOD_RESULT FMOD_Studio_System_StopCommandCapture(void *studiosystem)` | — | `RESULT FMOD_Studio_System_StopCommandCapture(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_LoadCommandReplay(void *studiosystem, const char *path, FMOD_STUDIO_COMMANDREPLAY_FLAGS flags, void **commandReplay)` | — | `RESULT FMOD_Studio_System_LoadCommandReplay(IntPtr studiosystem, byte[] path, COMMANDREPLAY_FLAGS flags, out IntPtr commandReplay);` |
| `FMOD_RESULT FMOD_Studio_System_GetBankCount(void *studiosystem, int *count)` | — | `RESULT FMOD_Studio_System_GetBankCount(IntPtr studiosystem, out int count);` |
| `FMOD_RESULT FMOD_Studio_System_GetBankList(void *studiosystem, void **array, int capacity, int *count)` | — | `RESULT FMOD_Studio_System_GetBankList(IntPtr studiosystem, IntPtr[] array, int capacity, out int count);` |
| `FMOD_RESULT FMOD_Studio_System_GetCPUUsage(void *studiosystem, FMOD_STUDIO_CPU_USAGE *usage)` | — | `RESULT FMOD_Studio_System_GetCPUUsage(IntPtr studiosystem, out CPU_USAGE usage);` |
| `FMOD_RESULT FMOD_Studio_System_GetBufferUsage(void *studiosystem, FMOD_STUDIO_BUFFER_USAGE *usage)` | — | `RESULT FMOD_Studio_System_GetBufferUsage(IntPtr studiosystem, out BUFFER_USAGE usage);` |
| `FMOD_RESULT FMOD_Studio_System_ResetBufferUsage(void *studiosystem)` | — | `RESULT FMOD_Studio_System_ResetBufferUsage(IntPtr studiosystem);` |
| `FMOD_RESULT FMOD_Studio_System_SetCallback(void *studiosystem, FMOD_STUDIO_SYSTEM_CALLBACK callback, FMOD_STUDIO_SYSTEM_CALLBACK_TYPE callbackmask)` | — | `RESULT FMOD_Studio_System_SetCallback(IntPtr studiosystem, SYSTEM_CALLBACK callback, SYSTEM_CALLBACK_TYPE callbackmask);` |
| `FMOD_RESULT FMOD_Studio_System_GetUserData(void *studiosystem, void **userdata)` | — | `RESULT FMOD_Studio_System_GetUserData(IntPtr studiosystem, out IntPtr userdata);` |
| `FMOD_RESULT FMOD_Studio_System_SetUserData(void *studiosystem, void *userdata)` | — | `RESULT FMOD_Studio_System_SetUserData(IntPtr studiosystem, IntPtr userdata);` |

### FMOD.Studio (free functions)  — `fmodstudio`  (1 entry points, 0 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_RESULT FMOD_Studio_ParseID(const char *idString, FMOD_GUID *id)` | — | `RESULT FMOD_Studio_ParseID(byte[] idString, out Guid id);` |

### FMOD.Studio.VCA  — `fmodstudio`  (5 entry points, 2 called)

| C entry point | Called | Managed declaration |
|---|---|---|
| `FMOD_BOOL FMOD_Studio_VCA_IsValid(void *vca)` | — | `bool FMOD_Studio_VCA_IsValid(IntPtr vca);` |
| `FMOD_RESULT FMOD_Studio_VCA_GetID(void *vca, FMOD_GUID *id)` | — | `RESULT FMOD_Studio_VCA_GetID(IntPtr vca, out Guid id);` |
| `FMOD_RESULT FMOD_Studio_VCA_GetPath(void *vca, char *path, int size, int *retrieved)` | — | `RESULT FMOD_Studio_VCA_GetPath(IntPtr vca, [Out] byte[] path, int size, out int retrieved);` |
| `FMOD_RESULT FMOD_Studio_VCA_GetVolume(void *vca, float *volume, float *finalvolume)` | YES | `RESULT FMOD_Studio_VCA_GetVolume(IntPtr vca, out float volume, out float finalvolume);` |
| `FMOD_RESULT FMOD_Studio_VCA_SetVolume(void *vca, float value)` | YES | `RESULT FMOD_Studio_VCA_SetVolume(IntPtr vca, float value);` |

## Audio works, and what it took (measured)

For a long time the port's status note said audio was not implemented. That was
wrong by the time it was written: `src/fmodvita/` is linked into the launcher, the
FMOD entry points resolve, every bank parses, and the mixer opens a port. Two
things hid it.

**The audio layer could not be heard from.** `fv_logv` wrote to `stderr`, and this
platform has no terminal behind it — vitasdk's `write(2)` cannot be replaced from
the port, which the launcher had already established while chasing lost `printf`
output. So every diagnostic this layer produces was discarded on the device,
including `mixer: ... there will be no audio`. The one subsystem no screenshot can
check was also the one with no output. `include/fmodvita_log.h` now publishes a
sink and the launcher points it at its own log, exactly as it does for FNA3D. That
change alone turned the audio path from opaque to legible:

```
audio: Studio system created (fmodvita, FMOD 1.10.20 ABI)
audio: mixer: 48000 Hz stereo, grain 1024, 3 output buffers, 24 voices
audio: bank .../sfx.bank: 15162 objects, 22346 refs, 608 events, fsb=yes (3464 samples)
```

**The setup sidecar was never generated.** With the log visible, the actual
blocker said so itself:

```
audio: vorbis-setup: '.../fmod_vorbis_setup.bin' not found. FSB5 Vorbis is
headerless, so NO sample can be decoded without it; every playback attempt will
return FMOD_ERR_FORMAT.
```

`test/extract_vorbis_setup.py` had existed all along and nothing called it, so no
install ever had the file. `tools/package.py` now generates it (see
`stage_vorbis_setup`), from the FMOD library in the player's own install, and
reports what it found. Those codebooks are FMOD's: they are extracted locally and
never shipped, the same rule the atlases follow. When no library can be found the
packager warns and continues, because a silent port is degraded rather than broken.

### Evidence

The host tests decode against real banks: all 150 `ui.bank` samples to finite,
non-silent audio, every decoded length matching the FSB5 sample table, correct
channel and rate reporting, rewind reproducing the same frames, and `music.bank`
streaming from disk (`mus_lvl2_phone_loop`, 2881536 frames, peak 1.008).

In the game, the mixer now reports what it hands to `sceAudioOut` once a second —
voice count and peak — because "no errors in the log" is not the same as "sound
came out": a mixer that renders silence perfectly reports nothing wrong.

```
audio: mixer: 1 voice(s), peak 6220/32767 over the last second
audio: mixer: 6 voice(s), peak 32767/32767, 109 sample(s) clipped over the last second
```

### The mix clips, and the cause is still open

Over a 55-second Prologue run, 48 of the 81 active seconds clipped, up to 258
samples in a second out of 96000 -- audible on transients, not a constant buzz.
It clips with only two or three voices playing.

**An assumption was doing a lot of work here and it is not evidence.** Earlier
versions of this section said the clipping happens "where FMOD's own mix of this
game does not" -- desktop Celeste has never been measured for this, here or
anywhere in this project, so that comparison was asserted, not observed. It is
plausible, and it is also exactly the kind of premise that makes a symptom look
like a defect before anyone checks.

What *is* measured cuts against it. The host decoder reports peak amplitude per
sample, and a music stem on its own exceeds full scale:

```
music.bank sample 0 'mus_lvl2_phone_loop': 2881536 frames, peak 1.0080, rms 0.2790
```

A single sample above 1.0 will be clamped by any player that clamps at unity,
before any summing happens at all. So some clipping on this material is expected
rather than anomalous, and the open question is narrower than "why does this
clip": it is whether the *amount* is more than the game normally produces, which
needs a reference measurement nobody has taken.

`inst_start` reports the gain each voice starts at, and the answer is uniform:

```
voice gain 1.000 (instance 1.000, route 1.000) pan 1.00/1.00  event:/music/menu/level_select
voice gain 1.000 (instance 1.000, route 1.000) pan 1.00/1.00  event:/ui/main/button_select
voice gain 1.000 (instance 1.000, route 1.000) pan 1.00/1.00  event:/env/amb/worldmap
```

Eleven different events in one run -- a music bed, room ambience, UI whooshes,
button clicks -- every one at exactly 1.000, bus and VCA route included.

**That was read here as proof that authored levels are being dropped, and it is
not.** Measuring the banks refutes it, and the refutation is worth recording so
the same inference is not drawn twice:

* (`tools/bankfields.py` is the measurement, kept.) The one field in `INST` that behaves like an authored volume -- offset 16, four
  bytes, float, dB-shaped (range -11..0, never positive) -- is **0.0 for 10201 of
  the 10232 `INST` chunks** across `ui`, `music` and `sfx`. Applying it would
  change about 0.3% of instruments and nothing about the general level. (Offset 20
  looks like a matching pitch field: range -16..+18, zero for all but 11.)
* `LIST PRPS` is **empty for 630 of 634 objects**, and the four that are not are
  buses, not instruments.
* Every `PROP` chunk is a **reference, not a value**: 111 of 111 embed a 16-byte
  GUID that resolves to a `MAP ` object under `LIST MPGS`. So bus and snapshot
  properties are automation references, and there is no inline master fader in the
  bank to read.

So for nearly every instrument, unity *is* the authored level, and "every voice
starts at 1.0" is the correct behaviour rather than the bug. The clipping has some
other cause, and the candidates now are about summing rather than about per-voice
gain: what headroom FMOD's master bus applies before its own output clamp, whether
the automation in those `MAP ` objects carries a bus level this port never reads,
and whether Celeste's authored mix simply relies on tracks that this port collapses
(an event with several simultaneous tracks plays one voice here -- see 5 -- which
makes this port quieter per event, not louder, so it argues against the simple
explanations).

No master gain has been applied. It would move every level down by the same
amount, leave the relative balance untouched, and hide the measurement. The
clipped-sample counter stays, so any run answers "does this still clip".

### How far over unity the mix goes (measured)

The mixer reports the worst excursion past full scale per window as well as the
count, because the count alone cannot tell a mix needing a few percent of headroom
from one that is wildly too hot. One run, worst overshoot in each second where
anything clipped:

```
4 voice(s), 57 sample(s) clipped,  worst  5% over full scale
6 voice(s), 149 sample(s) clipped, worst 50% over full scale
5 voice(s), 116 sample(s) clipped, worst 38% over full scale
4 voice(s), 5 sample(s) clipped,   worst  1% over full scale
3 voice(s), 209 sample(s) clipped, worst 29% over full scale
3 voice(s), 16 sample(s) clipped,  worst 42% over full scale
```

So it is neither of the two easy answers. It is not a rounding-scale overshoot that
a percent or two of headroom would absorb, and it is not a gross gain error either
-- nothing like a factor of ten. The range is roughly 1% to 50% over, i.e. up to
about 3.5 dB, on a few dozen to a couple of hundred samples in a second out of
96000 (under a quarter of one percent of them).

What that does and does not license. It means the clamp is removing real signal
rather than shaving rounding noise, so the distortion is audible on those
transients. It also means a blanket master attenuation of about 0.67 would remove
the clipping outright -- and would cost 3.5 dB of loudness across the whole game to
fix a fault occupying 0.2% of samples, while leaving the relative balance exactly as
it is. That trade is why no master gain has been applied.

### The material itself sits at full scale (measured, 3614 samples)

`test/host_peak_survey.c` decodes every sample in a set of banks and reports the
distribution of peak amplitude. Over `ui.bank` and `sfx.bank` -- 3614 samples, all
decoding cleanly:

```
        < 0.25    1419   39.3%
  0.25 - 0.50      617   17.1%
  0.50 - 0.75      319    8.8%
  0.75 - 0.90      203    5.6%
  0.90 - 0.99      235    6.5%
  0.99 - 1.00       98    2.7%
  1.00 - 1.10      723   20.0%
       >= 1.10       0    0.0%
```

**One sample in five already exceeds full scale on its own**, and the loudest of
3614 is 1.0972 -- a tight cluster just over unity with a hard stop below 1.10, not
scattered overshoot.

That shape is what content mastered to sit at 0 dBFS looks like after a lossy
transform codec: Vorbis reconstruction routinely overshoots the original by a small
margin even when the source was normalised exactly to full scale, so the 1.00-1.10
band is most likely "authored at 0 dBFS", not "authored hot". Either way the
consequence for this port is the same and it is arithmetic, not a bug: a player
that clamps at unity clips on 20% of individual sounds before any summing happens,
and three near-unity sounds playing together reach 1.5 by addition.

So this is **not a defect in the port's gain handling**, and the earlier framing as
"one known defect" was wrong. Nothing in the chain is losing an authored level --
that was checked separately and the instrument volumes are 0 dB for 10201 of 10232
instruments -- and the VCA routing works. What the port lacks is headroom before
its master clamp, which is a design decision rather than a fault.

The decision that remains is therefore a trade, and it should be made as one: a
master attenuation of about 0.67 removes the clipping and costs 3.5 dB of loudness
across the whole game, to clean up distortion affecting under a quarter of one
percent of samples. A limiter would cost less loudness and more code. Doing nothing
keeps the game at full volume with occasional transient distortion. No reference
measurement of FMOD's own output exists to say which of these the game normally
gets -- but the arithmetic above applies to any mixer summing this material in
float, FMOD included, so the likeliest answer is that FMOD applies headroom or
limiting on its master bus and this port should eventually do the same.

### The volume sliders work (verified)

Celeste routes its two audio settings through VCAs -- `Audio.MusicVolume` sets
`vca:/music`, `Audio.SFXVolume` sets `vca:/gameplay_sfx` and `vca:/ui_sfx` -- and
`route_gain` multiplies an instance's gain by every VCA whose bus set covers the
event's output bus.

This was untested for a while, and the passing-looking evidence was worthless: the
gain measurement reported `route 1.000` for every event, but the save under test had
both sliders at 10 of 10, which *is* gain 1.0. A chain that resolves correctly and
a lookup that silently finds nothing produce the same number at that setting.

Setting `<MusicVolume>` to 3 and re-running separates them:

```
vca 'vca:/music': controls 1 bus(es) from its VCAB chunk, first 'bus:/music'
voice gain 0.300 (instance 1.000, route 0.300)  event:/music/menu/level_select
voice gain 1.000 (instance 1.000, route 1.000)  event:/ui/main/whoosh_list_in
voice gain 1.000 (instance 1.000, route 1.000)  event:/env/amb/worldmap
```

The music event takes the 0.3; UI and ambience events are untouched. So the chain
resolves, the multiplication reaches the mixer, and the routing is *selective* --
which is a stronger result than a global volume change would have been, since it
shows the bus sets are right rather than merely present. All three VCAs decoded
their bus lists from `VCAB` chunks rather than falling back to the leaf-name guess,
and `vca:/gameplay_sfx` turns out to drive two buses, the second being a reverb
send.

Two notes for anyone testing this again. The setting is read at startup, so the
value has to be in `settings.celeste` before the run, not changed during it. And
this says nothing about the clipping: at 10 of 10 the correct gain is 1.0, so a
working chain does not make anything quieter than it already was.
