# Farewell performance pass

Further work on `j-16` is recorded in the
[final-room follow-up](perf-2026-09-16-final-room.md), including a matched
2.6 → 6.2 fps comparison after skipping the opening dialogue.

The selected changes keep City near 48 fps and improve Farewell, but do not
make its final room playable. Balanced retains bloom, lighting, backdrops and
displacement, with 50% light/bloom targets and VSync. CPU/GPU clocks remain
444/222 MHz. Tests use the debug save and no physical input was detected.

## Representative results

| Scene and test | Previous options | Selected options | Accepted windows |
|---|---:|---:|---:|
| City Crossing, stationary | 47.8 fps | 48.1 fps | 17 / 15 |
| City climbing/respawns | 47.4 fps | 48.2 fps | 41 / 42 |
| Farewell c-00 movement | 29.7 fps | 31.6 fps | 50 / 52 |
| Farewell j-16 opening dialogue, final rounding comparison | 2.9 fps | 3.4 fps | 19 / 20 |
| Farewell j-16 cutscene skip, movement and respawn | — | 2.3 fps | 53 |

Each adjacent comparison uses one installed binary. The City movement routes
diverged: the control remained in room 6, while the selected run reached 6a.
Its aggregate FPS is therefore movement evidence, not a controlled FPS gain.
The separate stationary City comparison uses the same room and position.
Both c-00 runs remained in c-00, with moving cameras and two observed death
increments; their paths also vary with the wall-clock input replay.

All captures were checked. City movement recorded 19/20 distinct player
coordinates and 14/9 death increments. Final-room movement coverage is limited:
the existing logger samples every 60 presented frames, giving only three state
observations at this frame rate. Those observations and the capture confirm
cutscene/pause exit, an 86-pixel camera shift, a death and a respawn. They do not
establish traversal of the full room. Its 2.3 fps aggregate includes these phases.

## Why the final room is expensive

`j-16` is a single 6144×2720 room containing 533 spinners, 299 lightning hazards,
150 pieces of floating debris, 99 floating blocks and 22 jump-through platforms.
The whole chapter is not being simulated at once. Much of this room continues
updating outside the camera.

Initial detailed profiling found 29 simulation updates per displayed frame.
Floating blocks and their rider checks dominated; lightning and the black-hole
background also consumed substantial update time. That profiler adds overhead,
so FPS conclusions use separate runs without detailed instrumentation.

After the selected changes, the final dialogue comparison still spent about
260 ms updating and 30 ms drawing per frame. Normal player activity is more
expensive. This pass does not meet the 48–60 fps goal in Farewell.

## Selected changes

- `collisionfast`: direct checks for ordinary hitbox pairs and offset queries,
  rejecting self/noncollidable pairs early. Other shapes, subclasses and shared
  colliders retain the original path. Host checks compare 20,730 cases, including
  nonfinite coordinates, edge contacts and position preservation.
- `lightningedges`: refresh decorative edge visibility in the renderer's existing
  before-render callback. Every hazard, seed and bolt simulation update remains.
  Explicit immediate requests and unsupported callbacks retain the original path.
  Host coverage includes 1,000 frames with 1–29 updates per frame.
- `sceneintervals`: exact managed floor for small timer quotients, with the original
  math call for unusual values. Passed 100,000 double-bit floor comparisons and
  20,000 actual game timer comparisons.
- `debrispause`: pause stationary offscreen floating debris animation. Moving or
  pushed debris, camera re-entry and unsupported component/camera states retain
  their original updates. Passed 3,000 actual game movement/settling updates,
  player/explosion responses, camera margins and callback guards.
- `inlinemath`: the existing option to inline FNA Vector2 operators. No global
  inlining budget or initial JIT reservation increase is selected. Farewell
  comparisons showed a benefit that earlier Old Site measurements did not.
- `platformround`: exact managed round-to-even within `Platform.MoveH(float)` and
  `MoveV(float)`. Their other IL, pixel-motion callbacks, lift speeds and subpixel
  remainders remain. Passed 200,000 double-bit comparisons plus boundary cases and
  25,000 movement steps with virtual callback/exception checks.

