# Testing this port without watching it

For current debug-save checkpoint measurements, City music findings and settings,
start with [`perf-2026-09-16-city.md`](perf-2026-09-16-city.md) and
[`gxm-2026-09-16.md`](gxm-2026-09-16.md). Older conclusions below are historical
context, especially references to effects being disabled.

The port's remaining questions are all hardware-only and most take five minutes a
run, so the loop that matters is "try N configurations, come back later". This is
that loop. It was built because performance work on this port kept producing
retracted conclusions, and every retraction had the same cause: a single watched
run, compared against something that was not a valid control.

## Running it

```
scripts/vita-autoperf.sh <ip> <arm> [arm ...]
```

An arm is a comma-separated list of tokens:

| token | effect |
|---|---|
| `none` | no markers -- the stock path |
| `bloom` `lighting` `displacement` `backdrops` `hudbuffer` | joined into `cut-effects.txt` |
| `cdram` `lpddr` | render-target memory pool |
| `tiled` | tiled render-target colour surfaces |
| `merge` | merge same-target passes |
| `probe2` `probe4` | **measurement only** -- shrink every viewport by 1/N. The image is deliberately wrong |
| `passtiming` | **measurement only** -- serialize one frame in 120 to report latency by render target; its FPS is not a play result |
| `defertex`, `hireshalf` | defer unused texture bindings; render oversized HUD/wipe targets at panel resolution |
| `reserve16`, `reserve32` | leave that many MiB of CDRAM for render targets, moving later sampled textures to main RAM |
| `nativesprites`, `spritefast`, `spritequeue` | native vertex math; optimized Draw wrappers; wrappers with direct deferred queuing |
| `tilefast`, `tilereplay`, `tilestamps` | segment-based traversal; validated tile replay; experimental fused texture-stamp validation |
| `decorlite` | modest decorative reductions, with runtime application required for a valid level measurement |
| `particlefast` | avoid copying inactive particle slots; keeps all particles and gameplay cues |
| `flagfast` | share exact wind calculations across decorative flag segments |
| `rtnames` | identify render-target roles by name, including chapter reloads |
| `barriercull` | pause barrier particles only when the entire barrier is offscreen |
| `tentaclemath`, `tentaclemesh` | cache exact constant powers; defer repeated tentacle mesh generation to rendering |
| `watermesh` | Defer water geometry to drawing and use exact shared geometry and ordered ripple lookup |
| `crystalbudget` | Use six fragments per normal smash during Reflection’s falling cutscene |
| `starfieldpause` | retain backdrop visibility updates but pause invisible star animation |
| `cameraedges` | evaluate camera edges without copying matrices; preserves rotation and zoom |
| `crystalfillers` | Cull offscreen crystal connectors and omit empty updates on render-only children |
| `staticclouds` | Omit empty updates on verified static Summit and Farewell cloud decals |
| `crystalneighbors` | With `crystalfillers`, skip square roots for distant connector pairs during artwork creation |
| `crystalgeometry` | With `crystalfillers`, reuse the connectors' fixed local bounds; camera and world position stay live |
| `spriteangles` | With `spritequeue` or `spritefast`, reuse exact quarter-turn sine/cosine results |
| `stationary` | stop scripted input on the first gameplay buffer, preserving physical controls |
| `vsync` | enable vblank waiting and require the corresponding runtime echo |
| `shaderfast`, `shaderprecision`, `shaderaggressive` | shader compiler options with separate disk-cache keys; aggressive mode has no established City gain |
| `managedtiming`, `manageddetail` | coarse or detailed method timing; alters inlining and costs FPS, so use only for attribution |

So `bloom,lighting,tiled` cuts two effects and tiles the targets. Results append
to `work/autoperf.tsv`, one row per arm, as medians over the in-level windows.

Related scripts:

* Add `vsync` to a harness arm for a display-pacing check. The older
  `vita-vsync-check.sh` does not own all current marker files; use the harness.
* `scripts/vita-perf-config.sh <ip> ship|fast|measure|reset` -- apply a named
  configuration, clearing diagnostics and unselected markers. Transfers are
  verified; exact originals are backed up and restored on a failed apply.
  Add `--dry-run` to prepare and display the files without contacting the device.
* `scripts/vita-capture-frame.sh <ip> [label]` -- pull a rendered frame and judge
  whether it is a plausible image. **Use this for anything touching memory layout
  or shaders**: the harness measures frame rate only, so a change that renders
  faster and wrong scores as a win.

Set `AUTOPERF_SCENE=menu` for an idle title-screen comparison; no replay is
installed in that mode. `AUTOPERF_WINDOWS` sets the minimum number of windows,
`AUTOPERF_SKIP` discards initial settling windows (default two),
`AUTOPERF_CAPTURE=1` captures each valid arm, and `AUTOPERF_OUT` names the TSV.
The harness snapshots and restores `graphics.cfg` plus all its owned markers.
It also preserves `Saves/settings.celeste` byte-for-byte: a `vsync` arm explicitly
enables its VSync value during the run. Removing `no-vsync.txt` alone is not enough
when the player's saved VSync setting is false. The `ship` configuration enables
VSync in this file while preserving every other settings byte.
Each measurement explicitly enables bloom, lighting, backdrops and displacement
at the default 50% light/bloom scales, except effects named as cuts.

