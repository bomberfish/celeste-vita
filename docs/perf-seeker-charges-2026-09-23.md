# Simultaneous Seeker charge follow-up

The repeated two-Seeker charge fixture improves from 26.9 to 29.3 fps during
simultaneous charges with CPU profiling disabled. This is a modest improvement;
it does not establish that the player's intermittent 15-fps drops are resolved.
Balanced graphics, bloom, lighting, trails and distortion are retained.

The previous native frontier search left a costly part of pathfinding unchanged.
In Temple A `e-07`, rebuilding waypoints repeatedly asks for `Level.LevelOffset`.
That property resolves the room twice by linearly searching the chapter's room
list. Resolving it once per reconstruction removes repeated searches without
changing the path, attack timing, collision or any visual effects.
The query header also reads the same room bounds four times; the replacement
resolves them once for that query.

The runtime patch validates the supplied Find method and the offset getter's
complete dependency chain before rewriting this call site. The value is a local
for that invocation, so subsequent searches and room transitions read fresh data.
The original search, reconstruction, simplification and failure handling remain
supplied by the player's game. No proprietary assembly or game IL is bundled.

## Attribution

A buffered 45-second frame trace reproduced long frames with both Seekers
charging. One 105-ms frame contained 89 ms of simulation and 15 ms of drawing.
Twelve Find calls consumed 49 ms; the native frontier searches themselves used
5.2 ms. Several fixed simulation steps ran between rendered frames, amplifying
the search cost into sustained low frame rates. This is a CPU explanation for
these captured drops, not a claim that all rendering work is cheap.

The diagnostic buffers timings and attack states in memory, then writes them
once after measurement. It suppresses the debug scene's one-second state logs
while recording. This avoids per-frame or per-second log writes during sampling.
Selective CPU instrumentation still adds overhead; final throughput measurements
must be performed with that instrumentation disabled.

An initial moving candidate run improved the long-frame distribution but had no
simultaneous charging frames. It is retained in `profile-comparison.json` and is
not accepted as proof of simultaneous-charge improvement. The debug repeat
fixture resets both Seekers every three seconds and keeps a moving target in
one chamber. Their actual charge coroutine, collision and effects still run.
This is explicitly a synthetic stress fixture, separate from ordinary movement.

## Repeated charge measurements

All runs use the same Temple A `e-07` debug fixture, two Seekers and graphics
configuration. The fixture resets both Seekers every three wall-clock seconds.
Five warmup seconds are discarded from each 45-second buffered trace. Each arm
contains actual simultaneous charges in all 14 measured cycles. Method timing
and periodic debug-state logging are disabled while collecting frames.

| Configuration | Overall mean FPS | Both charging mean FPS | Both charging frames | Both charging p99 frame time |
|---|---:|---:|---:|---:|
| Previous native search | 26.61 | 26.92 | 371 | 49.14 ms |
| Native search with bounds/offset hoisted | 29.11 | 29.33 | 404 | 45.35 ms |
| Above plus experimental shared map lookup | 29.13 | 29.16 | 404 | 42.56 ms |

FPS is total frames divided by their elapsed duration; the charging subset uses
the actual Seeker state at each sampled frame. It is not an average of per-frame
reciprocals. The offset-only arm still has rare 101.9-ms charging and 185.4-ms
overall frames, so the lower p99 must not be presented as elimination of stalls.
Attack/collision histories are not perfectly deterministic even in this fixture.

Evidence under `work/seeker-charge-20260923/`:

- `run-20260923-210235-repeat-plain-native`
- `run-20260923-205956-repeat-plain-native-offset-retry1`
- `run-20260923-210732-repeat-map`
- `map-comparison.json` and `repeat-plain-comparison.json`

## Rejected experiments

Copying the navigation grid in native code did not improve its approximately
0.45-ms per-query cost: pinning and crossing between managed and native code
cancelled the faster inner loop. That experiment is archived in
`work/seeker-charge-20260923/rejected-grid/` and removed from the final sources.

A direct scan of the live room-list backing array also passed 6,000 comparisons
against `MapData.Get`, including live renames, list edits, duplicates and null
behavior. It added no measurable mean FPS after the per-query hoisting, so it
was removed from production. The sources and tests are archived in
`work/seeker-charge-20260923/rejected-map/`; `candidate-map/` retains its binaries.
One run with a better extreme tail is insufficient justification for retaining
another global method replacement.

