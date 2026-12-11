# Summit's dense crystal checkpoint — 2026-09-28

The player's current Summit A save is in `g-01`, at player position
`(27376, -20224)` and camera position `(27168, -20306)`. A fresh copied-session
stationary control measures **22.9 FPS** with Balanced, Detail On, bloom and
lighting enabled. This investigation measures the remaining slowdown; it does
not deploy a new optimization or change collision behavior.

## Collision hypothesis

This room contains **1,123 crystal spinners**, rather than ordinary strip-spike
entities. The player scans the tracked `PlayerCollider` list every simulation
update. However, the crystal update already disables collisions while invisible
and periodically limits visible crystals to a 128-pixel distance on each axis.
The collision helper rejects disabled entities before shape intersection.

Applying those vanilla rules to the static map and this settled camera gives
**84 crystals in view and 35 within collision distance**. These are counts
derived from map positions, not instrumented collision callbacks. All map
crystals in this room have `attachToSolid=False`.

Thus distant crystals still cost list traversal and visibility/update work, but
the game is not performing circle/rectangle intersections against all 1,123.
The profile times the entire player update, not the collision loop separately;
it cannot attribute all player time to collision detection. Permanently deleting
apparently buried hazards is not justified by these measurements.

## Drawing and repeated simulation

Each visible crystal can have four foreground image pieces plus connector
images. Its border draws each image four times at one-pixel offsets, followed
by the ordinary artwork pass. The settled detailed profile observes:

| Work | Inclusive ms per rendered frame | Calls per rendered frame |
| --- | ---: | ---: |
| Engine update | 35.36 | 4.24 |
| Engine draw | 32.34 | 1 |
| Entire player update | 9.03 | 4.24 |
| Crystal updates | 7.54 | 4,763 |
| Crystal borders | 10.96 | 84 |
| All image rendering | 9.84 | 2,829 |
| Decal rendering | 2.73 | 425 |

These are **instrumented attribution figures**, not normal-play costs. Inclusive
times overlap: border time already includes its image renders, and engine update
includes player/crystal updates. Do not add the rows together. Instrumentation
reduces this scene to about 14 FPS and increases fixed-step catch-up work; the
unprofiled control usually performs two or three updates per rendered frame.

The outline is approximately one third of instrumented engine drawing time.
Image calls are CPU sprite submissions, not separate GPU draw calls; SpriteBatch
already combines them into a much smaller number of batches. Optimizing this
path requires reducing repeated image preparation/submission work as well as
considering GPU work.

## Relation to the previous large-room fix

The selected connector culling, empty-update removal, cached connector bounds,
static-cloud handling and exact quarter-turn math from
[`perf-large-rooms-2026-09-25.md`](perf-large-rooms-2026-09-25.md) are active.
That work removed substantial accumulated offscreen artwork. It did not remove
the parent hazard scans or the repeated drawing of visible crystal pieces.

The earlier results at player `(26712, -19528)` are a different checkpoint and
must not be presented as this run's control. Previously rejected invisible
update shortcuts, collider-list micro-optimizations and outline-list rewrites
provided little or no measured benefit. A spatial index that avoids visiting
distant hazards, or a verified reduction in crystal image work, is a stronger
follow-up than repeating those changes. Any such change still needs collision,
camera re-entry, movement, artwork and Core colour-rebuild validation.

## Evidence and measurement boundaries

Tests use the isolated `VNZG00001` app, copied session in debug slot 4, 444 MHz
CPU and 222 MHz GPU/bus. Ordinary player saves and settings are protected against
the fresh snapshot taken after the user's latest play session. The controllers
request cooperative game exit and verify balanced decoder lifetimes before a
cleanup reboot resets the experimental audio worker.

- Snapshot: `work/spikes-20260928/snapshot-20260928-140049`.
- Detailed profile: `run-20260928-140420-current-detail` under that work root;
  24 settled profile windows used for the table above.
- Unprofiled control: `run-20260928-140913-current-baseline`; 59 settled samples,
  median 22.9 FPS, observed range 20.3–23.4 FPS.
- Analysis: `work/spikes-20260928/analyze.py` and `analysis.json`.

The control excludes its first five state observations and ends its measurement
before requesting a screenshot. Capture and shutdown stalls are excluded.
The earlier detail controller lacked that explicit endpoint: its raw
`result.json` includes the tail, so attribution uses settled pre-capture windows
from the log instead. Screenshots were inspected to confirm the expected scene.

The additional GPU pass-timing run, `run-20260928-141358-current-gpu`, detected
physical controller input and player/camera movement shortly after readiness.
It was discarded, including its partial timings. There is no accepted new GPU
pass-latency measurement for this checkpoint; the evidence above establishes
expensive managed scene work without claiming a precise CPU/GPU split.

All three controllers completed recovery and restoration. Their
`player-after.json` files verify both normal saves, game settings, graphics
settings and the production payloads unchanged. The playable beta executable
was restored with byte-for-byte transfer verification, private audio logs were
restored, and all journaled diagnostic markers were removed. There is no pending
device recovery or active measurement.
