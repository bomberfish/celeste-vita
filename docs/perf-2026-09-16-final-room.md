# Farewell final-room follow-up

This pass targets Farewell `j-16`. The room remains far below the 48–60 fps goal.
All trials retain Balanced bloom, lighting, backdrops and displacement, with
50% light/bloom targets, VSync and 444/222 MHz CPU/GPU clocks. Tests use the debug
save. The ordinary saves and settings were freshly backed up before testing.

The validated build and selected defaults are installed. Gameplay, chapter
reload, normal startup and final readback checks passed.

## Changes

- `rider-list.txt`: iterate the actor list directly in `Solid.HasRider` and
  `JumpThru.HasRider`. Virtual rider checks, order, early returns and list-mutation
  failures remain intact.
- `update-lists.txt`: iterate entity/component lists directly, keeping active
  checks, callback order, deferred membership changes, lifecycle callbacks and
  the original exception/lock behavior.
- `blackhole-mesh.txt`: advance every black-hole particle simulation step, but
  build stream/spiral vertices for the most recent update before rendering.
  Snapshots retain that update's inputs even if later code modifies the backdrop.
  Shrinking active counts first commit the prior geometry, preserving unused
  vertex tails. Subclasses retain immediate geometry generation.

The indexed loops are new algorithms with source-hash, exception-region and BCL
layout checks. They verify that the concrete list enumerator's cleanup is empty;
they do not remove exception handlers from reconstructed game methods.
`RuntimeIL` still rejects methods with exception handlers. Its new instruction
callback lets the mesh hook branch around validated, stack-balanced sections of
the supplied game's method. No proprietary compile-time references or game IL
are added to the port. Unsupported versions retain the original methods.

## Isolated hardware comparisons

Compare within each group; groups use different trial builds. These measurements
are from the opening dialogue at the same player/camera position. Values are
medians of accepted profile windows; detailed method profiling is disabled.

| Trial and options | FPS | Work/frame | Update/frame | Accepted windows |
|---|---:|---:|---:|---:|
| Rider trial: prior defaults | 3.5 | 282.476 ms | 252.420 ms | 21 |
| Rider trial: + rider list | 3.9 | 250.920 ms | 219.805 ms | 24 |
| Update trial: prior defaults | 3.4 | 286.337 ms | 253.265 ms | 21 |
| Update trial: + update lists | 4.2 | 235.320 ms | 202.624 ms | 22 |
| Update trial: + both lists | 5.1 | 194.184 ms | 161.618 ms | 23 |
| Mesh trial: both lists | 5.2 | 190.141 ms | 158.261 ms | 22 |
| Mesh trial: both lists + mesh | 6.5 | 152.099 ms | 118.387 ms | 23 |

The room is dominated by simulation work. Without detailed method profiling,
the prior defaults run about 17–18 simulation steps per displayed dialogue frame;
both list changes reduce that to about 11–12, and mesh deferral to about 9.
The earlier detailed profiler's 29 steps per frame included its own overhead.
Physics steps and particle advancement are retained throughout this pass.

## Matched gameplay comparison

After skipping the dialogue, both arms remain at player `76896,-10472` and camera
`76848,-10612`, with no pause, cutscene or deaths. All three changes are toggled
on one binary. Both captures were checked.

| Options | FPS | Work/frame | Update/frame | Draw/frame | Windows |
|---|---:|---:|---:|---:|---:|
| Prior defaults | 2.6 | 377.399 ms | 343.600 ms | 33.644 ms | 23 |
| + both lists and mesh | 6.2 | 161.432 ms | 128.815 ms | 32.823 ms | 26 |

Median CPU work fell 57%, chiefly in simulation. The last thirty state samples
record 22–28 updates per draw for the control and 9–10 for the selected options.
This is an idle test at the entrance, not traversal of the whole final room.

The selected movement/respawn run recorded 5.3 fps over 58 accepted windows.
Its aggregate includes dialogue skip, movement, death/respawn and subsequent idle
time; there is no matched movement control in this pass. The 112 state samples
include 19 distinct player positions, 22 camera positions, a 257-pixel camera
range and 11 observed death increments (the session counter resets on respawn).
The replay only covers the entrance. Its final capture was checked, with the
player back on the starting platform and the cutscene/pause menu closed.

