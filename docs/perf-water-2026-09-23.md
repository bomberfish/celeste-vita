# Reflection water and falling crystals — 2026-09-23

Hardware measurements use the player's freshly copied Reflection A session in
room `00`, respawn `(-1112, -216)`, loaded into debug slot 4. Normal saves are
compared byte-for-byte after each run and never restored from older snapshots.
Balanced settings retain bloom, lighting, backdrops and displacement; bloom and
lighting targets remain at the player's 50% setting. The solved Seeker search
remains `native-offset`.

## Water bottleneck and implementation

The 608×176 lake has 121 animated rays and 2,550 mesh vertices. Its original
surface update rebuilds all geometry on every simulation step. Detailed timing
found roughly 28 ms per surface update; fixed-step catch-up reached 29 updates
per draw, multiplying this into about 804 ms of water work per displayed frame.
The original draw itself took about 21 ms. This case is primarily CPU work,
not evidence of a slow GPU water shader.

`WaterMesh.cs` separates animation from mesh construction using hash-checked
rewrites of the installed game methods. Every simulation update still advances
ripples, rays, timers and random state. A private snapshot retains the exact
inputs that the original mesh builder saw, including interactions later in the
same update. Geometry is built when the surface is drawn. Repeated draws reuse
it until the next update.

The render-only calculation also reuses shared endpoints, triangle corners and
colors. It traverses the private snapshot lists directly and indexes ripples in
ordered 32-pixel buckets. A vertex only visits nearby ripple candidates; source
order is preserved so floating-point additions retain their original order.
Nonfinite or unusual values use conservative fallbacks. Customized easing and
surface subclasses retain the original update. No water rays, vertices,
shader effects or simulation steps are removed.

The native installer resolves `Water+Surface`, installs the render consumer
before the update producer, and checks both entries before and after patching.
Removing `water-mesh.txt` restores the original behavior on the next launch.
A failed producer installation leaves the original complete mesh available.

## Water measurements

| Copied lake case | Median FPS | Conditions |
|---|---:|---|
| Original water | 1.1 | Profiling off, 35 accepted samples |
| Deferred mesh only | 16.6 | Profiling off, 60 accepted samples |
| Shared geometry and zero-contribution skips | 20.9 | Profiling off, 63 accepted samples |
| Ordered ripple lookup and direct snapshot traversal | 29.0 | Profiling off, 50 accepted samples |

The final installed binary repeated the stationary comparison:

| Final-build lake case | Median FPS | Accepted samples | Sample range |
|---|---:|---:|---:|
| Water optimization off | 1.1 | 22 | 0.9–1.1 |
| Water optimization on | 28.9 | 35 | 28.6–29.1 |

These numbers describe the stationary underwater view in this copied session,
not every water room. Startup code-lock stalls were excluded and retried.
Profiling results are used for attribution, not mixed into the FPS comparisons.
A detailed run of the final water implementation measured approximately
7.5 ms for mesh preparation per draw. The remainder of the level's render and
update work still prevents 60 fps in this view. The final screenshot preserves
the underwater rays, distortion, lighting and geometry.

## Falling sequence

A diagnostic marker starts the original player state 18 in debug room `6A/02b`.
The test falls through `02`, `01` and `00`, lands in the lake and exits the
cutscene with zero deaths. It cannot run against a normal save slot.

On the same final binary, the dense section's heaviest sampled window spent
29.4 ms per drawn frame in `CrystalDebris.Update` with the budget off, versus
18.4 ms with it on. Catch-up multiplies this work, so this is not a per-fragment
microbenchmark. The original smash also calls
`Freeze(0.01f)` intentionally; that timing remains intact. The `crystal-debris-budget.txt` option limits normal smash fragments from eight
to six only during Reflection's falling state. Boss shatters and destruction
outside that state retain eight. The detailed test's late room `02` sample rose
from 10.1 to 12.4 fps; the transition into `01` still dipped from 4.9 to 6.2 fps.
These short, profiled samples establish a modest improvement, not a complete
fix for transition hitches. Both runs reached the lake with zero deaths.
The whole-run median is dominated by the lake tail and is not a fall FPS result.

## Movement and other rooms

The Reflection swimming replay covered player X from -1204 to -868 and Y from
-320 to -216, with substantial camera movement in both axes. It added no deaths
and measured 28.95 fps median (22.8–29.8 across accepted one-second samples).
The surface and underwater screenshots were inspected. Golden Ridge `a-01x`,
with the copied fixture positioned in its pool, measured 36.3 fps median; its
water, waterfall and background rendered correctly. The simple City room `1`
control measured 60.0 fps median and rendered correctly. These are validation
runs, not matched before/after comparisons or a new City performance gain.

| Final-build check | Median FPS | Accepted samples | Sample range |
|---|---:|---:|---:|
| Reflection swimming replay | 28.95 | 50 | 22.8–29.8 |
| Golden Ridge pool, `a-01x` | 36.3 | 43 | 35.9–36.6 |
| Simple City room, `1` | 60.0 | 44 | 59.5–60.0 |

## Correctness checks

The host water test compares 1,674 simulation states and 594 complete mesh byte
buffers against the supplied game's original methods. Cases cover widths up to
1,920 pixels, several orientations, 1–29 simulation steps between draws, ray
aliases, shorter lists, post-update interactions, colors, changed easing, signed
values and NaN/infinity fallbacks. The actual rewritten crystal-destruction body
also preserves ordinary and boss burst arguments in the host test.

The shared IL rewriter now supports sequential, disjoint `try/finally` regions.
Its cleanup/output tests, the existing Pathfinder tests and the tentacle mesh
comparisons pass. Nested handlers and catches remain rejected.

Managed and native builds passed, along with shell syntax checks and compilation
of the Python test harnesses. The water and fragment-budget options are included
in the shipping configuration and owned/restored by the performance harness.

## Existing startup limitation

Several launches hit the previously recorded native code-write lock stall before
the new hooks ran. These attempts were excluded from gameplay measurements;
their diagnostic markers were cleaned and normal saves were verified unchanged.
One batch exhausted four launch attempts and stopped. Rebooting restored test
progress; only unfinished cases were resumed. An FTP greeting failure also
required a reboot. Neither startup locking nor that network failure is fixed by
the water changes.

## Installed playable build

The final candidate is installed and verified by readback. Water mesh snapshots,
the Reflection fragment budget and the existing `native-offset` Seeker search
are enabled persistently. Normal startup completed on the second attempt after
one excluded startup lock stall; the title screen was captured and inspected.
All test markers are removed and VitaCompanion acknowledged `nosleep off`.

Normal save slots 0 and 1, settings and `graphics.cfg` match the fresh pre-test
snapshot byte-for-byte across all 25 completed or cleaned test attempts and the
final normal launch. No older saves were restored.

| Installed file | SHA256 |
|---|---|
| `eboot.bin` | `27b2d526c46402acf4d5d47a5b119c566a6d094aa9c40a7fcca3fb22c6896d27` |
| `CelesteVitaContent.dll` | `643993a4ec6dd10dbf2370a333002457764ad5524c7f025e9012357be823e7b9` |

Private logs, copied sessions, manifests and screenshots are under
`work/water-20260923/`. `save-audit.json` records the complete save comparison;
`final-check-20260923-232232/verification.json` records installed hashes and final
player-file checks. `finish-session.log` records startup and sleep restoration.
