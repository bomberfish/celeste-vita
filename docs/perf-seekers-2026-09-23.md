# Seeker pathfinding optimization

The [simultaneous-charge follow-up](perf-seeker-charges-2026-09-23.md) adds
per-query room lookup hoisting and supersedes this report's installed build and
shipping marker. The measurements below remain the results of this earlier pass.

Balanced graphics are retained with bloom and lighting enabled and their targets
at 50%. This change does not reduce Seeker particles, trails or distortion, or
change attack timing, collision, path choice or the game's intended slow motion.

## Why stationary tests missed the problem

The moving two-Seeker fixture is Temple A room `e-07`, using a copied Session in
debug slot 4. It starts at `(6532,1344)` and alternates right/jump and left/jump
at three-second intervals (a six-second cycle). Each direction is held for 1.5
seconds, followed by a 1.5-second release. Debug invincibility prevents death/respawn work from dominating
the comparison. Normal player slots are never selected.

Detailed original-code profiling attributed a median 3.93 ms per rendered frame
to `Pathfinder.Find` and 6.64 ms to `Seeker.Update` (inclusive of pathfinding).
The longest sampled search took 54.8 ms. `AttackBegin` averaged only 4 microseconds
per rendered frame. These elapsed timings include scheduling and profiler cost;
they are attribution evidence, not ordinary playable frame rates.

Moving the player causes repeated searches. A stationary player can leave the
Seekers settled against a wall and conceal this workload.

## Implementation

`PathfinderGrid` validates the supplied Find, virtual tile getter and cost comparer
IL hashes before installing a replacement. It rebuilds occupancy on every query,
including live tile edits and moving collidable solids. Segment lookup is hoisted
out of the inner grid loop. Checked managed interior references remove repeated
rectangular-array helper calls. A specialized binary search preserves descending
cost order, midpoint selection, equal-cost ties and duplicate frontier entries.

The native option performs the sorted-frontier search in C over pinned cells.
Field offsets and sizes are discovered with CLR-generated accessors on pinned
samples; no CLR object-header offsets are assumed. The bridge validates that the
cells contain only booleans, integers and nullable integer points. The grid and
actual four direction vectors stay pinned for the complete call. Native integer
wrapping and floating-point conversion preserve the supplied search's behavior.
The original supplied IL still handles live obstacles, failure reporting and path
reconstruction. Unsupported sizes or native queue allocation limits restart the
full original method, which resets any partially visited cells.

The reusable native queue is mutex protected and capped at 65,536 entries
(512 KiB maximum, allocated as needed). The managed private frontier list is
scratch state; the native branch leaves its initial entry there, and the next
search clears it. Render and callers use the reconstructed path, not that list.

No proprietary assembly is a compile-time dependency or bundled by these changes.
An occupancy/path cache prototype was rejected after it failed to improve the
moving workload and has been removed from the shipped implementation.

## Direct search comparisons

The debug-only device oracle creates two separate Pathfinder instances, clones
the supplied original IL and compares it with the actually installed Find entry.
It checks success and every waypoint for 128 fixed queries, alternates invocation
order, and does not modify live Seeker paths.

| Version | Original mean per call | Installed mean per call | Result |
|---|---:|---:|---|
| Managed grid/address/priority search | 13.35 ms | 10.72 ms | 128 exact paths |
| Native sorted frontier | 13.61 ms | 6.11 ms | 128 exact paths |

The native run made 136 native calls including eight warmups, with zero native
fallbacks. This is about 55% less time per search in that workload. It is not a
55% whole-game frame-rate gain.

Evidence: `run-20260923-192046-e07-search-bench` and
`run-20260923-194532-e07-native-bench-retry` under `work/seekers-20260923/`.

## Moving-room measurements

Four profiling-disabled runs use the same installed native candidate, toggling
only the pathfinder marker. Five initial debug samples are discarded. All runs
retain two Seekers, room `e-07`, death count 217 and the same saved graphics.

| Run | Median FPS | 10th-percentile sample | Sampled attack median | Attack samples |
|---|---:|---:|---:|---:|
| Native A | 32.20 | 24.7 | 30.35 | 18 |
| Original A | 33.20 | 19.7 | 26.60 | 15 |
| Native B | 29.95 | 21.9 | 27.30 | 29 |
| Original B | 26.05 | 11.4 | 23.00 | 27 |

The lower-end samples improve in both pairs, while whole-run medians overlap.
Attack histories and player knockbacks vary even with the same timed inputs, so
these runs do not establish a fixed FPS gain or a solved 60-fps workload.
The attack column is an observational subset, not a separate matched experiment.
The original runs include deep warm one-second dips to 6.7/6.9 fps; the native
runs bottom out at 21.0/15.8. Single minima are especially sensitive to scheduling.

Evidence and save hashes: `moving-comparison.json` under the work directory.

