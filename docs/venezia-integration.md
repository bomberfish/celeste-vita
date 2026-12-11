# Original-bank runtime integration

The opt-in `CV_VENEZIA_AUDIO` build packages the decoder provider and client
module and loads them automatically. It uses the player's original FMOD banks;
audio preparation only validates and copies them. The supported native FMOD
release module and texture preparation are still required.

This option is not the default while hardware validation continues. The
installed converted-bank game has not been migrated. Current evidence and
device-operation status are in `work/venezia-integration-20260927/CURRENT.md`.
The tested playable beta is installed separately in `VNZG00001` (the existing
**Celeste decoder probe** bubble), with automated scene/input markers removed. It uses the
private original banks already on this development Vita and shares normal saves.

## Building

Apply the current Mono patches and rebuild Mono first. Patch 0025 fixes the
allocator/VM writer lock order used by JIT emission. Configuration rejects an
older runtime archive by checking the patch's compatibility symbol. The normal
`scripts/fetch-mono.sh` and `scripts/build-mono.sh` workflow includes this patch.

Build the MeP image using the selected settings in
[the reusable library instructions](../src/venezia-vorbis/BUILD.md). Supply that
ELF when configuring the game:

```sh
cmake -S . -B build-original -G Ninja \
  -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" \
  -DCV_VENEZIA_AUDIO=ON \
  -DVV_VITA_IMAGE=/path/to/decoder.elf
cmake --build build-original --target celeste-vita.vpk-vpk
```

The VPK includes `audio/worker-provider.skprx` and `audio/worker-client.suprx`.
No user plugin-configuration edits or desktop codebook extraction are needed.
The provider reserves 4 MiB of CDRAM before SDL starts. The application allocates
its bounded PCM cache in a separate USER_RW block only when the original-bank
backend starts, preserving the fixed C heap for active decoder windows. Decoder
jobs remain at 222 MHz. The loader resolves the provider's `app0:` path before
passing it to the kernel; the user module uses `app0:` directly.
Clean client shutdown restores the media firmware and releases the 4 MiB arena.
The small provider module remains resident for later clients. The ten-minute
Temple run records CDRAM returning to its pre-reservation value after shutdown.
The runtime retains eight 512-frame DSP buffers and two seconds of Studio stream
scheduling lead from the validated candidate. The extra output buffering trades
some audio latency for tolerance of short decoding and storage stalls.

## Setup and existing installations

Setup reads the original files from `ux0:data/Celeste/source/` as before.
It verifies each audio bank and copies it byte for byte, including its original
streaming flags. Texture conversion and existing graphics settings are retained.
The original-bank path never initializes the audio converter.

An original-bank build rechecks an existing converted setup when source files
are available. Its per-file policy identifies original copies separately from
converted banks, so converted audio cannot be mistaken for completed work.
Existing validated textures can be reused. The in-progress marker prevents
launch during migration; interrupted copies resume through the existing atomic
replacement and readback mechanism.

Only after all output is verified and synced does setup publish `CVVNZ001\n` in
`.assetprep/complete`. The runtime uses that stamp to select Venezia. Existing
converted installations without source files retain their native audio path and
do not load the provider. Supply the original source files to migrate them.
Saves and player settings are outside the source-copy rules. Bank metadata reads
and content planning report progress before the first conversion, so setup can
handle pause requests and keep the console awake during that phase. Vita file
streams use 64 KiB buffers to avoid newlib's small default reads.

## Isolated validation

`CV_VENEZIA_TEST_APP=ON` produces `VNZG00001`. It bypasses production asset setup
and redirects only bank loads to the existing private original-bank directory.
It shares the installed game content and must use the protected debug-save
workflow for automated tests. It is not a new-install test.

`CV_AUDIO_CAPTURE=ON` additionally links the bounded recording and test-control
code under `tools/vita-audio-test`. It is rejected for the production app. A
playable build omits this option; no capture or remote-stop polling remains.

The decoder library, optional PCM cache and Vita transport remain separate from
`src/vitaaudio`, which owns the version-pinned FMOD adapter and Celeste setup
policy. Unsupported FMOD entry points are rejected before hooks are installed.
Ambiguous transport failures terminate the app without releasing memory still
owned by active callbacks; the kernel provider reclaims its process lease.

## Local checks

```sh
python3 src/vitaaudio/tests/run.py work/audio-queue-tests
CV_PREP_HOST=/path/to/assetprep-host CV_PREP_GAME=/path/to/vanilla-game \
  python3 -m unittest tools.tests.test_assetprep tools.tests.test_assetprep_original
```

The queue tests cover concurrent lifetime changes, cache reuse, prioritization,
startup handoff and delayed reads under ASan/UBSan and TSan. Setup tests cover
original-bank identity, migration, pause/resume, corrupt output, low space and
preservation of saves/settings. Full console sleep now passes the native and
integrated-game checks below; broader playthrough coverage remains a release
requirement.

## Hardware results

The integrated capture build passes Mirror Temple Seeker combat and Reflection's
Badeline fight, including repeated deaths, normal saving and orderly shutdown.
Both launches load the packaged provider after reboot. All 282 Temple and 172
Reflection decoder lifetimes close without errors or fallback reads.

Each complete thirty-second mixer recording matches continuous digital output
within one PCM16 step, with no repeated output blocks. These checks cover the
recorded intervals, not analog output or an entire playthrough. Production game,
save and settings hashes match their protected baseline after recovery.

The current memory candidate also passes matched Temple foreground and LiveArea
controls. Both exercise Seeker attacks and ten deaths. The observer confirms
that LiveArea suspends and resumes the same process; the post-resume thirty-second
digital recording passes the continuity check. Saving, shutdown, recovery and
protected-file verification pass afterward. This covers LiveArea, not full
console sleep.

