# Performance and Vita lifecycle integration

This pass keeps Balanced graphics, bloom and lighting enabled, with both effect
targets at 50%. It does not change Seeker attack speed, collision behavior,
particles, trails or the anxiety effect.

## General changes

- Idle touchscreen polling uses a cached compiled mouse-button query instead of
  boxing the mouse state and reflecting over it on every frame. A host test of
  10,000 idle `Step` calls allocates zero bytes, against 1,120,000 bytes before.
  This measures the input polling method, not the entire per-frame callback.
- Graphics-menu discovery caches reflection metadata and skips the entity scan
  in an unpaused vanilla level. Pause menus and other scenes still use discovery.
- When GXM profiling is disabled, driver entry, upload, GPU-finish, first-draw,
  end-scene and presentation timing reads are skipped. Locks, buffer renaming,
  uploads and GPU waits are retained. Some counters still run. Full-profile
  comparisons cannot measure this improvement because they restore these clocks.
- Repeated missing `has_conveyors` and `strong_wind` FMOD parameter messages use
  the existing exponential reporting limit. Every FMOD call still executes and
  unrelated failures remain visible.

These changes avoid recurring work. The allocation result alone is not an FPS
measurement, and no isolated FPS gain is attributed to the menu changes.

## Native comparison with profiling disabled

Both runs use the current managed DLL, the same copied debug session and
invincibility, and unchanged graphics configuration. Rendered frames are counted
against elapsed time in the opt-in debug callback. Five initial samples are
excluded. Both captures show the same room, camera and player position; the death
count stays at 188. There are no warm attack samples in this stationary workload.

| Measurement | Previous native build | Updated native build |
|---|---:|---:|
| Median render FPS | 47.40 | 48.35 |
| Middle half of samples | 47.2–47.6 | 47.9–49.0 |
| Warm one-second samples | 61 | 60 |

This single matched comparison shows about a 2% increase in the stationary
Temple workload. It measures the native changes together, including the new
lifecycle polling. It does not isolate the touch/menu changes, prove a recurring
dash fix, or establish 60 fps in Temple. Bloom, lighting, particles, trails and
distortion are retained.

Evidence: `run-20260923-125917-native-before-stationary`,
`run-20260923-130330-native-final-stationary`, and `native-comparison.json` under
`work/general-20260923/`. The previous native executable was restored from the
fresh pre-pass deployment backup for its control. The updated executable was
then reinstalled and verified.

## Seeker investigation

The copied player session is Temple A, room `e-04`. The close-range diagnostic
respawn is `(4940,1272)`, on the platform left of the Seeker. Normal save slots
are never selected by the test; the session is deserialized into debug slot 4.

Celeste deliberately approaches `Engine.TimeRate = 0.5` when an attacking Seeker
is close to the player. The diagnostic logs confirm that state during attacks.
It is separate from rendering FPS.

The first close-range test repeatedly killed the stationary player. Its median
was 38.35 fps across 38 driver-profile windows, with 12.424 ms update and
13.856 ms draw. This includes repeated death/respawn work and is not a clean
measurement of dash effects alone.

A separate detailed trace attributed about 21 microseconds per rendered frame
to `Seeker.AttackUpdate`, 8 to `CreateTrail`, 34 to
`TrailManager.BeforeRender`, and 162 to CPU submission in `Distort.Render`.
These are warm median inclusive timings, averaged over the test's frames.
They do not measure the distortion shader's GPU execution. The trace does not
justify deleting trails or changing the intended slow motion.

Additional debug-only instrumentation can keep the player invincible for an
attack soak, log rendered frames against wall time with GXM profiling disabled,
and attribute room loading, death effects, Temple eyes and Theo updates.
Invincibility requires a debug-scene request and a verified debug save; the
hardware harness refuses to combine it with a save/exit test.

The first invincible run (`run-20260923-125426-seeker-survival-detail`) reached
44.75 fps with detailed profiling, but the Seeker attacked only once before
settling against the stationary player. It is excluded as a repeated-dash
measurement. Its stationary state is useful for the native-build comparison.
The trace attributed roughly 0.94 ms per rendered frame to the 32 Temple eyes,
0.76 ms to Theo, and 1.5 ms to player updates; these retain the original behavior.

## System integration

SDL's bundled Vita backend does not forward AppMgr resume events. The native
bridge checks AppMgr once per SDL event-poll cycle and dispatches a managed
resume handler on the game thread before the next simulation update. Existing
SDL events are retained. The bounded event drain coalesces duplicate resumes
and disables itself if AppMgr polling fails.

After resume, a vanilla gameplay level opens its ordinary pause menu. Existing
pause menus remain intact. A temporary death/transition lock can defer pausing
for up to 120 rendered frames; changing scenes cancels the request.

The real-game automated test opened the game's LiveArea page, observed its log
stop while suspended, and resumed the same process through VitaCompanion. The
AppMgr resume event arrived, the pause menu opened, and player position and death
count remained unchanged. This is an API-driven background/resume test, not a
manual PS-button/peel-close test.

The managed FNA `Exiting` event now asks Celeste's own `UserIO.SaveHandler` to
finish saving the selected slot and settings. The coordinator runs only on the
game thread, completes an existing save first, respects `SaveQuitDisabled`, and
rejects loading/unknown scenes. It pumps only the game's save coroutine and uses
a three-second deadline. That deadline cannot preempt an individual long
serialization call.

The hardware cooperative-exit test passed with profiling disabled. It called the
ordinary game `Exit` method in the copied City session; the save completed,
managed `Main` returned 0 and the native shutdown finished with status 0.
Readback confirmed a valid debug save containing City room `2`. Normal save
slots, settings and graphics configuration stayed byte-identical. Evidence:
`run-20260923-125232-city-cooperative-exit`. Warm stationary samples in this
City control stayed around 59.9–60 fps.

**LiveArea close is not yet a verified save trigger.** The native probe observed
no event before suspension, and VitaCompanion's forced destroy did not deliver
the registered termination callback. A suspended app can be killed without
raising FNA `Exiting`. Use the game's Save & Quit before closing from LiveArea;
the cooperative-exit hook does not establish a guarantee for forced termination.

## Validation and evidence

Host tests cover idle touch allocations and gestures, graphics-menu discovery,
real driver lock/upload/wait code with profiling on and off, concurrent FMOD
error limiting, save completion/failure/timeout and slot selection, resume
pausing and scene changes, and debug-session isolation. Native lifecycle and
FMOD tests run with address and undefined-behavior sanitizers. Reflection shape
validation against the supplied game and FNA assemblies passes without saving.

Builds and exact executable/managed readback are recorded under
`work/general-20260923/`. The `candidate-performance` archive is the earlier
control; `candidate-final` contains the current lifecycle implementation and
diagnostics. Tests remove their temporary markers and compare normal save slots,
settings and graphics configuration byte-for-byte. They never restore old saves
over player progress.

The final normal launch passed with all diagnostic markers absent. Its title
screen capture was visually checked. Installed executable and managed DLL match
`candidate-final` byte-for-byte; both normal saves, settings and graphics remain
unchanged. VitaCompanion acknowledged `nosleep off`, and the game is left at the
title screen for playtesting. Evidence: `final-check-20260923-130628`.

Final SHA256 values:

- `eboot.bin`: `df4b8ef04ba56057d2341480aeb736773ff4701bee559b513c246e24bacfd212`
- `CelesteVitaContent.dll`: `5c068b525861dbeb3d5dd35a686f92ae55721943dc5519803bc3b570e687dbb1`