Farewell c-00's selected movement run recorded 31.9 fps over 51 windows, with
23 distinct player positions, 18 camera positions and four observed death
increments. All 106 states remained in c-00 with no pause/cutscene or physical
input. The capture was checked. This is regression coverage, not a matched FPS
gain against the previous pass's 31.6 fps run.

The matched stationary City check recorded 47.7 fps for prior defaults and
48.0 fps with all three changes, with 16 windows per arm. Work/frame was
18.315 versus 18.303 ms: essentially unchanged. Both runs stayed in room 6
with zero deaths and no physical input. Both captures show the player at the
same starting position. Stationary logs omit the detailed motion fields.

Debug scene diagnostics now sample by elapsed time rather than every 60 displayed
frames, providing useful movement evidence in slow rooms. They also report
simulation steps per draw from FNA's game clock. Logging/reflection adds overhead;
matched comparisons use identical diagnostics and the same installed binary.
Normal play disables these diagnostics. Work/update/draw timings are CPU-side
measurements, not isolated GPU execution time.

## Validation

Host comparisons against the supplied game passed:

- 6,066 rider queries, including mutation, callback order, early return and errors.
- 3,600 entity/component update sequences, including queued lifecycle changes and
  exception/lock state.
- 2,631 black-hole updates across 180 draws, with 1–29 updates per draw, full
  float-bit vertex/state comparisons, RNG, strength/fade transitions, table
  replacement, post-update mutation and subclass behavior.
- 707 RuntimeIL comparisons, call replacement and exception-handler rejection;
  debug-scene checks; all 26 benchmark-harness tests.

The mesh trial passed managed/native builds, ELF metadata-slack checks and VPK
content matching. On-device hooks installed and actual deferred geometry was
observed. All completed trial captures were checked. One baseline launch hit the
existing code-write startup stall; its successful retry supplies the result.

The final package's launcher and managed DLL are byte-identical to that hardware
trial. Only the setup helper changes, giving new installs the three selected
defaults; `vita-perf-config.sh ship` applies them to existing installations.
Final package matching and metadata-slack checks passed. Setup host checks passed
five tests; three optional game-fixture integration tests were skipped.

The c-00 → City 6 → j-16 transition run completed all three loads. TempA and
TempB bloom targets were each recreated exactly three times at 50% scale, and
the deferred black-hole geometry ran in j-16. The final capture was checked.
No hook, renderer, fatal or physical-input failure was reported.

Normal startup passed on the first attempt, with all selected hook-installation
checks present and no replay or debug-scene request. The title capture was
checked. Installed launcher, managed DLL and setup helper readbacks match the
final build. Ordinary saves 0/1 and `settings.celeste` are byte-identical to the
fresh `snapshot-20260916-212256`; no ordinary progress was restored. Native FMOD
is unchanged (SHA256
`a4a0dfb4c36ffffc06d12d2b6da5e663afc6891029b17c51aab8a032718d2bd1`).
All four effects remain enabled, test markers are cleared, and VitaCompanion
acknowledged `No-sleep disabled.` No test owns the device now.

The existing `fade` FMOD parameter error also appears in earlier control logs;
this pass makes no audio or asset changes. The code-write startup stall remains
unresolved. Further simulation and drawing optimization is needed for playable
final-room performance; these results do not meet the 48–60 fps target.

## Evidence

Artifacts are under `work/final-room-20260916/`:

- `*-comparison.tsv`, `final-idle.tsv`, `final-motion.tsv`, `c00-motion.tsv` and
  `city-stationary.tsv`: measurements and associated run logs.
- `final-idle-state.json`, `*-motion.json`, `city-state.json` and PNG captures:
  scene/movement evidence and visual checks.
- `*-host.log`, `mesh-harness.log`, `final-prep-tests.log`: host validation.
- `final-build-manifest.json`, `final-build-checks.log`, `final-trial.elf`:
  release identities and package verification.
- `transition-run.log`, `transition-20260916-222931/`, `finish.log`,
  `final-normal.png`, `final-verification/state.json`: final hardware checks.

Fresh snapshot: `snapshot-20260916-212256`. Take another snapshot after the player
resumes; do not restore an older snapshot over progress. `CONTINUE.md` records
device ownership and completion. Package: `build/src/launcher/celeste-vita.vpk`.

Earlier work: [Farewell pass](perf-2026-09-16-farewell.md) and
[GXM renderer measurements](gxm-2026-09-16.md).
