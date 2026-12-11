# Large-room crystal artwork — 2026-09-25

The installed build removes much of the rendering and empty-update work that
accumulates while exploring crystal-heavy rooms. In the saved Summit room,
the fully populated stress case improves from **10.8 to 20.8 FPS**;
a fresh copied save improves from **22.6 to 25.5 FPS**. Balanced,
Detail On, bloom and lighting remain enabled. This is a substantial improvement,
not a 60 FPS result or a fix for every large room.

## Cause and implementation

Summit A `g-01` contains 1,123 crystal hazards and 425 static clouds in a
2,560 × 3,256 room. Crystal connectors are separate entities. Once created
during a camera visit, their images continue through rendering after their
parent leaves view. Connector and border children also execute empty updates.

Only those connectors receive a generated sealed Entity subclass with a
conservative render check. Construction captures their immutable local bounds;
world position and camera remain live. Changed component lists, pending
callbacks and unsupported camera states retain the general path. Core colour
changes create new children and capture new bounds. There is no global entity
registry or additional check in every Entity.Render call.

Verified decorative children omit their empty updates. The parent hazards
retain their original simulation, collisions, movement, hue changes and lifetime.
The same treatment applies to the audited vanilla static cloud families after
checking their image and component lists. Their original parallax rendering
remains active. Animated, interactive and extended decals retain updates.

Crystal construction skips square roots for distant connector pairs. It keeps
the original scan, ordering and exact calculation near the strict 24 px threshold.
The separate same-binary warm construction profile measures approximately
987 → 766 microseconds per call. This is about 22% less construction time,
not a 22% frame-rate improvement; steady unprofiled controls were 20.7/20.8 FPS.

The vector-scale sprite path reuses the runtime's exact sine/cosine values for
three positive quarter turns. It preserves their small floating-point residues
and signed zero. Scalar draws, including rotating dust sprites, use their
original rotation path. A broader version slightly reduced dust-room performance
and was narrowed before deployment. Integer-angle experiments were not selected.

Runtime method hashes guard the relevant game paths. Unsupported assemblies
keep their original methods. No game IL or proprietary assets are distributed
in the hook source.

## Measurements

Vita at 444 MHz CPU and 222 MHz GPU/bus. Tests use copied sessions in debug
slot 4. These final comparisons use the same installed binary and wall-clock
rendered frames without managed profiling. The first five once-per-second
observations after readiness are excluded. Paired stationary tests have matching
room, player, camera, death count, time rate and pause/cutscene state.

| Scenario | Control FPS | Selected FPS |
| --- | ---: | ---: |
| Summit `g-01`, all crystal artwork instantiated | 10.8 | 20.8 |
| Summit `g-01`, fresh copied save | 22.6 | 25.5 |
| Summit dust room `d-11`, angle cache off/on | 24.6 | 25.2 |

The populated stress case calls the game's actual ForceInstantiate() and waits
for normal visibility to settle. It represents all artwork having been visited;
it is not an ordinary fresh load or a recording of the user's route. The Summit
stationary tests use player `(26712, -19528)` and camera `(26600, -19618)`.
Small differences between separate runs should not be treated as universal gains.

An earlier cross-room check of this suite, before narrowing the sprite overload,
measured Farewell `j-16` at 6.6 FPS disabled and 6.5 enabled after its introduction
settled (93/88 samples). This did not improve that room's separate bottleneck.
Previously rejected extra decal culling, player-collider traversal and indexed
crystal-outline traversal are not included in the selected implementation.

## Correctness and deployment

- 15,000 transformed-image cases check conservative bounds, camera re-entry,
  component changes, callback fallback and actual virtual render dispatch.
- 17,616 actual original/replaced construction and movement checks preserve
  image transforms, colours, depth and incremental connector geometry.
- Sprite validation compares 32,768 cases against original FNA with the existing
  float tolerance, plus 16,384 bit-exact cached/uncached comparisons. Adjacent
  float encodings, signed zero and nonfinite rotations are included. Native
  installation also checks the exact cache output before patching.
- 100,154 neighbor-distance and actual-construction comparisons cover rounding
  boundaries, nonfinite values and both attachment modes.
- 375 cloud construction/activity checks retain animated and extended decals.
- Final room validation exercised 272 × 718 pixels of camera travel, three
  ordinary deaths/respawns without invincibility, and four Core hot/cold phases
  with 30 child replacements. These used the same crystal/cloud implementation;
  the final sprite adjustment changes only which draw overload uses the cache.
- Captures of the populated Summit scene, camera traversal and Core rebuilding
  were inspected. Completed tests verified normal saves and settings byte for byte.

The final payload archive is `work/large-room-20260925/candidate-angles-vector`.
All three game payloads in `build/src/launcher/celeste-vita.vpk` match it exactly.
Normal startup, required hook installation, removal of diagnostics, installed
payloads and unchanged player files were verified in `work/large-room-20260925/final-check-20260925-061850`.
The dialogue-voice fix and earlier performance settings remain installed.
Evidence and proprietary fixtures stay in the ignored `work/large-room-20260925/`.
