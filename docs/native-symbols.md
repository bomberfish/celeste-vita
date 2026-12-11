# Native symbols Celeste actually resolves

This is not a guess. It was produced by running the player's own `Celeste.exe`
under host Mono 6.12 with `MONO_LOG_MASK=dll`, using this port's stub
`Steamworks.NET.dll` and the macOS native libraries from the game's own install.
The run reached the title screen ("DONE LOADING in 4663ms"), so every symbol
below is one the game resolves during a real boot and initial load.

Regenerate with:

```sh
# in a scratch dir containing Celeste.exe, FNA.dll, Content/, the stub
# Steamworks.NET.dll and the platform's native libs
HOME=<sandbox> MONO_LOG_LEVEL=debug MONO_LOG_MASK=dll mono Celeste.exe 2>&1 | tee dll.log
```

## Why this matters

The Vita has no `dlopen`, so every P/Invoke has to resolve against a static
symbol table compiled into the eboot (`src/monovita/vita_dl.c`). That table has
to be complete or the game dies at the first unresolved import, at whatever
random moment the JIT first compiles the calling method. This list is the
minimum contents of that table.

## Scope caveat

These are the symbols resolved up to and including the title screen. Mono
resolves a P/Invoke lazily, the first time the calling method is JITed, so
functions only reached during gameplay (later FMOD calls, controller rumble
paths, save/load) will appear beyond this set. Treat it as a verified lower
bound, not a closed set.

## The libraries

| Reported name | P/Invoke name | Provided on Vita by |
| --- | --- | --- |
| `libSDL2-2.0.0.dylib` | `SDL2` | vitasdk libSDL2.a |
| `libmono-native-compat.dylib` | `libmono-native` | MUST be built for Vita -- see notes |
| `libFNA3D.0.dylib` | `FNA3D` | src/fna3d_gxm (this port) |
| `fmodstudio` | `fmodstudio` | src/fmodvita (this port) |

### `libmono-native` is a real dependency

This one is easy to miss and would be a confusing failure. Mono's own BCL
P/Invokes into `libmono-native` for filesystem and RNG work — `System.IO`
directory enumeration and `Path.GetRandomFileName` end up there. It is part of
Mono, not part of the game, so the Vita build has to provide it.

Build it rather than reimplementing it. `ext/mono/mono/native/Makefile.am`
already compiles these from `external/corefx/src/Native/Unix/System.Native/`
(`pal_io.c`, `pal_errno.c`, `pal_random.c`, ...), and that submodule *is* present
in the fetched tree — verified: `external/corefx/src/Native/Unix/System.Native/pal_io.c`
exists. So the work is making those sources compile against newlib (expect
fallout around `readdir_r`, `fstatat`, `*at` syscalls and `struct stat` fields
newlib does not have) and registering the resulting symbols under the P/Invoke
name `libmono-native` in the static table. Reimplementing the nine by hand would
mean re-deriving struct layouts like `FileStatus` that the BCL marshals, which
is a needless correctness risk when the real implementation is right there.

## `SDL2` — 50 symbols

```
SDL_CreateRGBSurfaceFrom SDL_CreateWindow SDL_DestroyWindow
SDL_DisableScreenSaver SDL_EnableScreenSaver SDL_FreeSurface
SDL_GameControllerGetAxis SDL_GameControllerGetButton
SDL_GameControllerRumble SDL_GetBasePath SDL_GetCurrentDisplayMode
SDL_GetDisplayMode SDL_GetDisplayName SDL_GetError SDL_GetGlobalMouseState
SDL_GetHint SDL_GetHintBoolean SDL_GetKeyFromScancode SDL_GetMouseState
SDL_GetNumDisplayModes SDL_GetNumTouchDevices SDL_GetNumVideoDisplays
SDL_GetPlatform SDL_GetRelativeMouseMode SDL_GetRelativeMouseState
SDL_GetTouchDevice SDL_GetTouchFinger SDL_GetWindowDisplayIndex
SDL_GetWindowFlags SDL_GetWindowPosition SDL_GetWindowSize SDL_Init
SDL_PeepEvents SDL_PollEvent SDL_PumpEvents SDL_Quit SDL_RestoreWindow
SDL_SetEventFilter SDL_SetHint SDL_SetHintWithPriority SDL_SetMainReady
SDL_SetWindowFullscreen SDL_SetWindowIcon SDL_SetWindowPosition
SDL_SetWindowResizable SDL_SetWindowSize SDL_SetWindowTitle SDL_ShowCursor
SDL_ShowWindow SDL_free
```

## `libmono-native` — 9 symbols