Keep **all FTP operations sequential**. Do not run deployment or independent
transfers while a harness is active. If a tool interruption kills the harness,
check whether it restored its snapshot before starting another run. A controller
touch labels a replay or profiled menu run `INPUT`; discard/retry it. A moving death/respawn replay is
a useful soak, but its FPS cannot be compared with a stationary arm.
Movement scripts use elapsed wall time, not a recording of simulation steps.
The same script can take a different route after loading stalls, deaths or a
performance change. Check the room, player and camera histories before comparing
movement averages; matching input files alone does not establish matching scenes.

## Why it can run unattended

Two pieces existed already and one had to be built.

* **Getting into a level with no hands.** `scripts/autoinput/hw-gameplay.txt`
  taps confirm across a wide window, which covers both the fast and slow load
  paths. Verified reaching gameplay repeatedly.
* **Recovering a wedged device.** `reboot` over vitacompanion fixes the case where
  FTP completes a TCP handshake but every transfer returns zero bytes -- `destroy`
  does not. It is a remote reboot, not a power cycle, so nobody has to be awake.
  Observed again during this work: FTP wedged, `reboot` acknowledged, device back
  and serving in **10 seconds**.
* **Surviving the code-write lock stall.** It hits roughly 40% of launches and
  stalls during loading, so the arm produces nothing. Each arm gets one retry;
  without it a six-arm matrix comes back with holes in exactly the arms that were
  unlucky, which reads identically to arms that made the game slower.

## The three ways it lies to you, and the guards

Each of these actually happened while building it. They are the reason the
validity column exists.

**1. It measured the title screen and called it gameplay.** With gameplay
identified as "at least 5 render passes", every arm completed in 105 seconds and
reported a tidy, consistent **20.3 fps** -- none of them had entered a level.
Consistency across arms is not validity.

**2. Tightening that filter discarded the best arms.** With the cut at 10 passes,
the arm that cut four effects reported *no data*, because removing four passes
makes gameplay 10 draws in 5 scenes -- the title screen's exact shape. A
shape-based filter throws away a treatment's data in proportion to how well the
treatment worked, which is the worst failure mode available to an A/B harness.

*Fix:* the driver tags each profile window `LEVEL` when it bound a 320x180
gameplay buffer during it. Only a `Level` allocates those, and no cut can remove
them -- the game cannot draw a level without its gameplay buffer.

**3. It scored arms against the wrong configuration.** A marker write that fails
silently leaves the previous arm's marker in place, and the run then reproduces
the control while being labelled a treatment.

*Fix:* every marker is deleted before each arm, and the parser checks the log's
own echo of the spec against what was requested. The `valid` column reports:

| value | meaning |
|---|---|
| `yes` | the requested arm ran and reached a level |
| `stalled` | the right arm ran but never got into a level -- rerun it |
| `MISMATCH` | **a different configuration was in effect. Not evidence about the arm it is labelled with; never compare it** |
| `nodata` | the log does not say -- the run did not get far enough |

A row labelled `none` whose log shows a cut applied comes back `MISMATCH`. That is
precisely the contamination that invalidated an earlier bloom measurement in this
port.

## Rules that came out of getting this wrong

* **A control arm must differ in exactly one thing.** If the build changed, an
  older run is not a control. Two results here were retracted for this, and the
  `hudbuffer` standalone number is discounted for the same reason.
* **One binary, many markers.** An A/B that needs two builds cannot be run
  unattended, because the arms then differ in build as well as in the thing under
  test. Every knob added for this work is a marker file read at runtime.
* **Check an instrument's magnitude before trusting its trend.** The per-frame
  pixel counter reported "133.93 Mpix/frame (256x screen)" from fourteen passes
  that cannot exceed about 14. It was an accumulator reset on one of two code
  paths. Six earlier instruments in this port measured the wrong thing; this was
  the seventh, and only the impossible magnitude caught it.
* **Make the prediction before the run.** After concluding the frame was fragment
  bound, the follow-up prediction was that cutting fragments *further* would buy
  nothing, because the CPU floor now bound it. `probe4` returned 48.2 fps against
  `probe2`'s 48.1 -- a test that could have failed and did not.

## Reproducing a saved-session failure

`AUTOPERF_DEBUG_SESSION=/path/to/session.xml` supplies a serialized `Session`
root alongside `AUTOPERF_DEBUG_SCENE`. This copies the player's in-level flags,
respawn point, collected entities and audio state into the separate debug slot.
The runtime rejects an area/mode/room mismatch. The harness backs up and restores
`debug-session.xml`; it never selects or overwrites an ordinary save. This is
useful for Old Site, where loading room 10 with fresh checkpoint flags does not
reproduce the continued save's active chase.
