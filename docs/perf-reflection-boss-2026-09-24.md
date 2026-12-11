# Reflection Badeline fight — 2026-09-24

The retained starfield optimization improves the late `boss-18` movement test
from **21.0 to 22.45 fps**. This is a modest improvement of about 7%; the fight
still falls short of 30 fps in dense rooms. The early `boss-02` movement test
improved from **26.3 to 27.9 fps**. Bloom, lighting, water distortion,
all 200 boss-background particles and gameplay timing remain enabled.

Tests use fresh Reflection A sessions in debug slot 4. The player's normal saves
are not loaded into these tests. Both normal saves, save settings and
`graphics.cfg` are checked byte-for-byte after each run against fresh backups.
Balanced uses 50% light and bloom targets. The native Seeker pathfinder and the
previous water/debris improvements stay on. Hardware clocks are CPU 444 MHz,
bus 222 MHz, GPU 222 MHz and xbar 166 MHz.

## Retained change

`BossStarfieldMath.cs` skips redundant direction math after a particle reaches
its target heading. It computes the destination vector and wrapped-angle
threshold with the actual game's math once per update. A particle takes the
shortcut only when its current vector matches and the original `AngleApproach`
would return that exact destination. Every position update remains intact.
Turns and zero, negative or unordered steps retain the original path.

The runtime rewrite checks hashes of the original update and its math helpers.
It is generated from the user's supplied game assembly, without embedded game
IL or compile-time references to proprietary assemblies. Remove
`boss-starfield-math.txt` to select the original update at the next launch.
First-run setup and the `ship` configuration enable the measured implementation.

## Measurements

FPS comes from the debug observer once per second with method and GPU profiling
disabled. The first five samples are excluded for startup. Movement uses
`scripts/autoinput/reflection-boss-motion.txt`, including live beams, shots,
jumps and deaths. It does not disable damage or change boss timing.

| Room and treatment | Median FPS | Samples |
|---|---:|---:|
| Early `boss-02`, original paths, movement | 26.3 | 47 |
| Early `boss-02`, settled headings only, movement | 27.9 | 49 |
| Late `boss-18`, same-binary original-path control, movement | 21.0 | 50 |
| Late `boss-18`, settled headings only, movement | 22.45 | 46 |

Detailed profiling is separate from these FPS comparisons. Original starfield
work measured about 0.915 ms per simulation update; the retained shortcut
measured about 0.225 ms. Catch-up frames perform several simulation updates for
each rendered frame, so reducing per-update work also reduces that overhead.

Tentacle mesh preparation still costs roughly 6.3–6.6 ms per rendered frame.
The sampled GPU-pass diagnostic reports about 18 ms of CPU submission in the
Gameplay pass and 3.4 ms of `end+wait`. Backbuffer `end+wait` is about 6 ms.
Those waits include diagnostic serialization; they do not establish a general
GPU bottleneck or predict the benefit of a renderer change.

A separate final-build smoke test in the 1,720-pixel-wide `boss-19` room used
only debug-slot invincibility, grabs, jumps and diagonal dashes. The player moved
1,268 pixels and the camera scrolled 1,126 pixels while boss beams remained
active. Rendering and save checks passed. Its mixed movement/stationary samples
had a 20.3 fps median and an 11.6 fps minimum one-second sample. This is not a
matched normal-play comparison; it confirms that the corridor still has severe
dips and that camera movement was exercised. No full-room traversal is claimed.

## Validation and rejected experiments

- 2,400 exact complete particle-state comparisons cover turns between horizontal
  and vertical rooms, visibility/alpha changes and negative/zero time steps.
- The retained tentacle snapshot path passes 100 complete mesh comparisons,
  including catch-up updates, later entity mutations and color fades.
- All 27 performance-harness tests pass, including treatment evidence and
  configuration restoration checks.
- Managed, native and setup-helper builds pass. Existing linker enum-size
  warnings remain unchanged.

The following prototypes were removed from production after hardware tests:

| Prototype added to settled headings | Late-room movement FPS | Decision |
|---|---:|---|
| Crystal-outline quad cache | 22.25 | No improvement |
| Direct crystal-outline input reuse | 22.45 | No improvement |
| Tentacle UV reuse | 22.35 | No improvement |

UV reuse hit almost every frame but only lowered profiled mesh preparation from
about 6.6 to 6.3 ms. Outline caching reduced profiled callback counts and apparent
method time without improving unprofiled FPS. These changes are not shipped.
A general trigonometric cache was faster on the host but slower on the Vita.
Conservative tentacle culling also failed to improve hardware results.
Rejected sources and logs remain in the local work archive.

Known startup code-write stalls are excluded, cleaned up and retried. They
remain an unresolved startup issue and are not counted as performance samples.

## Detail menu

The separate **VITA GRAPHICS → Detail** option ships in this build. It controls
water distortion immediately and defaults to On even when an older config omits
`detail`. Water surfaces, rays, swimming, bloom and lighting remain intact when
it is disabled. Preset changes leave this independent option editable.

The hardware options capture shows **Balanced**, **Detail On** selected and
editable, and the preset-owned effect rows disabled as intended. The test used
the player's actual B-to-confirm mapping. It did not alter settings. The menu
capture establishes placement and enabled state; it is not a water-distortion
performance comparison or an on/off visual comparison.

## Artifacts

Local evidence is under `work/reflection-boss-20260924/`. The matching game,
managed DLL, setup helper, VPK and symbol ELF are archived in
`candidate-shipping/`, with SHA-256 hashes in its `manifest.json`.

The final deployment read back and matched all three installed payloads: game
executable, managed hook DLL and setup helper. A normal title-screen launch
completed after one excluded startup stall. Normal saves and settings still
matched the fresh session snapshot byte-for-byte; all test markers were removed.
Verification is in `final-check-20260924-023554/verification.json`. Sleep
prevention was released at that handback, before the separate Venezia session.