## Validation

Host comparisons exercise 3,840 complete original/replacement queries per
managed, native and forced-fallback variant. Paths, success, full tile state,
debug endpoints, moving solids, live tile edits and failure handling match.
The normal native variant has zero fallbacks; the restricted queue forces 864
fallbacks while retaining exact results. Existing debug-save isolation and idle
touch tests pass. Hardware runs back up fresh normal saves and check them afterward;
they do not restore old progress.

Known startup `code-write: depth=1 waiters=1` stalls are excluded and retried.
They occurred in both control and candidate configurations before measurement.
The selective-profile repeated control succeeded, but its candidate exhausted
startup retries; there is no paired selective-profile result from that attempt.

## Configuration

`ux0:data/Celeste/pathfinder-grid.txt` containing `native-offset` selects native
frontier search plus the new per-query hoisting. `native` retains the previous
native behavior, an empty marker selects the managed search optimization, and
removing the marker restores the original Find on the next launch. Unsupported
source methods retain the existing fallback behavior.

The shipping configuration selects `native-offset`. The performance harness
owns/restores the diagnostic frame marker and accepts `pathfindergrid`,
`pathfindernative` and `pathfinderoffset`. It also clears/restores the rejected
`map-lookup.txt` experiment to keep older installed candidates out of controls.

## On-device path oracle

The final offset-only build matches all 128 original/installed queries, including
every waypoint, with 136 native calls including warmups and zero fallbacks.
Original Find averages 13.404 ms and installed Find 3.216 ms in this fixed-query
fixture. The previous native build measured 6.11 ms installed in the earlier
report; these isolated timings are not whole-game FPS measurements.

The oracle runs before debug-scene readiness and the subsequent moving capture.
Evidence: `run-20260923-211854-moving-playable-oracle-retry1`.

## Normal movement check

The same run's ordinary shuttle replay averages 33.57 fps over 1,344 warm frames.
Its p99 frame time is 43.73 ms and its slowest full one-second window is 28.14 fps.
The player ends in the right chamber (warm X range 6604–6732). There are no
simultaneous-charge frames, so this is a movement/visual regression check, not
evidence that the user's worst-case charge dips are fixed. The captured Temple
scene was inspected with bloom, lighting and distortion enabled.

Evidence: `moving-playable-summary.json` and the same run's buffered trace.
Normal saves, settings and graphics are unchanged. Five preceding launch attempts
failed before measurement (four on the rejected map build and one on the final
build); cleanup and save verification passed for each excluded attempt.

## Playable package

`work/seeker-charge-20260923/candidate-playable/` contains the matching ELF, SELF,
managed DLL and VPK. The executable, DLL and ELF are byte-identical to the measured
offset-only `candidate-final/`. The VPK payloads match and retain `ATTRIBUTE2=12`.

- `eboot.bin`: `37dece4c692f7bd1d358306104c636dd9ce879e3ac8367bc1ef825a468e07a6c`
- `CelesteVitaContent.dll`: `e6aace16ae7dad6f2dd4e0fb00f44fbb702e83d34eeb999f39cbc579c6d9f4ec`

Deployment readback passed (`work/general-20260923/deployment-20260923-211657`).

The stationary City A room `2` control retains a 59.9-fps median across 38 warm
samples without profiling. Its music event, position and death count stay stable.
Normal saves, settings and graphics remain unchanged. The first launch stalled
before gameplay and was excluded; the retry passed. Evidence:
`run-20260923-212247-city-playable-regression-retry1`.

The final normal launch passed on its first attempt. The title capture was
visually inspected. Installed executable and DLL hashes match the archive;
`pathfinder-grid.txt` contains `native-offset`, and all diagnostic markers and
the rejected map marker are absent. Both normal saves, settings and graphics
match the fresh snapshot taken at the start of this entire pass. Nothing was
restored over player progress. VitaCompanion acknowledged `nosleep off` and the
game is left at the ordinary title screen.

Evidence: `final-check-20260923-212532/verification.json`, `final-console.log`
and `work/capture-final-check-20260923-212532.png`.

The observed repeated-charge improvement is about 9%. Heavy multi-Seeker play
remains below the desired frame rate, and neither all 15-fps drops nor the
intermittent startup stalls are resolved by this pass.
