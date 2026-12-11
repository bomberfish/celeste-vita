# Original-bank audio validation, September 28

The opt-in Venezia runtime plays the original Vorbis banks without an audio
transcode. Setup validates and copies those banks; texture preparation remains.
The reusable packet decoder, FSB reader, PCM cache and Vita transport are
independent of the Celeste/FMOD integration. Build and setup instructions are in
[the integration guide](venezia-integration.md).

The normal `CELE00001` installation still uses its converted banks. Testing uses
`VNZG00001` and debug save 4, with protected saves, settings and production files
verified after recovery. Native decoder and in-game full console sleep/wake
both pass. Nothing below establishes an FPS increase or analog sound quality.

The latest playable candidate is installed in `VNZG00001`, whose existing bubble
is named **Celeste decoder probe**. Its packaged VPK is named
`celeste-original-audio-beta.vpk` and carries the title **Celeste original audio**.
This private beta uses the assets already on the development Vita and shares
normal saves; the VPK is not a clean-install distribution.

## Accepted checks

Evidence paths below are under `work/venezia-integration-20260927/`.

| Check | Evidence | Result and scope |
|---|---|---|
| Full host decoder corpus | `full-corpus-20260928-012547` | All 4,969 samples, 1,146,684,916 frames. Scalar and fragmented SIMD/arena model agree exactly; independent libvorbis differs by at most two PCM16 steps. Sanitizers pass. |
| Full host FSB seek corpus | `full-seeks-20260928-061247` | All 4,969 samples and 22,366 usable seek anchors match accepted scalar PCM. Includes complete reads, 64 random seeks per sample, varied output windows, high offsets and read failures under ASan/UBSan. |
| Complete native decoder corpus | `native-corpus-20260928-060310` | All 4,969 samples in six banks match complete scalar PCM hashes on the packaged 222 MHz provider: 1,146,684,916 frames, 80,027 jobs, 2,744 seconds. Recovery and restoration pass. Sequential streams; no mixer or capacity claim. |
| Packaged native foreground | `packaged-lifecycle-20260928-065037` | Exact PCM across 29 jobs, clean observer/lease release and verified restoration. |
| Packaged native LiveArea | `packaged-lifecycle-20260928-065212` | Same process and active decoder context survive 7.740317 seconds suspended. All 29 jobs and complete PCM pass; recovery/restoration pass. |
| Corrected native foreground | `packaged-lifecycle-20260928-122819` | Matching foreground for the corrected Suspend helper; 29 jobs, exact full PCM and verified recovery/restoration. |
| Native full console sleep | `packaged-lifecycle-20260928-123031` | Same PID and active decoder survive sleep, 29 jobs and all 438,400 PCM bytes match. Power callbacks, observer/lease release and restoration pass. Collected after the host deadline; original timeout retained as described below. |
| Full setup and migration | `setup-full-20260928-004953` | 1,219 source files, 2,486 outputs; complete hash comparisons, interrupted-copy recovery, texture reuse and source/sentinel preservation pass. An unusable converter checks that it is never loaded. |
| Ten-minute Temple combat | `game-integrated-audio-20260928-002931` | 95 deaths, 2,388 balanced decoder lifetimes, zero fallback/errors. The complete final thirty-second digital recording passes. |
| Repeated chapter route | `game-integrated-audio-20260928-051724` | Fifteen loads through City, Old Site, Resort, Temple, Reflection, Summit and Farewell. All 270 decoder lifetimes close. Final audio, save/exit and restoration pass; all fifteen captures reviewed. Farewell is in dialogue on this route. |
| Temple foreground control | `game-integrated-audio-20260928-053038` | Seeker combat, ten deaths, complete digital comparison and clean recovery. |
| Temple LiveArea | `game-integrated-audio-20260928-053627` | Same process resumes after 10.87 seconds suspended. Ten deaths, complete post-resume digital comparison, observer release and restoration pass. This is not full console sleep. |
| Corrected game foreground | `game-integrated-audio-20260928-124934` | Matching foreground for the corrected sleep candidate. Ten deaths, Seeker attacks, 279 balanced decoder lifetimes, full digital comparison, reviewed frame and verified restoration. |
| In-game full console sleep | `game-integrated-audio-20260928-125519` | Same PID `0019257b` resumes with power flags `0xe51080`. Ten deaths across the run, 288 balanced decoder lifetimes, zero decoder failures/fallback reads, complete post-wake digital comparison and reviewed gameplay frame. Save/exit, observer release, recovery and restoration pass. |
| First-line dialogue | `game-integrated-audio-20260928-054241` | Madeline and Granny samples are loaded before their first lines; both produce voice output. Complete digital comparison and restoration pass. |
| Active Farewell entrance | `game-integrated-audio-20260928-055652` | Fourteen observed death increments, fifteen positions and 152 balanced decoder lifetimes. Complete digital comparison passes. Final capture shows ordinary gameplay outside the lookout/cutscene; this is not full-room traversal. |
| Ordinary playable relaunch | `game-playable-20260928-065426` | Two City launches without an intervening reboot; first loads the provider, second reuses it with a new lease. All 27 decoder lifetimes close, save/exit passes, both captures reviewed, recovery/restoration pass. No private audio recorder or lifecycle helper is linked. |