A second replay reverses direction every 0.8 seconds with almost no release time.
It produces 29.8 fps with native search (55 samples, 16 sampled attacking states)
and 33.55 fps with the original (56 samples, only four sampled attacking states).
The native player was knocked into the left chamber while the control moved to
the right; camera position and subsequent pursuit differed. The 10th-percentile
samples are 19.0 versus 25.0 fps, respectively. This comparison is inconclusive
for a performance regression or gain, and prevents claiming a general moving
FPS improvement from this pass. It is retained in `continuous-comparison.json`,
not discarded because its median favors the control. Both runs keep the same
room and death count, with two Seekers loaded.

The defensible isolated result is the exact-query search-time reduction. The
intermittent replay suggests improved worst periods, but sustained real-play
benefit remains less certain and the heavy room still falls well short of 60 fps.

## Remaining attack cost

A separate native-search run uses detailed managed timing and serializes one GPU
frame in 120. It is attribution only; its 26.2-fps median is not playable throughput.
Warm inclusive medians per rendered frame are 5.93 ms for both Seekers' updates,
2.74 ms for player updates and 1.76 ms for Temple eyes. Seeker attack startup is
4 microseconds, trail creation 36 microseconds, and trail pre-rendering 110
microseconds. CPU submission in `Distort.Render` is 171 microseconds; that value
is not the shader's GPU execution time. The original Find profiler entry is
replaced, so its native work remains inside Seeker.Update rather than appearing
as a separate Find counter.

In the eight serialized GPU samples, backbuffer end/wait is the largest individual
pass (median 6.33 ms); displacement-buffer end/wait is 0.61 ms. Serialization
changes scheduling and tile costs, and the Level target also includes distortion,
so these numbers cannot isolate the anxiety shader or be summed into an ordinary
frame budget. They do not justify removing trails or disabling bloom/lighting.
The scene retains substantial update and rendering work after the search change.

Evidence: `run-20260923-200019-e07-native-attack-detail` and
`native-detail-summary.json`. The earlier rejected low-resolution grading pass
is documented in `gxm-2026-09-16.md`; this pass does not reintroduce it.

## Validation

The host oracle compares 3,840 complete Find calls for each managed/native variant
against the supplied original. It checks exact success, paths, debug endpoints,
last-path ownership and every room tile's Solid, Cost and Parent. Cases cover
moving/noncollidable solids, live tile edits, repeated queries, existing caller
paths on failure, unsupported bounds and tall-room cost overflow. Small movable
grids are exercised while another thread repeatedly requests garbage collections.
There are 1,226 actual native calls and no unexpected fallbacks. A separate
64-entry native-queue build forces 864 fallbacks; all 3,840 complete comparisons
still match, including recovery after a partially visited search.

A separate C test passes 240 padded-layout, room-bound and queue-reuse cases under
AddressSanitizer and UndefinedBehaviorSanitizer. The runtime IL tests also pass
707 method-output comparisons and normal/exceptional try/finally cleanup checks.
The debug-scene tests verify normal-save isolation.

Hardware harnesses back up fresh normal saves and verify their bytes, settings
and graphics afterward. They never restore old progress. Known preexisting JIT
startup code-lock stalls are excluded and retried, never counted as gameplay.

## Configuration

`ux0:data/Celeste/pathfinder-grid.txt` containing `native` selects the native
search plus managed grid improvements. An empty file selects the managed-only
optimization; removing it restores original Find behavior on the next launch.
Unknown supplied IL retains the original. Native setup failures retain the
managed optimization and log the reason.

`vita-perf-config.sh` includes the native option in its play configuration.
`vita-autoperf.sh` owns/restores the marker and accepts `pathfindergrid` and
`pathfindernative` variants. Applying the full configuration is unnecessary when
upgrading an existing player installation: only the measured marker is needed.

## Installed build and final checks

The stationary City room `2` regression passes at 59.9 fps over 33 warm samples,
with the native option enabled and no profiling. It keeps its music event,
position and death count. This confirms no observed regression in that simple
control, not 60 fps throughout City or Temple. Evidence:
`run-20260923-201425-city-native-regression-retry`.

The tested native build is installed on the Vita with `pathfinder-grid.txt`
containing `native`. The final normal launch passed on its first attempt, and its
title-screen capture was visually inspected. All diagnostic markers are absent;
normal saves, settings and graphics remain byte-identical. VitaCompanion
acknowledged `nosleep off`. The game is left at the ordinary title screen.
Evidence: `final-check-20260923-201644/verification.json` and `final-console.log`.

The archive `work/seekers-20260923/candidate-native/` contains the matching ELF,
VPK, executable, managed DLL and manifest. The VPK's executable and DLL match the
installed candidate, and its SFO retains `ATTRIBUTE2=12`.

- `eboot.bin`: `02e649397dfde990771089999f9983b4e2de58ac069c11c5d948176e0b99fd51`
- `CelesteVitaContent.dll`: `f83822f754ff3979ba4509cb5ae0e1f4134df52d2083439b24e399016372f14d`

This pass establishes a substantial reduction in search cost. The heavy
multi-Seeker slowdown is not fully resolved; whole-game moving comparisons
remain variable, and a general FPS improvement should not be claimed from the
microbenchmark alone.
