# Preparing Celeste on the Vita

The VPK includes a first-run setup application that converts your original game
files on the Vita. No Python, compiler, SoX, LAME installation, desktop FMOD SDK,
or Vorbis-codebook extraction tool is needed on your computer.

## Copy and launch

1. Install the current `celeste-vita.vpk` using VitaShell.
2. Supply the supported, decrypted **release** Vita FMOD 1.10.19 module from
   your own game at `ux0:data/Celeste/fmod/libfmodstudio.suprx`. This remains a
   separate runtime prerequisite. The converter does not download or extract it.
   The logging build is not interchangeable with the release build; see
   [the native FMOD notes](audio-2026-09-16.md).
3. From an unmodified **Celeste 1.4.0.0** installation, copy these original files:

   ```text
   ux0:data/Celeste/
     fmod/
       libfmodstudio.suprx
     source/
       Celeste.exe
       FNA.dll
       gamecontrollerdb.txt
       Content/
         Audio/ ...              (if present in your copy)
         FMOD/Desktop/*.bank
         Graphics/ ...
         Maps/ ...
         ...                     (the complete original Content folder)
   ```

   Copy `Content` whole, with its subfolders intact. Use the original `.data`
   textures and Vorbis `.bank` files. Do not put previously converted files here.
   On macOS these files are in `Celeste.app/Contents/Resources/`. On Windows and
   Linux use the game installation folder. If Everest modified the assemblies,
   restore the vanilla game files first. Setup checks the assembly identities,
   runtime references and required content before converting anything.
4. Leave the Vita connected to power and launch Celeste. Setup checks free space,
   converts textures and audio, verifies the results, and then launches the game.

The reference desktop installation's original Content is about **1.1 GiB**.
The prepared Content is about **1.5 GiB**, including both loose CVTX
textures and their loading archive. Allow at least **4 GiB total free space
before copying the source** for this version; the on-device preflight remains
the authority for the exact additional workspace needed.
For the tested source, that preflight requested **2,260 MiB free after the
original files were copied**.
Keep additional space for the prepared assets, texture archive and temporary
audio bank. Setup calculates a conservative requirement from your actual files
and reports the additional free space needed before starting. Original files
remain in `source/`; conversion does not reclaim their space automatically.

## Pause, resume and updates

Press **Triangle** to pause. After it says setup is paused, you can close the app
with the PS button. Launch it again to resume, or press the displayed confirm
button to continue immediately. Completed files and individual encoded audio
samples have checksums and are reused after verification. An interruption or
power loss may repeat the current texture or sample, but does not require
restarting the whole conversion.

If setup reports a missing file or insufficient space, correct that problem and
retry. Finish copying the source before retrying. Hold **R while launching** to
recheck an already prepared source or convert updated source files. Only the
supported vanilla version is accepted.

Prepared assets go directly into `ux0:data/Celeste/`. Existing saves and graphics
settings are preserved. New installations receive the port's selected graphics
defaults, including enabled bloom and lighting. Setup never imports saves or
desktop dependency DLLs from `source/`.

Existing installations prepared on a computer still launch normally if they do
not have a new `source/Celeste.exe` waiting for conversion. If you remove `source/`
after successful setup to recover space, copy it back before using R to recheck
or repair the prepared installation.

## What setup produces

| Original input | Prepared output |
|---|---|
| `.data` textures | HQ DXT1/DXT5 `.cvtx`, plus `Content/cvtx.pak` |
| Selected painted portraits and mountain textures | Half-size pixels using the existing packager's policy |
| Portrait definitions | Matching XML size and `.meta` frame/origin changes, including negative offsets |
| `ui`, `sfx`, `dlc_sfx` banks | FADPCM sound effects |
| `music` bank | FADPCM music to reduce decoding cost in layered tracks |
| `dlc_music` bank | MPEG music, 192 kbit/s stereo or 96 kbit/s mono |
| Assemblies, master banks, maps, dialog and other content | Verified copies |

The native FMOD library decodes original Vorbis audio during setup. The VPK
contains the FADPCM encoder and LAME music encoder. Audio is streamed through
small buffers, keeping authored sample lengths, names, GUIDs, loop/gain metadata
and the surrounding bank structure. The setup executable has a separate heap;
it is replaced by the game executable before Mono starts.

The main music bank uses about 694 MiB, roughly 375 MiB more than its previous
MPEG conversion. Large music samples stream from storage to avoid filling the
audio-memory pool; existing streams and short resident samples keep their
loading modes. Rechecking an older prepared source rebuilds this bank using
the new codec and streaming policy; ordinary launches of existing prepared
installations do not start a conversion automatically.

Internal state lives in `.assetprep/`, including `setup.log`. The launcher will
return to setup while `in-progress` exists, so an incomplete conversion cannot
accidentally launch the game. Do not delete that marker to bypass an error.

## Building and testing the converter

These are developer dependencies only. The ordinary Vita build fetches verified,
pinned LAME 3.100 and tinyxml2 10.0.0 sources and packages their license files.
Their source URLs and SHA256 values are in `tools/assetprep-deps.py`. Both are
built from source; no desktop encoder executable is used by the Vita helper.
LAME is LGPL-2.0-or-later, tinyxml2 uses the zlib license, and stb_dxt is public
domain/MIT. The source build can be used to rebuild/relink the setup helper with
a modified LAME library. Proprietary game files and FMOD modules are never
included in the VPK.

For the same conversion core on a desktop, install development libvorbis/libogg
and zlib, then run:

```sh
cmake -S src/assetprep -B work/assetprep/host -G Ninja -DCV_PREP_HOST=ON
cmake --build work/assetprep/host
cc -O2 tools/atlasconv/atlasconv.c -lm -o work/assetprep/atlasconv
python3 -m unittest tools.tests.test_assetprep -v
```

Set `CV_PREP_GAME` to an original game folder for the additional integration
tests. The host audio backend also uses a locally extracted
`dist/vita/Celeste/Content/FMOD/Desktop/fmod_vorbis_setup.bin`; the Vita backend
does not use this file. `CV_PREP_HOST` can select a sanitizer build of the host
test executable. No game files are included in the test fixtures.

`-DCV_PREP_BUILD_TEST=ON` adds the optional `celeste-prepare-test.self-self`
target. It uses `ux0:data/CelestePrepTest` as its entire data root
and stays at the completion screen. Stage its own nested `source/` and `fmod/`
folders. Never test it against the player's working Content or restore an old
save snapshot. All Vita transfers and test launches must run sequentially.

Individual files and archives must be smaller than 2 GiB. Setup is bounded to
4096×4096 textures and mono/stereo audio. Resuming checks both originals and
prepared output; this takes I/O time and the space estimate deliberately errs
on the high side. These limits cover the supported vanilla installation.

The MPEG path currently retains the desktop converter's encoder-priming
limitation: native playback of the test samples starts about 1,105 frames
(23 ms at 48 kHz) late and the declared original length trims the same amount
from the tail. Gapless loops are not guaranteed for the remaining MPEG DLC
music. FADPCM effects and main music have no such priming delay.
See [the validation record](assetprep-validation-2026-09-16.md)
for the tested corpus and hardware coverage, and
[the Temple audio measurements](audio-2026-09-23-temple.md) for the main-music
conversion, streaming policy and gameplay results.