The new methods are generated from the supplied game at runtime, with source
hashes guarding installation and additional checks on the Vita. The port adds no
proprietary compile-time assembly references or game IL. Unsupported methods
retain their originals. Physics steps are retained; hidden decorative animation
may pause.

The sine endpoint and black-hole colour caches showed no repeatable useful gain
and remain disabled. Their opt-in implementations and measurements are retained
for reference.

## Isolated performance comparisons

Compare within each pair below; the pairs span different trial builds.

| Change added | CPU work before → after | FPS before → after | Windows |
|---|---:|---:|---:|
| Initial collision shortcut | 620.218 → 553.956 ms | 1.6 → 1.8 | 14 / 17 |
| Lightning visibility deferral | 548.452 → 498.189 ms | 1.8 → 2.0 | 21 / 19 |
| Revised collision shortcut | 571.664 → 493.675 ms | 1.7 → 2.0 | 20 / 15 |
| Exact timer floor | 493.675 → 452.494 ms | 2.0 → 2.2 | 15 / 21 |
| Offscreen debris pause | 454.647 → 359.149 ms | 2.1 → 2.7 | 17 / 21 |
| Vector2 inlining, with debris pause | 359.149 → 335.645 ms | 2.7 → 2.9 | 21 / 21 |
| Exact platform rounding | 335.144 → 291.042 ms | 2.9 → 3.4 | 19 / 20 |

The additional sine cache measured 457.424 ms versus 452.494 ms without it in the
latest comparison. The earlier black-hole colour cache measured 501.199 ms versus
495.496 ms for its control. Neither is selected.

## Validation and release state

Managed/native builds and package matching passed. The final launcher and managed
DLL are byte-identical to the platform trial used for the final gameplay tests.
The setup helper changed only to give new installs the selected defaults;
existing settings and saves retain the existing preservation rules. The package
contains no game assets, native FMOD library or removed loading overlay.

All 26 benchmark-harness tests pass. Setup host checks passed five tests; three
optional game-fixture integrations were skipped. Runtime numeric checks and
actual lightning/debris application were confirmed on the Vita.

Two existing startup failures occurred during testing: a Mono
`ASYNC_SUSPEND_REQUESTED` / `REQUEST_RESUME` failure in the first debris/inlining
launch, and a code-write stall in c-00's control launch. Both produced no usable
gameplay windows and succeeded on retry. These remain runtime issues; the
suspension failure has not been attributed to inlining.

The selected Farewell c-00 → City 6 → Farewell c-00 reload test passed all three
loads, with exactly three correctly scaled TempA/TempB bloom allocations. Its
capture was checked and its original configuration restored.

The final build and selected play settings are installed. Normal startup passed
on its first attempt; the final title capture was checked. A fresh startup-log
read also confirms all six selected improvements installed, with no replay,
debug request, fatal error or optimization failure. Readbacks match the final
launcher, managed DLL and setup helper. Ordinary saves 0/1 and settings are
byte-identical to `snapshot-20260916-174823`; no progress was restored. Native
FMOD is unchanged (SHA256 `a4a0dfb4c36ffffc06d12d2b6da5e663afc6891029b17c51aab8a032718d2bd1`).
Test markers are cleared and VitaCompanion acknowledged `No-sleep disabled.`
The device is no longer owned by a test. Take a fresh save snapshot for future
work after the player resumes; never restore the older City snapshot.

## Evidence

Session artifacts live in `work/farewell-20260916/`:

- `*-comparison.tsv` and their run logs: isolated trials and exact restoration.
- `city-final-stationary.tsv`, `city-final-motion.tsv`, `c00-final-motion.tsv`,
  `farewell-final-motion.tsv`: final scene checks.
- `*-motion.json` and PNG captures: observed movement and visual checks.
- `*-host.log`, `platform-harness-tests.log`, `final-prep-tests.log`: host checks.
- `final-build-manifest.json`, `final-build-checks.log`, `final-trial.elf`: release
  identities and package validation. Prior trial identities are archived separately.
- `CONTINUE.md`: append-only device ownership and continuation notes.

Final device evidence: `transition-run.log`, `finish.log`, `final-normal.png`,
and `final-verification/state.json`. The package is
`build/src/launcher/celeste-vita.vpk`. Earlier renderer work is documented in
[GXM follow-up](gxm-2026-09-16.md).
