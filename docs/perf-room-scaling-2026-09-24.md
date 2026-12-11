# Large-room visibility checks — 2026-09-24

Summit A `d-11`, copied from the player's current save, improves from **14.7 to
24.2 FPS median** in a same-binary stationary comparison. The room is 320×1040
pixels and contains 342 static dust hazards plus three moving ones. This remains
below 30 FPS, with intermittent lower samples.

The retained change optimizes the shared camera-edge queries. It does not
remove objects, pause their updates, change collision checks, or reduce effects.
Bloom and lighting remain enabled with Balanced's 50% targets. Venezia audio
work is paused and production audio is unchanged.

## Cause and change

Dust visibility checks repeatedly request camera edges during simulation and
both dust rendering passes. The original getters copy the inverse matrix and
transform a complete vector to obtain a single coordinate. Repeating this across
hundreds of objects makes even the decision to skip an offscreen object costly.
Slow frames then require additional fixed-timestep simulation updates.

`CameraEdges.cs` generates scalar queries against the camera's inverse matrix.
It retains the game's matrix invalidation, rotation, zoom, flooring and arithmetic
order, including zero products. There is no cached bound that could become stale
after camera movement. Runtime method hashes validate the supplied game and FNA
dependencies; unsupported implementations retain their original getters.

Tile clipping, lightning, barriers and several other entities also use these
queries. This reduces a shared per-object cost; it does not replace the engine's
linear entity scans with a spatial index. Large rooms with different dominant
costs need separate measurements.

## Measurements

FPS comes from the once-per-second debug observer, with method and GPU profiling
disabled. The first five samples are excluded. Both comparison runs used player
position `(14488, -7464)`, camera `(14480, -7554)`, death count 148, time rate 1,
and no pause or cutscene. Hardware clocks were CPU 444 MHz and GPU/bus 222 MHz.

| Summit treatment | Median FPS | Mean of samples | Lowest sample | Samples |
|---|---:|---:|---:|---:|
| Same build, original camera queries | 14.7 | 14.37 | 11.8 | 56 |
| Same build, scalar camera queries | 24.2 | 22.57 | 14.4 | 56 |

An earlier shipping-build baseline measured 15.6 FPS. The table uses the later
same-binary control to avoid attributing build-to-build variation to the fix.
One-second samples are not frame-time percentiles.

Farewell `j-16` was essentially unchanged: **6.5 FPS original, 6.6 FPS optimized**
over 69 and 68 settled gameplay samples. Both runs held player `(76896, -10472)`
and camera `(76848, -10612)`. The intro, pause menu used to skip it, and the first
five seconds afterward are excluded. Its crystal hazards already use direct
camera coordinates, and this change leaves its heavy simulation cost in place.

Separate detailed profiling of the original shipping build measured approximately
12.2 ms per simulation update, including 6.49 ms in all static dust updates and
2.64 ms in the player update. Nested within the dust work, `DustGraphic.Update`
took 4.72 ms and repeated `AddDustNodesIfInCamera` attempts took 1.52 ms.
`DustGraphic.Render` took 10.96 ms per rendered frame across its two passes.
These instrumented times include substantial profiling overhead and must not
be treated as ordinary-play frame costs or added across nested methods.

## Validation and reproduction

- 20,168 host comparisons against the supplied game cover dirty and unchanged
  cameras, negative positions, rotation, uniform/nonuniform zoom, and extreme
  matrix values. Matrix state and results agree.
- All four getters pass reference and post-install comparisons on the Vita.
- The stationary before/after captures were visually checked.
- A separate debug-slot fall moved the player through a 223-pixel vertical range
  and the camera through 248 pixels across six recorded positions. Newly revealed
  dust and moving hazards rendered correctly. This used invincibility and is a
  scrolling smoke test, not a matched FPS comparison or full-room traversal.
  The helper's conservative 300-pixel travel guard stopped automatic handback;
  the recorded movement and capture were reviewed before deployment. An earlier
  fixture that stayed near the bottom was not counted as a scrolling check.
- All 28 performance-harness tests pass, including rejection of partial camera
  hook installation.
- Each test uses debug slot 4 and checks both normal saves, settings and graphics
  configuration byte-for-byte. Existing startup code-lock stalls are excluded.

The runtime switch is `ux0:data/Celeste/camera-edges.txt`, read at launch.
The shared harness token is `cameraedges`; `ship` and new-install defaults enable
it. Removing the marker selects the original queries at the next launch.

The playable build is installed with this marker enabled. Normal startup and
all four hook checks passed, normal saves/settings match the fresh pre-test
snapshot, diagnostic markers are removed, and ordinary system sleep is restored.

Local evidence and the copied session are under `work/room-scaling-20260924/`.
The `run-session.py` helper accepts `--camera-edges --no-profile` for the candidate
and omits `--camera-edges` for the control. Keep the other shipping treatments
enabled: `--pathfinder-native --native-mode native-offset --water-mesh
--crystal-budget --boss-starfield-math`.
