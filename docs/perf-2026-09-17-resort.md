# Celestial Resort: Huge Mess

This pass targets room `09-b`, using a fresh copy of the player's first-save
session in debug slot 4. Ordinary saves are never restored or overwritten by
the tests. Balanced keeps bloom, lighting, backdrops and displacement enabled,
with 50% light/bloom targets, VSync and 444/222 MHz clocks. The existing
`ATTRIBUTE2=12` memory layout is retained.

The player requested a quick handback for SD2Vita setup and accepted roughly
30 fps as the immediate target. Farewell and wider chapter tests are deferred.
The selected stationary result is **23.6 fps**. A movement run recorded
**21.5 fps**. Neither 30 nor 60 fps has been reached in this room.

## Selected changes

- `clutter-cull.txt` omits ordinary offscreen clutter images and pauses their
  decorative updates after component work and grounded handling. A 16-pixel
  camera margin and actual image bounds avoid disappearing edge sprites.
  Extra components, queued changes and unusual transforms retain the original
  path. Separate collision solids continue normally.
- `clutter-contact.txt` skips player-contact searches on enclosed pieces with
  no exposed top, left or right side. Animation and recursive weight response
  remain intact.
- `component-idle.txt` bypasses empty or solely inactive component updates when
  there are no queued changes and the list lock is open.
- `render-lists.txt` uses indexed entity/component traversal, preserving draw
  order, visibility, tags, list mutation failures and lock behavior.
- `fmod-log-limit.txt` limits repeated missing `layer0`–`layer9` parameter error
  reports to occurrences 1, 2, 4, 8, and so on. Every FMOD command still runs;
  other diagnostics remain unchanged. This reduces logging overhead and does
  not repair the underlying bank/parameter mismatch.

These hooks use reflection and runtime generation with supplied-method checks.
The port does not add proprietary game IL or compile-time game references.
The setup helper and `vita-perf-config.sh ship` carry the selected defaults.

## Stationary measurements

Values are medians of accepted gameplay windows. Compare within each build
group. Detailed method instrumentation is disabled for these FPS trials.

| Build group / options | FPS | Update/frame | Draw/frame | Windows |
|---|---:|---:|---:|---:|
| Initial baseline | 16.7 | 39.404 ms | 20.203 ms | 27 |
| Early trial: render lists + exact sine cache | 16.3 | 41.920 ms | 19.344 ms | 28 |
| Early trial: control | 17.5 | 36.727 ms | 20.146 ms | 27 |
| Isolated trial: component idle | 17.7 | 35.941 ms | 20.271 ms | 27 |
| Isolated trial: FMOD log limit | 19.2 | 31.545 ms | 20.547 ms | 27 |
| Isolated trial: clutter cull | 20.4 | 30.340 ms | 18.686 ms | 28 |
| Isolated trial: control | 17.2 | 37.621 ms | 20.285 ms | 28 |
| Combined: cull + log limit + idle | 22.7 | 24.735 ms | 19.157 ms | 26 |
| Combined: above + render lists | 23.3 | 23.989 ms | 18.751 ms | 27 |
| Combined: above + enclosed contact | 23.7 | 23.264 ms | 18.744 ms | 24 |
| Refined: five selected changes | 23.6 | 23.812 ms | 18.613 ms | 27 |
| Refined: above + component locks | 23.7 | 23.581 ms | 18.462 ms | 27 |

The combined batch's control stalled at startup twice. The refined control
received physical input, then its retry stalled; both are excluded. Its final
13–15 fps windows agree with the player's observation, but its aggregate is
not a matched stationary comparison. Earlier same-build isolated controls
provide evidence for the main culling and logging improvements. The exact sine
cache is disabled because its early combined trial did not improve performance.
The component-lock refinement remains disabled: 23.7 versus 23.6 fps is too
small to establish a useful gain from this comparison. The bounded sine trial
stalled at startup and was stopped without retry to release the device sooner;
it remains disabled and has no hardware performance result.

The room contains 923 generated clutter pieces: 250 grounded and 673 floating.
Of the floating pieces, 382 have no exposed top/left/right side. Profiling found
1242 component render traversals and 997 image renders per displayed frame.
Clutter updates dominate simulation, and low frame rates cause several catch-up
updates per draw. CPU update/draw measurements do not isolate GPU execution.

## Movement check

The selected build completed the 70-second climb/jump/dash replay in the copied
session. Its 41 accepted windows recorded 21.5 fps, 27.450 ms update/frame and
19.037 ms draw/frame. All 86 state observations stayed in `09-b`, with 29 player
positions, 33 camera positions and 188 pixels of vertical camera movement.
The death counter stayed at the copied session's initial value of 1; there was
no pause, cutscene or physical input. The final image was inspected and shows
the player farther up the clutter with lighting intact.

This covers part of the room and has no matched movement control. Its aggregate
is regression evidence, not proof of a particular movement FPS improvement.

## Validation and evidence

Completed local comparisons against the supplied game include:

- 21,600 update and 7,200 render sequences, including queued callbacks, ordering,
  mutation, exceptions and lock state.
- 3,000 sprite comparisons, including 2,115 culled sprites; 600 visible animation
  updates, animation resumption and unsupported-transform/component fallbacks.
- 6,400 contact comparisons, including 1,276 recursive weight calls.
- Tile sprite/stamp comparisons, cache lifetime and allocation-failure checks
  for the optional empty-clip experiment. It remains disabled pending hardware
  measurement in Farewell.
- A million bounded sine samples with maximum error below `6.63e-10` and
  10,000 actual bobbing positions differing by less than `0.000001` pixels;
  45,000 bitwise comparisons for the disabled exact-cache experiment.
- 65,536 concurrent repeated FMOD errors reduced to 17 reports; unrelated
  errors and disabled mode preserved. ASan/UBSan checks passed.
- All 27 benchmark-harness tests passed. Physical input, deliberate faults and
  missing activation evidence invalidate a run.

Artifacts are under `work/resort-20260917/`. Raw batches are
`work/autoperf-20260917-{122953-84588,124250-97955,132451-42417,134657-68649,140818-3454}`.
All successful stationary and movement captures were inspected. Movement data
is in `selected-motion.tsv`, with raw log
`work/autoperf-20260917-142436-12750/1-0.log` and the matching state JSON/PNG.
`math-lock-build/` archives matching ELF, SELF and managed DLL identities.
`snapshot-20260917-122846/` is this session's fresh save/config backup.

The existing code-write startup stall remains unresolved. The final package's
game ELF, SELF and managed DLL are byte-identical to the hardware trial. Only
the setup helper changed to include the selected defaults. VPK entry matching,
ELF metadata slack and unchanged `ATTRIBUTE2=12` metadata checks passed. Setup
host tests passed five checks; three optional game-fixture checks were skipped.
Final device readback passed: installed game SELF, managed DLL, setup helper,
FMOD module and SFO match their expected files. Ordinary saves 0/1 and player
settings are byte-identical to the fresh snapshot; none were restored over
progress. Selected markers and Balanced effects were read back exactly, and
replays, debug requests and profiling markers are cleared. The game is closed
and VitaCompanion acknowledged `No-sleep disabled.` No normal-title launch was
performed after installation, following the user's instruction to stop and
release the Vita for SD2Vita setup. No test or transfer remains running.

Earlier reports: [City](perf-2026-09-16-city-60.md),
[Farewell final](perf-2026-09-16-final-room.md), and
[GXM renderer](gxm-2026-09-16.md).