Full console sleep also passes with the corrected private test helper calling
`scePowerRequestSuspend()`. The native decoder retains its active context and
produces all 29 jobs with exact PCM after wake. The integrated Temple game
resumes in the same process, continues Seeker combat, and closes all 288 decoder
lifetimes with no failures or fallback reads. Its complete post-wake thirty-second
digital recording matches within one PCM16 step, with no repeated output blocks.
The final gameplay frame was reviewed, and saving, observer cleanup, recovery
and protected-file restoration pass. This covers one sleep/wake cycle in that
workload, not every scene or the first instant of resumed audio. Evidence and
the earlier shutdown-API harness correction are in the
[September 28 report](audio-venezia-2026-09-28.md).

The original-bank dialogue fixture also passes: Madeline and Granny both have
loaded samples and nonzero voice output on their first line. The complete
digital recording and normal cleanup pass for that run.

Active Farewell entrance movement also passes, with 14 observed death increments,
15 player positions and 152 balanced decoder lifetimes without fallback reads.
The complete thirty-second digital output matches within one PCM16 step. The
final capture shows the player in ordinary gameplay, outside the cutscene and
lookout. This covers movement and respawns near the entrance, not full-room
traversal or an FPS improvement. An earlier input script entered the lookout;
that failed run remains excluded.

The playable executable, with capture code omitted, also passes two City
launches with normal saving and shutdown. The first loads the packaged provider;
the second reuses it with a new decoder session, without an intervening reboot.
The latest memory candidate passes this check with 27 closed decoder lifetimes;
both captures were reviewed. That exact executable and its pinned modules are
installed in the separate beta and packaged in the private beta VPK.

A ten-minute integrated Temple combat run also passes: 95 deaths, 2,388 closed
decoder lifetimes, no failures or fallback reads, and a peak of 29 MeP contexts.
Its complete final thirty-second output matches within one PCM16 step without
repeated blocks. This measures audio delivery during that workload, not an FPS
improvement or analog sound quality.

The complete host corpus covers all 4,969 samples in six original banks, totaling
1,146,684,916 frames (about 6.64 hours). Scalar PCM exactly matches fragmented
reads through the selected SIMD/arena host model. Independent floating-point
libvorbis differs by at most two PCM16 steps; ASan/UBSan report no errors.
The complete native corpus also passes: all 4,969 samples produce the exact
scalar PCM hashes through the packaged 222 MHz provider, totaling 80,027 jobs.
Recovery and restoration pass afterward. This checks sequential decoding of
every sample; it does not establish simultaneous voice capacity.

The FSB adapter also passes complete reads and seeks across all 4,969 samples.
Every usable seek anchor (22,366 total), 64 random positions per sample, varied
output limits, high offsets and injected read failures are checked against
the accepted scalar PCM under ASan/UBSan. These are host checks of the adapter
and SIMD/arena model; they do not measure hardware scheduling or authored event
transitions. Exact evidence paths are in the
[September 28 report](audio-venezia-2026-09-28.md).

The full native setup test covers 1,219 source files (1.16 GB) and 2,486 output
files. Initial installation and migration from copies of the player's actual
legacy banks both pass complete SHA-256 comparisons against the host reference.
Both flows survive an intentional pause during a bank copy. Migration keeps the
launch gate closed until completion and reuses the prepared textures.

All source files and save/settings sentinels remain unchanged. The fixture
deliberately supplies an unusable converter module, checking that original-bank
setup never loads it. Its exclusive directory was removed, its test executable
restored, and the protected player files verified afterward. This was an isolated
full-size migration; the player's normal installation remains on converted banks.

A repeated chapter route now passes fifteen loads: City, Old Site, Resort,
Temple, Reflection, Summit and Farewell twice, then City. All 270 decoder
lifetimes close without failures or fallback reads. The final thirty-second
digital-output comparison stays within one PCM16 step, followed by normal
saving, shutdown and verified restoration. The fifteen captures were reviewed;
Farewell remains in its opening dialogue during this particular route.

The route exposed memory pressure outside the decoder. Freed renderer slab
table entries are now reusable, and textures can use spare space in existing
CDRAM slabs without reducing the render-target reserve. When targets use CDRAM,
cold textures may also occupy at most 8 MiB of the otherwise idle contiguous
memory pool. New reservations leave at least 16 MiB free in that pool. Texture
content, bloom, lighting and detail settings are unchanged.

In the matching repeated-route comparison, that placement reduced renderer
main-RAM allocation from 71,800 to 63,608 KiB. The lowest periodic free-main-RAM
reading rose from 1 to 8 MiB; these are watchdog samples, not continuous peak
measurements or an FPS comparison. Test-only recordings now use cached
contiguous memory, keeping their 12 MiB overhead out of the budget being tested.
Ordinary builds contain no recorder. Reducing the managed heap to 128 MiB was
rejected after Summit failed to load; its allowance remains 144 MiB.

The heap review also found a separate tracking race: an allocation in progress
could lose its reserved table entry to another caller. Only genuinely free
entries are now reused. A deterministic host interleaving reproduces the old
failure and passes the fix, including failure of the first caller. This does
not attribute earlier hardware faults to that race.

The first integration exposed two packaging changes that needed correction:
putting the PCM cache in the fixed C heap exhausted it during Temple combat, and
the kernel loader could not resolve `app0:` directly. The corrected build uses
dedicated cache storage and a resolved provider path. The failed runs remain
recorded separately. Older sporadic native-control save failures and a previous
candidate's stream-open failure remain unattributed.