```
SystemNative_CloseDir SystemNative_ConvertErrorPlatformToPal
SystemNative_GetNonCryptographicallySecureRandomBytes
SystemNative_GetReadDirRBufferSize SystemNative_LChflagsCanSetHiddenFlag
SystemNative_LStat2 SystemNative_OpenDir SystemNative_ReadDirR
SystemNative_Stat2
```

## `FNA3D` — 45 symbols

```
FNA3D_AddDisposeEffect FNA3D_AddDisposeIndexBuffer
FNA3D_AddDisposeRenderbuffer FNA3D_AddDisposeTexture
FNA3D_AddDisposeVertexBuffer FNA3D_ApplyEffect FNA3D_ApplyRasterizerState
FNA3D_ApplyVertexBufferBindings FNA3D_Clear FNA3D_CreateDevice
FNA3D_CreateEffect FNA3D_CreateTexture2D FNA3D_DestroyDevice
FNA3D_DrawIndexedPrimitives FNA3D_DrawPrimitives
FNA3D_GenColorRenderbuffer FNA3D_GenDepthStencilRenderbuffer
FNA3D_GenIndexBuffer FNA3D_GenVertexBuffer FNA3D_GetBackbufferDepthFormat
FNA3D_GetDrawableSize FNA3D_GetMaxMultiSampleCount
FNA3D_GetMaxTextureSlots FNA3D_GetTextureData2D FNA3D_HookLogFunctions
FNA3D_Image_Free FNA3D_Image_Load FNA3D_PrepareWindowAttributes
FNA3D_ResetBackbuffer FNA3D_ResolveTarget FNA3D_SetBlendState
FNA3D_SetDepthStencilState FNA3D_SetEffectTechnique
FNA3D_SetIndexBufferData FNA3D_SetRenderTargets FNA3D_SetScissorRect
FNA3D_SetTextureData2D FNA3D_SetVertexBufferData FNA3D_SetViewport
FNA3D_SupportsDXT1 FNA3D_SupportsNoOverwrite FNA3D_SupportsS3TC
FNA3D_SwapBuffers FNA3D_VerifySampler FNA3D_VerifyVertexSampler
```

## `fmodstudio` — 25 symbols

```
FMOD_Studio_Bank_LoadSampleData FMOD_Studio_Bus_GetPaused
FMOD_Studio_Bus_SetPaused FMOD_Studio_EventDescription_CreateInstance
FMOD_Studio_EventDescription_GetPath FMOD_Studio_EventDescription_Is3D
FMOD_Studio_EventDescription_LoadSampleData
FMOD_Studio_EventInstance_GetDescription FMOD_Studio_EventInstance_Release
FMOD_Studio_EventInstance_SetParameterValue
FMOD_Studio_EventInstance_Start FMOD_Studio_EventInstance_Stop
FMOD_Studio_System_Create FMOD_Studio_System_GetBus
FMOD_Studio_System_GetEvent FMOD_Studio_System_GetLowLevelSystem
FMOD_Studio_System_GetVCA FMOD_Studio_System_Initialize
FMOD_Studio_System_LoadBankFile FMOD_Studio_System_Release
FMOD_Studio_System_SetListenerAttributes FMOD_Studio_System_UnloadAll
FMOD_Studio_System_Update FMOD_Studio_VCA_GetVolume
FMOD_Studio_VCA_SetVolume
```

## Cross-check results

Two of the four libraries are already verified against this list:

```
FNA3D:       game needs 45, src/fna3d_gxm exports  84 FNA3D_*  -> 0 missing
SDL2:        game needs 50, vitasdk libSDL2.a     1118 SDL_*    -> 0 missing
fmodstudio:  game needs 25, src/fmodvita exports 489 FMOD_*    -> 0 missing
```

Reproduce with `arm-vita-eabi-nm` over the built archives
(`build/src/fna3d_gxm/libfna3d_gxm.a`, `build/src/fmodvita/libfmodvita.a`,
`$VITASDK/arm-vita-eabi/lib/libSDL2.a`), diffed against the lists above.

`libmono-native` is the one still outstanding, and it depends on the Mono build
rather than on this port's own code.

## Cross-checks worth doing

- `src/fmodvita` must export at least the 25 `FMOD_Studio_*` symbols above.
  Compare against `docs/fmod-abi.md`, which was derived independently from
  Celeste's `DllImport` declarations: the ABI doc is the full declared surface,
  while this list is what a boot actually touches. Anything in this list that is
  missing from the implementation is a guaranteed crash.
- `src/fna3d_gxm` provides all 45 `FNA3D_*` symbols by virtue of being FNA3D;
  worth re-checking after any FNA3D version bump, since the managed side is the
  player's own `FNA.dll` and cannot be changed to match.
- vitasdk's SDL2 provides all 50 `SDL_*` symbols. `SDL_GameControllerRumble`
  needs SDL 2.0.9+; vitasdk ships 2.24.