The accepted game recordings compare the complete thirty-second mixer output
with continuous digital output, with at most one PCM16 step of difference and
no repeated output blocks. They cover those intervals and workloads.
The game sleep recording starts after resume; it does not measure the first
instant of resumed audio. This establishes one full sleep/wake cycle in Temple,
alongside the separate native active-context check, not repeated cycles in every
scene. The kernel clock excludes time asleep, so its event timestamps are not
reported as wall-clock sleep duration.

The complete native corpus follows an eight-sample smoke check and uses a fresh
worker lease. All sample hashes and frame/job accounting pass; verified reboot,
fixture removal and protected-file restoration also pass. Packaged native
foreground/LiveArea controls and ordinary playable relaunch are complete.

Deployment `playable-deployment-20260928-065943` retains a rollback copy and
verifies every installed payload by readback, followed by protected-file checks.
The package contains those same tested binaries; its SHA-256 is
`8cd85529362b69648a56c20289af2c058283001930854f33839c10df2b2ecf2d`.
`final-playable-check-20260928-070248` confirms no test controls or native fixture
directories remain, the helper executable is restored, and installed/package
metadata both retain `ATTRIBUTE2=12`. Subsequent sleep validation temporarily
installs a private capture executable, then restores the ordinary playable
payloads. Sleep is inhibited after restoration.

Final post-sleep inventory `final-sleep-check-20260928-131336` verifies those
playable payloads again by readback, the package hash, `ATTRIBUTE2=12`, absence
of test controls/native fixtures, restored native helper and protected-file
hashes. No game has been launched after this restoration. No controller remains
active, and the separate beta is ready for manual launch.

## Memory fixes in the current candidate

Renderer slab entries can be reused after freeing. Textures also reuse spare
CDRAM slab space before applying the render-target reserve. With targets in
CDRAM, cold sampled textures may use up to 8 MiB of contiguous memory; every new
reservation leaves at least 16 MiB of that pool free. Bloom, lighting and texture
detail are unchanged.

On the matched fifteen-load route, renderer main-RAM allocation falls from
71,800 to 63,608 KiB. The lowest periodic free-main-RAM reading rises from 1 to
8 MiB. These are sampled readings, not continuous peak measurements. Diagnostic
recordings use 12 MiB of cached contiguous memory; ordinary builds omit them.
The managed heap remains 144 MiB. A 128 MiB trial failed Summit loading and was
rejected.

A separate Mono tracking fix prevents a concurrent allocation from reusing a
table entry reserved by an allocation still in progress. Deterministic host
interleavings reproduce the previous failure and pass with the fix, including
failure of the first caller. Earlier hardware faults remain unattributed.

The current frozen candidates are `candidate-texture-phycont` (capture),
`candidate-texture-sleep` (corrected lifecycle helper) and
`candidate-texture-playable` (ordinary game). All use the same pinned provider
and shim at MeP 222 MHz. The older `candidate-texture-lifecycle` remains frozen
for its original foreground/LiveArea evidence and is superseded for full sleep.
`texture-package-proof.json` verifies that playable and production packages omit
the private audio recording and remote-stop helpers. Production remains opt-in.

## Excluded results and remaining work

The three attempted sleep runs (`packaged-lifecycle-20260928-114956`, `115925`,
`121120`) used the wrong power API: `scePowerRequestStandby()` shuts the Vita
down; `scePowerRequestSuspend()` requests sleep. The user's observation that
a two-second Power hold starts it again exposed this harness error, and
VitaShell's shutdown/suspend implementation confirms it. These failed runs do
not demonstrate a decoder or system sleep defect. Their raw records remain;
all were recovered/restored and protected-file checks passed.

Both native and game helpers are corrected. The host mock rejects a shutdown
call, and controllers require an executable-bound audit of the linked power
API. The new private game candidate is `candidate-texture-sleep`; the
ordinary playable installation is unchanged between tests. The earlier
`candidate-texture-suspend` required an intermediate RESUMING callback that
the real native sleep trace did not deliver. Checks now require final RESUME
plus SUSPEND or RESUMING. Details are in
`work/venezia-integration-20260927/SLEEP-API-CORRECTION.md`.

The accepted native sleep record resumed in PID `000f29db` with power flags
`0xe51080`. The original ten-minute host watcher timed out before the user woke
and unlocked the console. Its failed verdict remains in
`packaged-lifecycle-20260928-123031/late-collection/controller-result.json`.
Resumed collection verified the installed executable/modules/configuration,
archived READY prefix, host release token, exact full PCM and protected files
before recovery/restoration. This accepts the completed device evidence; it
does not recast the original watcher as successful. Native sleep waits now
allow thirty minutes, and the game sleep controller allows forty-five minutes
including loading and post-resume observation.

Farewell run `054818` remains failed: its script entered the lookout, and its
controller initially missed deaths while the player was absent. The corrected
script uses the dedicated Dash button and counts those death headers. The
accepted retry above replaces neither its evidence nor its failed verdict.

Native active-context and actual-game sleep/wake now pass, with matching
foreground controls. The ordinary playable beta is ready for broader manual
playthroughs; the normal installation remains on converted banks. New sleep
tests still require a person ready to press Power. Foreground, LiveArea and
host callback tests do not substitute for that hardware observation. See
`work/venezia-integration-20260927/SLEEP-READY.md` for the guarded procedure.
