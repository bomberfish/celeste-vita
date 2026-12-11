# On-device asset preparation: validation record, September 16

The converter is in `src/assetprep/`. Its separate `celeste-prepare.self` runs
before the game and is packaged in the VPK. The user workflow is documented in
[on-device setup](on-device-setup.md).

## Completed checks

- Host and Vita builds, full VPK packaging, required VELF segment-slack checks.
  VPK inspection found the setup helper and dependency licenses, and no game
  assemblies, banks, CVTX assets or proprietary native modules.
- Host regression suite passed, including ASan/UBSan (leak sanitizer is not
  supported by the installed macOS compiler). Synthetic textures cover odd and
  one-dimensional sizes, alpha, half-size conversion, final RLE overshoot,
  zero/truncated runs and invalid dimensions. Output matches the independent
  `atlasconv --hq` executable byte for byte.
- Real portrait XML is semantically identical to the packager's output, and
  portrait `.meta` output is byte-identical, including negative trim offsets.
- Generated silence, quiet signals, stereo, and 256-frame block boundaries pass
  an independent FADPCM decoder. Silence stays exactly silent.
- A forced short write preserves the previous output. Interrupted publication
  and rename recovery pass. Low free space and bad/missing input prevent
  completion. A paused/resumed fixture preserves original files, player saves
  and settings. Completed files are reused; corrupt CVTX and archive output are
  rebuilt.
- A complete original installation was converted with the same C++ core and the
  host Vorbis backend. All 1,219 source files were processed (1,216 under
  Content). All five rebuilt audio banks pass the independent structural checker:
  150 UI, 3,464 SFX, 659 DLC SFX, 647 music, and 34 DLC music samples. The authored
  frame counts, channels, name-table padding and all enclosing chunk lengths
  match. All 1,065 texture-archive entries match their loose CVTX files.
- Source size: 1,108.3 MiB including the three top-level files. Prepared Content:
  1,098.9 MiB including both loose textures and `cvtx.pak`. The space preflight
  additionally reserves one bank's sample intermediates and conservative output
  bounds.
- Native original-bank decoding was checked against an independent host Vorbis
  decoder on four mono/stereo UI samples. Lengths match and PCM differs by at most
  one 16-bit unit.
- The native setup application completed a small isolated fixture on the Vita
  in 46.5 seconds, including its initial diagnostic screenshot. The fixture uses
  real assemblies, portrait definitions, maps and master banks, three synthetic
  textures, and four original UI samples reused to exercise all five bank jobs.
  It is not a playable replacement Content set. This timing is not a full-game
  conversion estimate.
- Native FMOD decoded all four generated FADPCM samples and all four generated
  MPEG samples to their full authored lengths. FADPCM output is byte-identical
  to the independent reference decoder. MPEG priming was measured at 1,105 frames
  (23.02 ms at 48 kHz), matching the known desktop-pipeline limitation.
- The native helper converted the real 4096×4096 Gameplay and GUI atlases,
  plus the half-size mountain texture. All three CVTX files match the full host
  conversion byte for byte. This exercises the 64 MiB decoded-texture allocation.
- A deliberate pause during native texture compression preserved the previous
  published texture, retained `in-progress`, and left no `complete` marker.
  Relaunching resumed successfully. The larger fixture finished in 159.5 seconds
  after relaunch, including checks, compression and archive rebuilding.
- The helper replaced itself with the updated game launcher. The game completed
  loading in 46.8 seconds and reached a visually checked title screen using the
  player's existing assets. This verifies the executable handoff and that the
  conversion heap does not prevent normal Mono/game startup.

## Hardware details and test isolation

Use `ux0:/data/CelestePrepTest` for the optional native test target. The original
deeper fixture root under `Celeste/assetprep-test/output` made the Vita reject
deep portrait paths with native `0x80010016`. Keeping the test root at the same
depth as the production installation resolved that failure. Checkpoint names
are now flat, with the original relative path also included in their policy
record to make key collisions harmless. The native directory walker reads name
and type together through `sceIoDread`.

The native tests back up and restore the exact currently installed eboot and
verify the working FMOD is unchanged. Their converted assets remain outside the
player's game tree. No old save snapshot was restored. Vita commands and FTP
transfers run sequentially, and the runners restore normal automatic sleep.

The final handoff runner installed and verified the updated launcher and helper
after its successful test. Its cleanup then stopped when deletion of the already
consumed `pause-test.txt` returned an FTP error. No test process remained running.
An initial follow-up could not connect through Python sockets (`No route to host`).
The City session subsequently connected using curl/nc, removed
`app0:celeste-game-check.self` and the consumed test markers, and verified the
unchanged working FMOD module. The final City audit verified the installed setup
helper, unchanged normal saves/settings and normal startup, then received the
`nosleep off` acknowledgement. See
[the City validation record](perf-2026-09-16-city.md).

The setup screenshot takes several seconds to write and verify on this card.
An external capture must wait until `capture-setup.txt` disappears; a fixed
two-second wait reads the previous screenshot.

Local evidence (not distributed):

- `work/assetprep/tests.log`, `sanitized-tests.log`, `full-host.log`
- `work/assetprep/full-host.log` (complete host-conversion record; the generated
  full fixture was removed during the September 16 storage cleanup)
- `work/assetprep/readprobe-20260916-110704/` (native original PCM)
- `work/assetprep/device-setup-20260916-114033/` (native converted fixture)
- `work/assetprep/native-codecs-20260916-114305/` (native generated-bank PCM)
- `work/assetprep/device-setup-20260916-114434/` (final setup-screen capture)
- `work/assetprep/handoff-20260916-114819/` (native pause/resume and game handoff)
- `work/capture-assetprep-handoff.bmp` (game title after handoff)

## Limits

The complete corpus has been converted on the host, and a subset has been
converted and decoded on hardware. A complete on-device conversion of all
1.1 GiB of source, its total duration, and a long gameplay soak using every
newly generated bank are not yet measured. The current player's working banks
have not been replaced with the experimental output. Music encoder delay and
gapless looping remain the existing MPEG-path limitation.
