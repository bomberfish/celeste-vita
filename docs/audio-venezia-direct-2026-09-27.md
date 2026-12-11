# Original compressed FMOD decoder experiment

The isolated game decodes original FMOD Vorbis audio through Venezia while
FMOD retains compressed sample storage. The selected audio configuration passes
Temple and Reflection combat, a six-stop chapter route, a ten-minute Temple
session, an observed LiveArea pause/resume cycle, and sixteen injected
250 ms storage pauses. Complete thirty-second master recordings reach the digital
audio port continuously within one PCM16 step. Settled Temple music also matches
independent desktop FMOD. Full console sleep remains untested. Two normal native
controls reported unsuccessful exit saves; diagnostic and normal repeats passed,
but their cause remains unexplained. This is not a deployed game audio backend or a measured
frame-rate gain over the playable converted-bank build.

The installed game, converted banks and protected player files are unchanged.
All evidence below is under `work/venezia-vorbis-20260925`.

The validated cache implementation is also available as the optional
`vnz_vorbis_pcm_cache` target in `src/venezia-vorbis`. It retains the tested
implementation with a public include name and C++ linkage guards. The five
existing asset-free cache tests pass through that target under ASan/UBSan;
standalone host/Vita builds and a C++ consumer pass. This extraction leaves
the frozen game candidate unchanged. See `pcm-cache-export` and the library's
`BUILD.md` for evidence and the caller-owned storage/lifetime contract.

Earlier active Temple experiments failed continuous delivery. Earlier
background refill produces 30 seconds of music in 31.530 seconds; a 1 ms
handoff after short startup fills takes 31.832 seconds. Both complete decoder
lifetimes, recovery, private cleanup and protected-file verification. Neither
is a selected playback configuration. Their respective six-second master
captures repeat 28 and 54 returned output blocks. The elapsed-time combat
inputs are not deterministic, so these are diagnostic observations.

A bounded queue audit now records producer jobs and mixer waits in RAM, then
dumps them after joining the producer. It separates waits behind another
source from the source's own work. Its concurrency/overflow checks pass
ASan/UBSan and TSan; a complete host trace and independent interval example
validate the analyzer. Temple's completed capture records 21.725 seconds of
producer work on thirteen long-source metadata groups, versus 5.396 seconds
on shorter sounds. Twelve long sources are music layers. Metadata alone is
not a safe identity for caching; these are diagnostic groupings.

A separate PCM-prefix cache prototype passes all 194 cold/warm/seek fixtures
against scalar PCM under ASan/UBSan. It compares the entire compressed payload
and requires the same immutable setup identity and source format. References
pin entries; only contiguous decoded prefixes become visible. The proposed
game configuration uses sixteen 128 KiB prefixes with 64 KiB encoded keys,
bounded to 3,219,456 bytes of static storage. Of 140 eligible fixtures, 100
need no decoder jobs on warm replay. Twelve concurrent warm queue clients also
need no decoder, and the existing 96-lifetime queue checks pass both sanitizers.
This is a local correctness result, not a device performance or memory pass.
The frozen candidate is `game-codec-pcm-cache-source`. Its isolated native/MeP
combat study `codec-pcm-cache-action-temple-20260927-114430` has completed,
recovered and verified all protected files. MeP closes all 290 decoder lifetimes
without fallback, but still repeats 43 output blocks and accumulates 1.494
seconds of delivery delay. The cache serves 5,765,440 bytes across the run and
leaves no references or read failures. It is not accepted for production.

The next candidate packs variable-sized entries into the same 3,219,456 bytes,
with 128 metadata slots. It reserves each complete encoded key and the smaller
of the clip length and 128 KiB PCM. Pinned entries never move; fragmentation can
only evict unpinned entries or cause a normal cache miss. It retains exact-content
matching and leaves decoding, scheduling, clocks and banks unchanged.
All 194 cold/warm/seek fixtures and the twelve concurrent queue cases pass.
Additional identity and 20,000-operation fragmentation checks pass ASan/UBSan.
The residency control retains 48 distinct 64 KiB sounds without new decoding on
warm replay, under ASan/UBSan and TSan; the old layout reopens all 48 on replay.
Evidence: `pcm-packed-validation`, `prefetch-pcm-packed-host` and
`packed-residency-host`. Hardware study
`codec-pcm-packed-action-temple-20260927-122717` completed and recovered with all
seven protected files verified. MeP serves 16,447,616 cached bytes, matching
224/277 acquisitions with 34 inserts, zero full/read failures and zero remaining
references. All 279 source lifetimes close without native fallback. Thirty
seconds of music spans 29.994774 seconds; drift range is 35.188 ms and final
drift is 0.107 ms. This removes accumulated delay in this run, but the six-second
digital output still repeats five blocks and fails the continuous-output test.
The preceding fixed-slot run repeated 43 blocks. These combat runs are not
deterministic gameplay, and this is not production acceptance or an FPS claim.

The packed-cache queue audit records 321 cached fills taking 46.454 ms total,
yet startup/seek waits still spend 952.656 ms behind other sources' jobs.
The next local candidate lets a complete, pinned PCM clip bypass the producer
for reads, seeks and close. A separate cache semaphore protects publication and
lookup; media jobs never hold it. Partial prefixes and misses retain queued
decoding. The memory budget, decoder, clocks and banks stay fixed.
All 194 PCM fixtures and fifteen host queue/ownership cases pass. A controlled
test holds a foreign decode indefinitely: cached playback finishes before the
hold is released under ASan/UBSan and TSan, while the queued control blocks.
Evidence: `pcm-resident-validation`, `prefetch-resident-host` and
`resident-bypass-host`. Hardware study
`codec-resident-action-temple-20260927-124435` completed and recovered, with all
seven protected files verified and private cleanup complete. It closes 312
source lifetimes, including 185 direct-cache lifetimes serving 7,621,698 bytes,
without fallback or decoder failure. It still fails delivery: eight returned
blocks repeat, the continuous-master comparison has RMS 350.392 PCM16, and
thirty seconds of music spans 30.762756 seconds (final drift 768.089 ms).

The queue audit shows startup/seek waits fall to 58, but they still spend
1.029 seconds behind foreign jobs. Partial clips remain queued, including
34752-frame stereo sounds just beyond the 128 KiB prefix limit. This run also
has sixteen producer jobs above 50 ms, versus none in the packed-cache capture;
the source-I/O timer reaches 241.136 ms. Those storage tails distinguish the
runs and prevent attributing the aggregate regression solely to direct caching.
`output-waits.json` relates every repeated block to its preceding queue and
callback intervals without changing PCM alignment. This remains a failed
candidate, with no production migration or FPS claim.

An isolated follow-up changes only the output buffer count from four to eight
512-frame buffers at 24 kHz, verified through public FMOD getters. Nominal
capacity increases by 85.333 ms. Decoder, cache, producer, provider, banks and
clocks remain fixed. Continuity and the actual output delay must be measured;
the standalone eight-buffer result does not establish a game pass.
The matching game study `codec-resident-buffer8-action-temple-20260927-125853`
now passes the active capture: MeP closes all 282 source lifetimes, observes ten
deaths and Seeker attacks, and has no fallback. No buffers repeat or change in
750 output calls. The entire six-second master matches continuous returned PCM
with RMS 0.270 and maximum difference one PCM16 step. The thirty-second music
callback span is 29.995532 seconds, final drift 0.865 ms, range 55.348 ms.
Both runs recover and verify all seven protected files; screenshots and private
cleanup are complete. Controller 22870 completed and was reaped.

This run also has shorter source reads (maximum 16.954 ms), so it does not prove
tolerance of the preceding run's 241 ms storage tails. Callback-to-containing-
output-return lead has median 76.559 ms, versus 34.994 ms in the earlier clean
stationary four-buffer run. This measures digital output lead, excludes game
input handling, and is quantized by a 10.667 ms output block. It is not analog
or end-to-end input latency. The candidate needs longer continuous-output and
broader gameplay checks before production migration.

The full-length follow-up `codec-resident-long-action-temple-20260927-131401`
passes thirty seconds of master PCM against thirty-two seconds of returned
output using one global alignment. MeP closes all 294 source lifetimes, with
170 complete-cache lifetimes serving 7,570,532 bytes, ten deaths and Seeker
attacks, no fallback and no decoder failures. None of the 3,000 output blocks
repeat. Correlation is 0.999999995626, RMS difference 0.270657 PCM16 and maximum
difference one step. Music spans 29.995364 seconds, with 0.697333 ms final drift
and a 37.680667 ms range. Digital output lead has median 76.518 ms and minimum
40.889 ms. Both runs recover, clean their private files and verify all seven
protected hashes. Screenshots were inspected. The native original-bank control
still fails delivery; it is not an acceptance baseline for replacement audio.

This candidate only extends the diagnostic captures and waits for both to finish
before writing them. It retains returned PCM and one 32 KiB entry scratch buffer,
using 9,355,264 diagnostic bytes. Concurrent capture, both completion orders,
restart, tails and invalid configuration pass host sanitizers. The analyzers
preserve exact earlier clean/failed comparisons without retaining entry PCM;
entry-change flags cannot be independently verified in these longer recordings.
Decoder, cache, queue, provider, banks, clocks and eight-buffer settings are fixed.

Its longest captured source read is 20.838 ms, so the prior 241 ms storage tails
remain untested. A test-only candidate injects sixteen bounded 250 ms pauses,
one per ten cloned reads during capture. This simulates blocked byte delivery;
it does not emulate all storage or scheduler behavior. Its first build failed
when the host ran out of disk space, before any device deployment. The failure
logs are preserved; an explicit resume rebuilds all intermediates and freezes
only after successful compilation. Production audio remains unchanged.

The bounded stress study `codec-io-stress-action-temple-20260927-133217`
**fails audio delivery**. All sixteen 250 ms pauses occur across 160 cloned reads;
MeP closes all 280 source lifetimes, with 166 direct-cache lifetimes and no
fallback or decoder error. Nevertheless, 41 returned blocks repeat, and the
thirty-second music span is 30.422569 seconds: final drift 427.902 ms, range
467.094 ms. The globally aligned master comparison also fails. Both runs
recover, clean their private files and verify all seven protected hashes;
screenshots were inspected. This confirms the earlier clean run did not settle
storage-stall tolerance.

Its queue audit records 317 steady waits totaling 4.172 seconds, versus 51
startup/seek waits totaling 0.814 seconds. A partially cached 50,112-frame stereo
sound waits 245.612 ms behind another source's job. Long music sources also run
out of queued PCM, with a 229.021 ms wait on their own work. Timing neighborhoods
are saved in `output-waits.json`; they do not alter the waveform comparison.
A three-window candidate now passes sixteen host cases under ASan/UBSan and
TSan, including 96 lifetimes, concurrent seeks/close, priority, cached playback,
and a patterned 24,000-frame read while a foreign job is held. The two-window
control blocks on that held job. The new queue adds at most 2 MiB plus 256 bytes
of descriptors at 32 streams. Its device build retains the same injected pauses,
4 KiB startup fill, cache, decoder, clocks and audio output buffers. This is a
test candidate, not a production fix or a device timing result.

The first three-window MeP attempt `game-codec-action-three-window-20260927-135256`
encountered a test-runner error after clean game exit. An inherited release
assertion still expected the previous `refill_fraction=1/1`; the candidate
correctly reported `2/1`. Correcting only that expectation makes every archived
release check pass. Recovery, cleanup and all seven protected hashes verify,
and all 285 lifetimes close without fallback. The original failed result is
preserved. Because that assertion preceded the recording downloads and cleanup
removed the remote captures, this attempt has **no audio-continuity verdict**.
Its raw queue diagnostic does show steady waits totaling 83.369 ms under all
sixteen pauses, versus 4.172 seconds in the previous two-window stress. Startup/
seek waits still total 865.496 ms, including a 244.719 ms wait behind foreign
work. These are timing diagnostics, not an accepted audible result. The unchanged
binary is repeating with the corrected runner and its existing matching native
control in `codec-three-window-recheck-temple-20260927-140144`.

The corrected repeat retrieves the full recording and **fails delivery**.
MeP `game-codec-action-three-window-20260927-140144` closes all 284 lifetimes,
recovers, cleans up and verifies every protected file. Its fifteen 250 ms pauses
across 159 reads satisfy the bounded challenge. Eighty output blocks repeat;
master RMS is 3318.504 PCM16, music spans 30.848397 seconds and final drift is
853.730 ms. Steady waits total just 80.207 ms, but startup/seek waits take 1.392
seconds, including 1.329 seconds behind foreign work. The longest waits involve
already-cached prefixes of 109760-, 34752- and 50112-frame stereo sounds. Movement
and the number of injected pauses differ between attempts, so these figures
are not a controlled aggregate speed comparison. The queue evidence supports
the next warm-start experiment; the deeper queue is not an accepted audio fix.
All queue, callback and output-wait analyses are saved beside the recordings.

A separate local warm-start candidate addresses the partially cached sounds.
It pins an existing nonempty prefix without allocating or evicting on a miss,
and copies the first ready window into the source queue when playback starts
or seeks. Remaining work stays on the producer; complete clips retain direct
playback. Published PCM is immutable, and a cache lock protects publication and
views. Queue capacity, prefix limit and the total cache storage remain fixed.
All sixteen queue cases pass both sanitizers. Nine additional checks cover
identity, fragmentation, empty/missing prefixes, published bounds, append,
complete-only semantics, and warm reads/seeks during a held foreign job. The
candidate returns the exact requested PCM before releasing the job; the queued
control blocks. All 194 original-bank fixtures also pass ASan/UBSan against
scalar PCM, including every byte returned by the new ready-prefix lookup.
Evidence: `prefetch-ready-prefix-host`, `ready-prefix-proof` and
`pcm-ready-prefix-validation`. The follow-up built and froze as `game-codec-ready-prefix-source` (SELF
`f83effc34e7d560765817b8da15178bbd1b2ea4b8e24d1e038a6f54aefb80048`).
Its generated release checks also pass six checks against archived logs; this
prevents the stale refill assertion from recurring.

The private Temple stress study `codec-ready-prefix-action-temple-20260927-141412`
passes the complete output audit. All sixteen 250 ms pauses occur across 161
stress reads, and all 284 decoder lifetimes close without fallback or failure.
There are 79 warm starts, copying 5,115,904 cached bytes into initial windows.
All 3,000 returned output blocks are continuous. The entire thirty-second
master matches one global alignment with correlation 0.999999995610,
RMS difference 0.271003 PCM16 and maximum difference one step. Music spans
29.995215 seconds, with 0.548333 ms final drift and a 32.402333 ms drift range.
Captured source reads reach 260.650 ms; captured decoder callbacks peak at
63.958 ms. Startup/seek waits total 75.044 ms, and steady waits total 60.468 ms.
Digital callback-to-containing-output-return lead is 46.067 ms minimum,
76.579 ms median and 78.491 ms maximum. This is neither input nor analog latency;
the output block quantizes it by 10.667 ms. Both runs recover, clean private
files and verify all seven protected hashes. Their screenshots were inspected.

`game-codec-ready-normal-source` removes only the test reader's injected delays
and stress counters (SELF
`94e649da33c5b4cea94f85d3f0078f56c689565dc48469aae347e3be93283f48`).
Warm prefixes, three-window queues, cache capacity, decoder, provider, clocks,
banks and eight DSP buffers are unchanged. All 838 frozen manifest hashes and
eight release-gate cases pass, including rejection of any remaining stress
marker.

Normal Temple study `codec-ready-normal-action-temple-20260927-143133` also
passes. The MeP run closes all 277 source lifetimes with no fallback/failure,
ten deaths, 78 warm starts and 166 complete-resident lifetimes. Its full master
matches continuous output with zero repeated blocks, RMS 0.270805 PCM16 and
maximum one step. Final music drift is 0.885333 ms, with a 21.911 ms range.
Captured read callbacks peak at 59.639 ms and source reads at 47.896 ms. Digital
output lead has median 76.591 ms. The C heap peaks at 20,439 of 24,576 KiB;
sampled OS free USER_RW and CDRAM minima are 11,264 and 7,168 KiB. These OS
figures exclude unused capacity inside reserved allocators. Both runs recover,
restore private files and verify all seven protected hashes; screenshots were
inspected.

Normal Reflection study `codec-ready-normal-action-reflection-20260927-144352`
passes both the native and MeP digital audits. The replacement completes eight
deaths with boss beams and projectiles, closes 173 lifetimes without fallback
or failure, and records 66 warm starts and 75 complete-resident lifetimes.
All 3,000 output calls are free of repeated blocks. The entire master matches
within one PCM16 step (RMS 0.284609, correlation 0.999999997448). Final music
drift is -0.225667 ms, with a 65.547 ms range; digital output lead has median
80.773 ms. Captured callbacks peak at 32.417 ms, source reads at 10.624 ms.
The C heap peaks at 15,261 KiB; sampled OS free minima are 6,144 KiB USER_RW
and 8,192 KiB CDRAM. Recovery, private restoration, seven protected hashes and
screenshot inspection pass for both runs.

The same frozen candidate is now checking chapter unloads through City, Temple,
Reflection, Summit, Farewell and a final City revisit. The installed game
remains unchanged; these combat passes do not establish broader chapter,
long-loop or full power-lifecycle acceptance.
The first route attempt (`codec-ready-normal-layered-20260927-145510`) hit the
known startup code-write lock stall in native mode before reaching a scene.
It remains a failed, excluded startup attempt with no audio verdict. Recovery,
private cleanup and all seven protected hashes pass; an unchanged repeat uses
fresh evidence.

The unchanged repeat `codec-ready-normal-layered-20260927-145829` passes all six
stops in both modes. Every screenshot was inspected; Farewell is in its opening
dialogue, so this is chapter-load coverage rather than active Farewell gameplay.
The MeP run closes all 112 source lifetimes with no fallback/failure, three warm
starts and 49 complete-resident lifetimes. Its final thirty-second City master
matches continuous returned output with zero repeats, maximum one PCM16 step
and RMS 0.271436. Music ends with 0.790333 ms drift and a 5.532667 ms drift range;
there are no queue waits during the capture. Captured decoder reads peak at
0.508 ms, source reads at 7.491 ms. The C heap peaks at 18,009 KiB, while OS free
USER_RW reaches 3,072 KiB and CDRAM 8,192 KiB. Both runs recover, restore private
files and verify the seven protected hashes.

Two ten-minute Temple attempts (`codec-ready-normal-long-temple-20260927-151511`
and `152015`) both hit the existing startup code-write lock in native mode before
gameplay. Each recovered, cleaned private files and verified all seven protected
hashes; neither supplies a long-session audio verdict. The repeated stall is
being traced before another attempt. A separate isolated LiveArea hook has built
and passed host checks, with the previously tested process observer; its game
matrix remains gated on completing the longer normal study. The original game,
saves and converted banks remain unchanged.

The desktop silent-voice experiment confirms that `vol0virtualvol` defaults
to zero. Enabling `VOL0_BECOMES_VIRTUAL` alone, or with an explicit one-part-
per-million threshold, preserves all 1,540,096 reference frames byte-for-byte.
This initial study does not establish less decoding: original banks bypass
the virtual-file counters it recorded. A follow-up instruments actual original-
file reads and periodically records total/real FMOD voices, alongside the same
complete PCM comparison (`temple-silent-threshold-work-host`). No virtualization
setting has been changed on the device. The corrected counters show identical
work in all three cases: 12,274 reads / 25,417,544 bytes and twelve real voices.
Nine channel audibility values are zero. A timed mixer and a capture-free
control both reproduce the lack of virtualization, ruling out those host-test
conditions. A four-software-voice diagnostic reduces reads but changes the
audio and is rejected.

The missing condition is channel priority. Every Temple music channel reports
priority zero; the desktop Core implementation explicitly excludes priority
zero from volume-zero virtualization. Studio already enables the volume-zero
initialization flag internally. Overriding the top-level event to priority one
only virtualizes two channels, leaving nested events protected. Normalizing
all twelve channel priorities to one leaves three real voices, reduces reads
to 4,931 / 10,379,080 bytes, and preserves all 1,540,096 reference frames exactly.
Evidence: `temple-voice-detail-priority-host`, `temple-music-priority-host`, and
`temple-channel-priority-host`. These are desktop results, not a Vita speedup.

A scoped implementation walks only `bus:/music`, keeps no handles between
polls, changes only priority zero, and bounds both groups and channels to 256.
Scope, graph replacement, stale handles, cycles and limits pass ASan/UBSan.
Its stationary recording also matches exactly; changing-layer comparisons
fail in `temple-bus-priority-host-v3` (RMS 2170.05 PCM16). Subsequent position
studies show virtual sources advance on elapsed time while the NRT mixer runs
faster, so that failure does not establish equivalent drift during real playback.
Timed NOSOUND observations show a smaller 912–2832-source-frame spread, versus
0–1024 in the control, but querying channels across a mixer block is not atomic.
Neither result validates transitions; the device build remains blocked.
Evidence: `temple-bus-priority-positions-host` and
`temple-bus-priority-realtime-positions-host`. Earlier preparation failures
are retained: the first lacked a standard header, and v2 identified the normal
`STUDIO_NOT_LOADED` response before Studio creates its bus group. The helper
now treats that response as temporary absence. No device priority change yet.

The subsequent timed test rules out this policy for now. It pins the Core
random seed, keeps whispers audible across six transitions, and repeats control
and priority runs twice. Holding the DSP lock keeps the group clock fixed, but
`GetPosition` still has occasional one-block differences, including in controls.
Independent fits of the recorded PCM resolve that ambiguity: both controls keep
the same layer relationships, while priority runs acquire new offsets after
virtualization. Darkreverse is 1,408 / 1,168 source frames late; after the final
transition, freedomreverse adds 3,232 / 3,296 frames (67.33 / 68.67 ms) to its
control offset. The final three-stem fit residuals are 1.30 / 1.11 PCM16.
These short fits diagnose the timing failure; they do not accept complete output.
Evidence: `temple-priority-clock-host-v2/pcm-fit-repeated.json`. The priority
builder remains blocked, and the installed game has never received this policy.

The earlier individual-room check was blocked on Temple music timing.
Native `game-codec-filepath-20260927-074522` and MeP `074928` complete lifetime
checks, recovery and private cleanup, but the recording comparison fails
(correlation 0.848736, RMS difference 842.8 PCM16 steps). Thirty seconds of
PCM takes 48.32 seconds of callback time on native and 36.57 seconds on MeP.
Neither establishes real-time playback. Independent source fitting identifies
three audible layers with different relative offsets; MeP also retains a
49.89-step residual after fitting, versus 0.52 native. This fitting is diagnostic,
not a replacement for the failed comparison. Focused callback and CPU timing
measurements are prepared; the remaining individual scenes have not run.

Fitting gains in fixed 512-frame windows localizes the MeP residual to its first
two seconds, while the lightreverse layer settles to its steady volume. Later
windows have a combined residual of 0.485 PCM16 steps (native: 0.504). Sample
offsets were held fixed. This narrows the waveform investigation but does not
establish correct event timing, explain slow delivery, or pass the comparison.
The `game-codec-io` build separates native/replacement reader costs, file reads
and file-lock waits. Its concurrent host checks pass ASan/UBSan and
ThreadSanitizer. Matched Temple runs `081216` native and `081656` MeP complete
recovery and cleanup, but their music comparison still fails (correlation
0.850252, RMS 845.426 PCM16). Their callback spans are 48.685 and 36.761 seconds
for thirty seconds of PCM.

During the capture, native playback spends 18.094 seconds in 331 storage calls
and 0.127 seconds waiting for the shared file lock. MeP spends 7.662 seconds in
1,133 independent reads, plus 6.544 seconds in 195 native file reads. Producer
refills reach 121.4 ms and replacement reader callbacks reach 75.9 ms. These
are elapsed durations and may overlap; they must not be added as CPU time.

Public idle counters were calibrated with alternating pinned-core sleep/busy
periods (`game-cpu-clock-v3-20260927-081121`). The game samples show 2.193 native
and 2.317 MeP busy-core equivalents across the whole system. They include
rendering and plugins, and playback advances at different rates, so they do
not isolate decoder CPU savings. Sampled render rates average 40.31 and 42.32
fps in this stationary pair; wider performance conclusions require more than
these traced observations.

A read-only storage control (`game-file-read-20260927-082056`) verifies the same
four bank ranges at each read size, in both test orders. Reading 1 MiB takes
about 0.79 seconds in 4 KiB positioned reads, 0.264 seconds at 16 KiB, 0.174
seconds at 32 KiB and 0.084 seconds at 64 KiB. Sequential reads perform similarly.
All sixteen cases match the clean-bank hashes; recovery verifies the protected
files. This supports testing a larger compressed cache while retaining separate
descriptors. It does not establish playback timing under game load.

The larger compressed cache has now been tested in the isolated game.
`game-codec-read64` changes 4 KiB to 64 KiB per decoder; all 194 host fixtures
pass full PCM, seek and I/O-failure checks under ASan/UBSan. Native `082550`
and MeP `083034` recover and clean up with all protected files unchanged.
MeP's capture uses 60 independent reads totaling 1.582 seconds, versus 1,133
reads totaling 7.662 seconds in the preceding run. Producer fill time falls
from 21.859 to 13.324 seconds and replacement-reader time from 5.114 to 2.288
seconds. The admitted mix differs: more callbacks remain native in this run.

There is **no end-to-end improvement established**: MeP takes 38.171 seconds
to generate thirty seconds of music, compared with 36.761 seconds before,
and mean sampled frame rate falls from 42.32 to 40.22 fps. Its matched native
control takes 48.778 seconds. Music comparison still fails (correlation 0.87154,
RMS 783.55 PCM16). The larger cache remains an experimental component, not a
selected gameplay configuration.

A subsequent candidate combines sixteen bounded replacement owners with
64 KiB PCM windows, retaining the larger compressed cache. The intent is to
reduce native decoding of Temple's remaining layers and amortize media-job
overhead. Its 194-fixture suite and 48-lifetime concurrent queue tests pass
sanitizers. Native `083948` and MeP `084356` complete recovery and cleanup,
with all seven protected files matching. The provider remains at 222 MHz.

This candidate produces thirty seconds of Temple music in **30.038 seconds**
of callback time, versus 48.596 seconds for its native control. Replacement
ownership peaks at sixteen, native ownership at one. During recording, native
file work falls to 30 reads / 0.155 seconds; clone reads take 1.484 seconds.
Producer refills take 20.383 seconds, and replacement callbacks take 3.854
seconds, including waits. The latter measurements overlap and are not CPU time.
The game C heap reaches 16,181 KiB of 24,576 KiB, versus 11,675 KiB native.
This stationary run does not establish memory headroom for heavier gameplay.

Music comparison still fails: correlation 0.851510, RMS 839.979 PCM16 steps.
Independent fitting finds a 0.424-step residual for MeP, with three layers at
different relative offsets from native. Native's 118.626-step residual includes
an early envelope change. Neither fit establishes the authored onset. Mean
sampled FPS is 39.53 native / 42.29 MeP; whole-system busy-core equivalents are
2.182 / 2.113, including rendering and plugins at different playback rates.
These are single traced observations, not an established gameplay improvement.
Evidence: `codec-capacity16-temple-20260927-083948/summary.json` and `stem-fit.json`.

The identical-executable native repeat `084809` also fails the same music
comparison: correlation 0.858244, RMS 823.630 PCM16. It recovered, verified all
protected files and completed private restoration. Thus native playback is not
repeatable under these launch conditions; this does not validate the replacement
or explain which onset is correct. Evidence: `codec-native-repeat-20260927-084809`.

`TempleEndingMusicHandler` crossfades layer1 and layer5 from player position on
each gameplay update. The clean map and observed position give values
0.38138686 and 0.61861314 in e-07. The Seeker controller clears layer3 on addition;
layer6 (whispers) stays enabled. `temple-e07-map-audio.json` retains the authored
settings and map hash. A synchronous desktop reference applies these settled
values before Start. Its two original-bank recordings are byte-identical across
1,130,496 stereo frames at 24 kHz (`temple-authored-host-20260927-085513`). It uses
the earlier streaming-metadata copy of music.bank, preserving encoded samples.
This is a settled-content reference, not a model of game startup commands.

`game-codec-lead2` changes only Studio's streaming scheduling lead. The Vita
getter confirms 8,192 -> 48,000 mixer frames (341 ms -> two seconds); the decode
buffer remains 400 ms. Native `085229` recovers and matches the desktop reference
at about 0.02 PCM16 RMS per one-second window after its opening envelope change.
The complete comparison remains failed (RMS 17.607) because that opening differs.
The matched MeP run is in progress. No decoder, buffer or provider changes
accompany this scheduling experiment, and the original music thresholds remain.

The two-second lead now passes the matched Temple music comparison:
correlation 0.9999995814 and RMS difference 1.419 PCM16 steps across 672,384
aligned frames. MeP produces thirty seconds of mixer audio in 29.995 seconds;
the native control takes 48.751 seconds. Independent desktop and device fits
agree on the authored 512-frame relative offset between the audible layers.

A second matched pair delays capture until the opening crossfade has settled.
Both complete thirty-second recordings match the independent desktop reference
across all 720,000 stereo frames: RMS 0.022 native and 0.501 MeP, with no unpaired
candidate frames. The paired native/MeP comparison also passes. All seven
protected files match after recovery; private cleanup completes. Evidence:
`codec-lead2-delayed-temple-20260927-090225` and the `lead2-delayed-*` comparisons
under `temple-authored-host-20260927-085513`.

This validates settled music content and mixer delivery in this scene. Final
master-to-SceAudio output, active combat, heavier memory use and lifecycle still
need checks before selecting a production audio backend. Bounded output-audit
instrumentation passes local address/undefined/thread sanitizers but has not yet
been built or run on the device.

The bounded copied-game output audit now passes on Venezia. Its six-second
final-master recording appears continuously in the audio-port buffers after
FMOD's linear 24-to-48 kHz resampling: one global alignment, maximum difference
one PCM16 step, RMS 0.263. All 750 output calls cover eight seconds with no
repeated nonquiet blocks and no buffer changes during the blocking calls.
The CPU-decoded original-bank control instead repeats 291 nonquiet blocks and
fails continuous-master comparison. Its six seconds of mixer audio takes
9.766 seconds to produce, versus 5.994 seconds on Venezia.

The same pair still passes the music-bus comparison. Both complete thirty-second
music recordings also match an extended independent desktop reference. The
extension uses the identical frozen executable/settings and matches the entire
earlier reference byte for byte; only recording length changes. A common
10-second reference origin accommodates both captures within the unchanged
12-second alignment bound. RMS differences are 0.022 native and 0.502 Venezia.
The earlier comparison with insufficient coverage is retained. Evidence:
`codec-output-temple-20260927-091505`, `game-codec-output-20260927-091915`, and
`temple-authored-extended-20260927-092456/output-pair-comparison.json`.

These are digital output checks in stationary Temple, with verified recovery,
private cleanup and seven protected hashes for both runs. The audit uses a
separate 3.75 MiB allocation; observed free USER_RW reaches 17 MiB on Venezia.
Active combat testing is underway. Long loops, other heavy scenes and complete
power lifecycle remain before production selection.

The first active Seeker test exposes a remaining playback failure. Venezia
completes ten deaths, 199 decoder lifetimes, 15 independent file lifetimes and
verified recovery, but its thirty seconds of mixer audio takes 33.365 seconds.
The eight-second output audit contains 116 repeated nonquiet buffers and fails
the continuous-master comparison. The stationary pass therefore does not extend
to active combat. Both runs leave the seven protected files unchanged.

The producer's slot rotation can put routine refills ahead of a newly blocked
reader or closer. A new policy prioritizes those waiting requests while keeping
all capacities, windows and decoder settings fixed. A controlled host test
reproduces the old ordering and confirms the changed ordering; concurrency,
seek, close and failure checks pass address/undefined/thread sanitizers. Matched
device validation is running. Evidence: `prefetch-priority-host`,
`codec-output-action-temple-20260927-092609`, and `game-codec-priority-source`.

The priority policy reduces stalls in the active Temple comparison but does
not eliminate them. Thirty seconds of music takes 31.578 seconds, compared
with 33.365 seconds before; the eight-second audit contains 59 repeated
return-time blocks instead of 116. The six-second master excerpt still fails
continuous output. All 203 decoder lifetimes close, ten deaths are observed,
and both runs pass recovery, private cleanup and seven protected-file checks.
Elapsed-time inputs produce different combat trajectories, so these figures
are diagnostic comparisons rather than deterministic benchmark results.
Evidence: `codec-priority-action-temple-20260927-094248/summary.json`.

A tracing-disabled comparison now uses the identical executable to separate
verbose FMOD polling/storage work from decoder delivery. A smaller-job
candidate is also being prepared locally: 16 KiB decode batches, with the
same 128 KiB producer queue budget and 48 KiB refill threshold. Its queue
checks pass sanitizers; the decoder exactly matches the previously validated
194-fixture configuration. Neither experiment is a production selection.

The tracing-disabled pair still takes 31.579 seconds to deliver thirty seconds
of music, with 53 repeated output blocks. The uniform 16 KiB experiment improves
first-fill time but increases producer work substantially: 4,207 later fills
take 29.281 seconds during capture, compared with 1,140 fills taking 21.415
seconds with 64 KiB jobs. Its music span is 31.414 seconds and output still
repeats 37 blocks. Both studies pass decoder lifetime, recovery and protected
file verification. Neither passes continuous output or full-recording delivery.

A new `vv_fsb_stream_window_limit` API permits a short first fill followed by
the larger steady-state batches. Default and varying limits pass all 194
PCM/seek/I/O fixtures under ASan/UBSan; a separate two-window configuration also
passes all 194. Queue priority, lifetime, seek and failure tests pass ASan/UBSan
and TSan. The device candidate uses 4 KiB after each reposition, then 64 KiB,
with the previous queue/cache capacities, provider and audio settings. Its
active Temple comparison is running. Evidence: `game-codec-startup4-source`,
`window-limit64-{default,varied}-validation`, and
`window-limit-default-varied-validation`.

## First copied-game integration

The isolated game now loads the seven original compressed banks directly,
without the virtual PCM filesystem. Native City controls `game-codec-20260927-055543`
and `game-codec-diagnostic-20260927-060744` complete thirty-second music captures,
cooperative exit and verified recovery. The game retains its balanced 24 kHz
mixer and four 512-frame DSP buffers; the larger synthetic-test buffer setting
has not been applied to it.

The first MeP City run, `game-codec-20260927-055945`, fails with repeated FMOD
internal errors. Its captured main music closely matches native playback
(correlation 0.999999914, RMS difference 0.633 PCM16 steps after alignment),
which narrows the investigation but does not make the run acceptable. No frame
rate gain is claimed from a run with failed sound instances.

That failure also exposed ambiguous cleanup ownership: a stream freed after a
refill error returned the same code as an unsuccessful join. The diagnostic
candidate distinguishes released-but-failed streams from retained streams,
and its host ASan/UBSan and ThreadSanitizer checks pass. Bounded source/error
snapshots are being used to identify the original streaming failure before
changing file access. The playable game remains unchanged.

The diagnostic ARM and MeP runs reproduce a lifetime mismatch: FMOD reuses
resident codec slots for different samples without invoking the codec close
callback. The adapter now joins and retires its previous decoder at the pinned
native Vorbis initialization entry. In `game-codec-rebind-20260927-062849`, this
handles 32 assignments and 32 decoder closes, with no retained owners or index
allocations. The repeated effect-decoding failures stop.

That run still fails on two streamed ambience instances. Captured compressed
input identifies `env_amb_01_main`: one requested block contains bytes from
exactly 32 KiB earlier, and another packet payload comes from 32 KiB later.
The clean original sample passes full host PCM and seek tests. These observations
point to FMOD's buffered file access; the last media-worker replies succeeded.
The sequential candidate checks the native file cursor and avoids redundant
seeks on consecutive reads. City native control `game-codec-sequential-20260927-063559`
and MeP run `game-codec-sequential-20260927-063948` both pass playback, cooperative
exit, recovery and protected-file verification. MeP opens and closes all 29
decoders, completes 38,220 reads and 3,602 worker jobs, and leaves no decoder
owners or seek-index allocations. There are no decoder errors or native fallback
sources. The stream trace contains no error snapshots.

The complete thirty-second music capture agrees with native FMOD at correlation
0.999999897 and RMS difference 0.626 PCM16 steps. There are no candidate-silent,
reference-audible intervals in the aligned overlap. The 4.139-second alignment
reflects independently requested recording starts; it does not measure event
latency. This checks the music bus, not every effect or physical audio output.

Recording-interval frame rates average 59.84 fps for native and 59.89 fps for
MeP. Both already reach the frame cap in this stationary City scene, so this is
not evidence of a gameplay performance gain. FMOD-reported median load falls
from 65.15% to 32.7%, but excludes the separate producer and media-worker work
and must not be presented as total ARM CPU usage. Loading remains a concern:
the longest reader callback takes 1.303 seconds and longest source I/O takes
676.7 ms. Broader scene, effect, timing and transition validation is still needed
before any production migration.

The subsequent same-build ARM run `game-codec-sequential-20260927-064327`
fails on two ambience instances, with four adapter failures. All 31 decoders
are nevertheless joined and freed, and recovery verifies the protected files.
This means avoiding redundant seeks alone is insufficient: the successful MeP
run does not establish reliable buffered input. The retained snapshots again
identify `env_amb_01_main`; a separate file handle for background reads is being
investigated before the broader level sweep.

The private-I/O candidate uses ordinary FMOD file callbacks for the original
banks in all comparison modes. Each streamed replacement decoder opens its own
descriptor from a registered callback handle and uses absolute `sceIoPread`
reads. It adds the native subfile origin to the codec's relative offset, checks
the source bounds, and retains the descriptor until its producer joins.
Resident compressed samples still use native memory callbacks. The portable
Vorbis library and media-worker image are unchanged.

Host ASan/UBSan and ThreadSanitizer checks pass simultaneous native-cursor and
clone reads, exact content, EOF, invalid handles/seeks, and a clone surviving
closure of its parent callback handle. These checks do not validate the pinned
FMOD field mapping; device validation is pending. Evidence: `privateio-host-test/`
and `game-codec-privateio-source/`.

Native control `game-codec-privateio-20260927-065126` passes with 17 callback
files opened and closed, a complete music recording and verified recovery.
Compared with the earlier native file layer, its music is exactly equal over
670,336 aligned frames. The replacement decoder's independent descriptor path
still needs device validation; the native control does not exercise that path.

ARM run `game-codec-privateio-20260927-065507` rejects five streamed-source
mappings before opening their decoders. The remaining 24 resident decoders
close cleanly; recovery and private restoration complete. Disassembly shows
that file field `+0x1c` belongs to attached filesystem observers, not the active
file backend. The revised `game-codec-filepath` candidate uses FMOD's bounded
filename at `+0x2c`, matching an active callback file before opening an independent
descriptor. It retains the source bounds and subfile-origin checks. Its host
sanitizer checks pass. Same-build native control
`game-codec-filepath-20260927-070149` passes with all 16 callback files closed and
verified recovery. ARM run `game-codec-filepath-20260927-070513` also passes:
29 decoders opened and closed, five independent descriptors opened and closed,
694 independent reads, and no decoder, file-mapping or stream-trace errors.
Its complete music recording passes the native comparison. MeP run
`game-codec-filepath-20260927-070845` also passes: all 28 decoders and five
independent descriptors close, 696 independent reads complete without errors,
and recovery verifies all seven protected files. The music comparison covers
693,376 aligned frames, with correlation 0.999999898 and RMS difference 0.614
PCM16 steps; no audible intervals are missing. The screenshot shows City room 6.
Evidence: `codec-filepath-matrix-20260927-070148`.

These stationary runs validate the corrected input mapping, not general gameplay
or reduced total CPU usage. Longest callbacks remain 669 ms on ARM and 1,125 ms
on MeP across the entire instrumented run. Steady playback and loading/capture
I/O timing still need to be distinguished. Movement, death and chapter-transition
tests will use the same frozen executable before changing the adapter again.

The City movement pair now passes (`game-codec-movement-filepath-20260927-071327`
native and `071807` MeP). Both execute 14 deaths and respawns. MeP opens and
closes 156 replacement decoders, reaches its eight-source admission limit and
uses up to two native sources concurrently, with no decoder/file errors or
retained ownership. All five independent descriptors close and recovery verifies
the protected files. The final screenshot confirms the player has climbed from
the initial spawn onto the left wall.

Music agrees over 706,176 aligned frames at correlation 0.999999892 and RMS
difference 0.605 PCM16 steps, without missing audible intervals. Mean sampled
render rates are 53.61 fps native and 54.22 fps MeP during recording. Inputs use
elapsed time rather than deterministic simulation, so this small difference is
not a demonstrated performance gain. The check also captures only music;
effect fidelity and physical output remain separate requirements. Evidence:
`codec-filepath-regressions-20260927-071807/movement/`.

The six-load route also passes on native (`game-codec-route-filepath-20260927-072223`)
and MeP (`072822`): City → Temple e-07 → Reflection boss-18 → Summit g-01 →
Farewell j-16 → City. MeP opens and closes 100 replacement decoders and twelve
independent file descriptors, with no retained owners or callback errors. Native
fallback reaches fourteen source owners during the route; this is an ownership
count, not a claim of fourteen simultaneous audible voices. Final City music
agrees over 646,272 frames at correlation 0.999999914 and RMS difference 0.641
PCM16 steps, without missing audible intervals. Recovery and private restoration
complete, and all six screenshots show the intended scenes. Farewell remains in
its opening dialogue and the boss is inactive, so this establishes chapter-load
lifetime coverage rather than traversal or combat. Evidence:
`codec-filepath-regressions-20260927-071807/route-layered/`.

The second route passes too: City → Old Site → Resort → Summit → City, native
`game-codec-route-filepath-20260927-073430` and MeP `073948`. MeP closes all
87 replacement decoders and thirteen independent descriptors; native ownership
peaks at four, with no errors or retained resources. Final City music agrees
over 672,384 frames at correlation 0.999999908 and RMS difference 0.631 PCM16
steps. Recovery verifies the protected files and private cleanup completes.
The five screenshots confirm the intended rooms; Old Site is in its cutscene.
Evidence: `codec-filepath-regressions-20260927-071807/route-standard/`.

The original twelve-voice native FMOD control,
`codec-admission-studio-20260927-053837`, fails its submitted-output comparison
with four 512-frame DSP buffers: the maximum difference is 5,570 PCM16 steps,
and a fixed alignment shift cannot resolve it. That failure remains recorded.
A separate native control with eight buffers,
`codec-admission-buffer8-20260927-055203`, passes with exact mixer/output PCM
after alignment. This supports insufficient buffering as a cause in this
instrumented workload; production buffer settings remain unchanged.

The matched eight-buffer ARM (`055309`) and MeP (`055415`) runs also pass,
including all 1,315,200 frames across twelve sources and 2,580 callback records.
Eight sources use the replacement decoder and four retain native decoding.
Submitted output matches each run's mixer exactly and the native control within
one PCM16 step. MeP onset is 106.7 ms later than native in this instrumented run;
that latency remains part of the result. All three runs recover and clean up.
Evidence: `codec-buffer8-matrix-20260927-055203/summary.json`.

All nine cache regressions in `codec-cache-matrix-20260927-054117` pass:
eight-voice Studio playback, repeated loops and end-of-file handling, each on
native FMOD, ARM and MeP. Each completes recovery, private cleanup and protected
file verification. The validated empty-slot preference is now in the reusable
decoder's `jobs.c`, with `vv_setup_cache_test` covering alternating warm formats.
The test passes under ASan/UBSan with assertions both enabled and disabled.

## Why investigate another adapter?

The virtual PCM bank path expands resident effect data substantially. Desktop
FMOD measurements put the footstep event at 14.2 MB through the PCM view versus
3.4 MB with original Vorbis storage. The experimental City run previously
exhausted its 48 MiB FMOD pool. Targeted eviction passed a subsequent City run,
but does not establish acceptable reload latency in every scene.

Replacing the internal compressed reader could keep that smaller residency.
The portable packet decoder, FSB reader and asynchronous Venezia service remain
separate from the FMOD-specific hook. Other ports can use those library layers
without FMOD or Celeste paths.

## Native interface and correctness

The hook is restricted to the owned FMOD 1.10.19 release module. It checks the
module identity, segment sizes, instruction bytes, codec name and file callback
addresses. The proof accepts one exact stereo 48 kHz UI sample: setup checksum
`a4f666fc`, 54,816 encoded bytes and 109,600 frames. Unexpected decoded samples
cause the acceptance check to fail rather than silently count as offloaded work.

The adapter uses FMOD's existing compressed file callbacks, maintains its own
PCM position, retains native seek housekeeping and closes its decoder from the
native codec close callback. FMOD's initial compressed decoder allocation is
still present in this proof. An isolated eight-voice implementation now has
content and ownership coverage; it does not yet support general bank samples.

- The observation-only hook forwards 215 original reads and produces identical
  onset-aligned PCM.
- Direct decoding on ARM and then MeP each covers all 109,600 frames with one
  open/close, no fallback, no decoder errors and no remaining context.
- Recorded output differs from native FMOD by at most one PCM16 step after
  onset alignment; no unmatched audible tails remain.
- The prepared-decoder and small-window probes record every read. Each callback's
  PCM hash and prefix matches an independently produced scalar reference.
- Starting at 500 ms exercises three native seeks, including two nonzero seeks.
  All 85,600 remaining frames match the scalar reference from frame 24,000.
- Each accepted run closes its worker, unloads the client shim, reboots through
  the recovery helper and verifies all seven protected player/build files.

Absolute onset shifts are retained in the comparisons. These recordings verify
software audio content, not timing neutrality or the absence of hardware underruns.
The initial-seek test does not establish repeated or backward seek behavior.

## Callback cost

The MeP worker runs at 222 MHz. Figures are elapsed callback time in the isolated
UI probe, including observation overhead. They are not ARM CPU utilization or
gameplay benchmarks.

| MeP configuration | First read | Longest later read | Total across the sound |
| --- | ---: | ---: | ---: |
| Cold setup, 16 KiB window | 59.3 ms | Only first 64 reads retained | Not measured completely |
| Prepared setup, 16 KiB window | 13.1 ms | 7.5 ms | 194.6 ms |
| Prepared setup, 4 KiB window | 8.9 ms | 6.3 ms | 606.4 ms |

Preparing the shared setup takes about 52 ms before FMOD starts. Smaller windows
reduce the longest stall but triple total callback time; the 4 KiB configuration
is not selected as a performance improvement. Its complete-content, seek,
history, odd-byte/high-offset and read-failure tests pass across 194 host fixtures
under ASan/UBSan. No library default or production buffer size changed.

Further work needs to address first-use latency, repeated-call overhead,
simultaneous sounds, context reuse and actual gameplay before migration. A
separate stack-watermark loop optimization has been adopted in the reusable
experimental MeP source, with no change to the installed game.

## Stack diagnostic improvement

The MeP entry wrapper still fills and scans all 65,520 unused stack bytes on each
job. Unrolling the loops four words at a time preserves the first changed word
and reduces loop overhead. An interpreter of the compiled veneers verifies all
16,380 possible first changed words plus the untouched case, the exact write
range, and restoration of the firmware stack and return address. External
decoder/firmware calls are mocked in that local check.

The matched native replays each execute 474 RPCs across two clients. All PCM
and the complete sequence of stack high-water marks match. Decode RPC time
falls from 2,575,089 to 2,356,822 microseconds, an 8.48% reduction in this replay.
The candidate also passes application exit during decoding, resource reclamation,
second-client playback, and two clients with diagnostic logging disabled.
Every native test completes verified recovery.

Only `entry.o` changes in the MeP image. ARM engine, worker, queue, client and
shim objects remain identical. These results do not establish a gameplay gain
or new simultaneous-voice capacity. Evidence: `stack-unroll-mep/`,
`worker-20260927-005202`, `worker-20260927-005415`, `worker-20260927-005601`, and
`quiet-worker-20260927-005829`.

## Eight simultaneous voices

Eight equal-gain instances of the UI event produce eight independent decoder
contexts. All 876,800 frames across 1,720 reads match the scalar reference by
per-callback PCM hashes and prefixes. The final mixed capture differs from native
FMOD by at most one PCM16 step after a 149.3 ms onset shift, without unmatched
audible tails. All eight decoders close, the worker becomes quiescent, and recovery
verifies the protected game and player files.

This exposes a timing problem despite correct samples. Each group below contains
the eight reads at the same source position. These elapsed measurements include
observation overhead; the buffer thresholds are not hardware underrun counters.

| Eight-voice reader | Native FMOD | Synchronous MeP bridge |
| --- | ---: | ---: |
| Sum of callback time | 1,307.2 ms | 1,417.4 ms |
| First group of reads | 23.7 ms | 97.8 ms |
| Longest later group | 23.1 ms | 85.4 ms |
| Groups exceeding four 512-frame buffers (42.7 ms) | 0 | 27 |
| Longest decoder lifetime for the 2.283-second sound | 2.272 s | 3.424 s |

The synchronous MeP bridge batches work into infrequent, long refills. It cannot
be accepted as a real-time eight-voice backend on this evidence.

Host ASan/UBSan and ThreadSanitizer checks pass concurrent consumers, forward and
backward seeks, closing during refill, capacity refusal and a failed refill.
Those tests model the platform synchronization and use an indexed PCM source;
they do not replace native FMOD and Vorbis validation.

Evidence: `codec-multi-20260927-010626` (control), `010733` (MeP), and `010917`
(observed native FMOD), with complete names under the same `codec-multi-` prefix.
The frozen source is `codec-multi-source`; callback and timing analyzers are
`analyze-codec-multi.py` and `analyze-codec-timing.py`.

## Bounded background prefetch

A separate producer fills two 16 KiB queues per voice, using the same decoder,
provider and 222 MHz media clock. The eight voices add 256 KiB of queued PCM.
Native seeks pause and join that source's pending fill before changing its file
state; closing also joins the producer before releasing the source. No decoder
or file call holds the shared registry semaphore.

An initial eager variant failed the complete-frame gate: each voice stopped
requesting its final 32 silent frames. Its mixed capture matched native FMOD,
but the failed result remains failed. Deferring background work until the first
PCM request after seek restored complete coverage in subsequent ARM and MeP
runs. The exact cause of the earlier tail discrepancy is not established.

Both deferred variants pass all 876,800 frames, every callback hash/prefix, mixed
capture comparison, eight context closes, producer join and verified recovery.
Each executes the same 234 worker jobs. The later variant waits until queued
audio drops below three quarters of a window before refilling; this leaves more
startup time for other newly starting voices. Each variant has eight queue
misses, all on the voices' initial reads.

| Eight-voice MeP reader | Synchronous | Immediate refill | Refill below ¾ window |
| --- | ---: | ---: | ---: |
| Sum of reader callback time | 1,417.4 ms | 212.3 ms | 174.3 ms |
| First source-position group | 97.8 ms | 139.5 ms | 100.2 ms |
| Longest group after the first 1,024 source frames | 52.7 ms | 1.31 ms | 1.33 ms |
| Later groups above four buffers' duration | 25 | 0 | 0 |
| Longest decoder lifetime | 3.424 s | 2.400 s | 2.357 s |

The first two source-position groups overlap the same startup waits; they are
not independent mixer stalls. Callback totals exclude background producer work,
so the reduction is not an 87.7% reduction in total decoding cost or a game FPS
gain. Startup latency and broader sample/lifecycle coverage remain open.

Evidence: `codec-prefetch2-20260927-011923`, `012043`, `012227`; and
`codec-prefetch3-20260927-012623`, `012754`, `012931`, using each corresponding
prefix for the abbreviated names. `prefetch-comparison.json` retains the
measurements and hashes. Frozen sources are `codec-prefetch2-source` and
`codec-prefetch3-source`; host checks remain in `prefetch-host-test`.

## Output submission audit

A new isolated hook records the PCM buffers FMOD submits to `SceAudioOutOutput`,
plus port configuration, queue counts and timestamps. It copies into bounded
memory and writes only after FMOD release. Input buffers and original return
values are preserved. This can expose repeated output buffers that a master-bus
recording would miss; it is not an analog capture or proof of timing neutrality.

The first native control completed and recovered, but failed its initial host
checker. Actual successful output calls return their accepted frame count (512),
despite the SDK header documenting zero. Native submitted PCM also differs from
the master-bus recording during startup. Those recordings and the failed result
are retained in `codec-output-20260927-013414`.

Comparing entry snapshots directly also failed: the native snapshot missed part
of a startup block that the MeP snapshot retained. Adding a silent stereo loop
did not resolve this. Those failed comparisons remain in the evidence; neither
was accepted by reducing its content threshold.

A subsequent control records buffers both before and after the blocking audio
call. Exactly one native startup buffer changes while that call runs. The full
PCM observed when calls return matches the mixer capture **exactly** after a
2,048-frame offset, with only silence in unmatched tails. The earlier snapshot
was premature; it does not establish that native FMOD lost that audio.

The current checker validates returned frame counts, records buffer mutations,
and requires return-time PCM to match both its mixer and the native control
within two PCM16 steps. The original decoder, mixed-capture and ownership gates
stay unchanged. Both the native control `codec-output-return-20260927-014928`
and MeP candidate `codec-output-return-20260927-015153` passed and completed
verified recovery. MeP return-time PCM matches its mixer exactly and the native
control within one PCM16 step after a 106.7 ms onset shift, with silent unmatched
tails. All 876,800 source frames pass the scalar callback checks; eight decoders
close, the producer joins, and the worker becomes quiescent. Recovery `015252`
also verifies the protected files and restoration of the private executable.
These observations do not identify the exact instant the kernel consumes each
buffer or replace an analog recording.

## Broader fixtures and lifecycle work

A separate low-level FMOD harness removes Studio event randomization. Its
single-sample FSB files preserve every original compressed sample byte. The
first ARM mono run explicitly refused the unrecognized file layout and remains
failed: direct files use codec state field `+32 = 0` and a nonzero sample offset,
whereas the earlier Studio memory samples used `+32 = 3` and offset zero. The
new fixture-specific adapter validates this layout and passes the file offset
to the portable FSB reader. The FMOD module and callback identity checks remain.

Native control `codec-file-20260927-025740`, ARM `025901`, and MeP `030120`
pass all 76,800 mono frames across eight source lifetimes, without fallback or
decoder errors. Each callback hash and PCM prefix matches the scalar reference.
Return-time output matches each run's mixer exactly and native FMOD within two
PCM16 steps, with silent unmatched tails. All contexts close, the producer
joins, MeP becomes quiescent, and recovery verifies protected files and restores
the private app. The streams fill serially during creation: their context
lifetimes overlap, but these reads do not establish simultaneous decode capacity.
MeP takes 122.4 ms across the eight callbacks versus 59.5 ms on ARM; offloading
this work does not itself establish a performance gain.

The City piano harness schedules a four-second excerpt against the parent DSP
clock, retaining the full original compressed `mus_lvl1_main_piano_loop` sample.
Native control `codec-music-file-20260927-030238`, ARM `030452`, and MeP `030620`
pass and recover. Both replacements' 211,200 decoded frames, including read-ahead,
match the scalar reference across all 751 callbacks. Their complete four-second
outputs are bit-identical to the scalar excerpt and within two PCM16 steps of
native FMOD, with silent unmatched tails. MeP closes after 57 worker jobs with
verified quiescence. Its first callback takes 39.9 ms; every subsequent callback
is at most 0.281 ms. Summed callback time is 71.4 ms, excluding producer work.
The 21.3 ms onset shift from native FMOD is retained. This validates the scheduled
excerpt, not startup latency, game FPS, or mixed music/effects capacity.

Mixed mono/stereo host tests pass concurrent reads spanning multiple windows,
backward seeks, active close, capacity refusal and failed refill under ASan/UBSan
and ThreadSanitizer. Further lifecycle tests reproduce two private scheduler
defects: startup failures leak synchronization resources, and restarting after
stop leaves the producer's shutdown flag set. An isolated fix resets session
state and unwinds partially created resources. Both sanitizer suites pass four
injected startup failures, six service sessions and 72 stream lifetimes; the
candidate also compiles against VitaSDK. Platform primitives and PCM decoding
are mocked in these tests. Native restart control `codec-restart-20260927-030946`,
ARM `031108`, and MeP `031244` now pass and recover. The replacements each stop
and restart the producer three times before eight complete mono streams; all
76,800 frames match scalar PCM, final output matches native FMOD within two
PCM16 steps, and every context and producer closes. This validates real native
restart, while startup-failure injection remains a host test. The fix is still
private to the integration experiment.

The first repeated-seek control, `codec-repeat-20260927-030812`, remains failed.
It assumed a short read at the declared sample boundary. Native FMOD instead
returns the requested 32 frames from position 109,590: ten source frames and
22 silent padding frames, with `FMOD_OK`. The original diagnostics and failed
result are retained; they do not establish general beyond-end behavior.

A separately scoped in-range variant requests only the final ten frames.
Control `codec-seek-inbounds-20260927-031410`, ARM `031531`, and MeP `031715`
pass 21 reads across three source lifetimes, including forward, backward,
unaligned and multi-window requests. Every one of the 151,065 returned frames
is compared; both replacements are bit-identical to scalar PCM and within two
PCM16 steps of native FMOD. MeP closes after 191 worker jobs with no remaining
contexts. Its longest reader call is 143.6 ms, so this is a correctness result,
not acceptable real-time seek latency.
Recovery verifies protected files and restores the private app. These are
synchronous public source reads, not audible channel-seek latency tests;
beyond-end padding is explicitly outside this variant's scope.

Evidence: `codec-file-source`, `codec-music-file-source`, `codec-music-fixtures`,
`analyze-music-excerpt.py`, `prefetch-mixed-host-test`, `prefetch-restart-host-test`,
`codec-restart-source`, and `codec-repeat-source`.

## Mixed music and effects

A four-voice harness now plays two original City piano streams, one mono UI
sound and one stereo UI sound together for exactly four seconds. Extracted
containers have distinct FSB identity hashes; their compressed payload bytes
are unchanged. Reusing the original UI bank hash for both extracted sounds
caused native FMOD to report the mono sample for the stereo fixture. Both
failed controls are retained in `codec-mixed-20260927-031844` and
`codec-mixed2-20260927-032030`.

The first corrected-container control also exposed a reference quantizer error:
Python rounding differed from the existing capture DSP's truncation to PCM16.
Native return-time output matches that DSP capture exactly. The failed result
`codec-mixed3-20260927-032246` remains failed, with a separate diagnostic; the
new reference uses truncation and keeps the same two-step acceptance bound.

Native control `codec-mixed4-20260927-032500`, ARM `032618`, and MeP `032747`
pass and complete recovery. Both replacements verify all 541,600 source frames
(including read-ahead) across 1,858 callbacks. Every callback matches scalar
PCM. The complete 192,000-frame mix differs from the scalar reference by at
most one PCM16 step, and from native FMOD by at most two. Unmatched tails are
silent. Four contexts close, the producer joins, and MeP closes after 149
worker jobs with verified quiescence. Protected files and private-app cleanup
are verified after each run.

| Mixed replacement | Total reader callback time | Longest first read | Longest later read |
| --- | ---: | ---: | ---: |
| ARM | 173.6 ms | 28.0 ms | 0.265 ms |
| MeP | 296.5 ms | 99.8 ms | 0.105 ms |

Later means after each source's first callback. These times exclude background
producer work and include instrumentation. The mono sound predecodes in one
read; its lifetime overlaps the other sources, but it is not a continuously
streamed fourth voice. The two music voices use identical source positions.
The scheduled excerpt provides startup headroom and does not establish usable
first-use latency, arbitrary voice capacity, audible seeking or game FPS.
The private adapter still accepts only the explicitly tested samples.

Evidence: `codec-mixed4-source`, `codec-mixed-fixtures-unique`,
`prepare-mixed-identities.py`, `analyze-codec-mixed-trunc.py`, and
`codec-mixed4-timing.json`.

## Faster forward seeks

The reusable FSB reader now refines distant forward seeks using packet headers
when parsed packet modes are available. Previously, after the first window had
been read, an unindexed forward seek could synthesize all skipped audio. Normal
sequential refills continue the current decoder, and retained PCM history still
serves nearby backward reads.

ASan/UBSan validation passes all 194 existing fixtures with a 16 KiB window,
plus ten representative short and long fixtures with two 64 KiB windows. A new
regression check verifies both exact PCM and bounded synthesis for an unindexed
near-end seek. The unchanged reader fails that check by synthesizing 105,504
frames against an 8,192-frame limit; the candidate passes.

Native control `codec-seek-fast-20260927-032940`, ARM `033137`, and MeP `033246`
pass the same 21 public reads and three source lifetimes. All 151,065 returned
frames are bit-identical to the previous replacements and scalar reference.
Each run completes verified recovery and restores the private executable.

| Replacement | Prior total reader time | New total | Prior longest read | New longest read |
| --- | ---: | ---: | ---: | ---: |
| ARM | 763.2 ms | 266.1 ms | 102.7 ms | 24.8 ms |
| MeP | 1,070.5 ms | 394.0 ms | 143.6 ms | 36.3 ms |

MeP jobs fall from 191 to 89. These are isolated source-seek measurements,
including instrumentation and excluding background work between callbacks;
they are not a gameplay FPS or audible seek-latency result. Only the portable
reader and its regression test are promoted into `src/venezia-vorbis`.
The installed game and provider image remain unchanged.

Evidence: `codec-forward-host-validation`, `codec-forward-history-validation`,
`codec-forward-regression.json`, `codec-seek-fast-source`, and
`codec-forward-native-comparison.json`.

## Evidence

- Observer: `codec-reader-20260927-002932`, `codec-reader-20260927-003102`.
- ARM replacement: `codec-direct-20260927-003714`, `codec-direct-20260927-003826`.
- MeP replacement: `codec-direct-mep-20260927-004001`,
  `codec-direct-mep-20260927-004121`.
- Prepared setup: `codec-warm-20260927-004332`, `codec-warm-20260927-004446`.
- Small window: `codec-small-host-validation`, `codec-small-20260927-004559`,
  `codec-small-20260927-004716`.
- Initial seek: `codec-seek-20260927-004835`, `codec-seek-20260927-005019`.
- Frozen sources and runners: matching `codec-*-source` directories.
- Full callback verification: `analyze-codec-reads.py` and each applicable
  `reader-analysis.json`.

## Matching formats across additional effects

A private adapter now matches the two observed Vorbis setup checksums, channel
count and sample rate, while taking source offsets and lengths from each FMOD
codec instance. Module, instruction and file-callback checks remain. It accepts
only the two previously observed direct-file/Studio-memory layouts. The current
inventory covers 4,295 samples in four extracted source tables, not every bank.

Seven additional original effects cover dialogue, climbing, dream blocks and
falling blocks. Five are mono and two stereo; extracted containers preserve the
compressed audio and have distinct identities. Each source is read completely
in 8,193-frame chunks, then rewound for another 17 frames.

Native FMOD, ARM and MeP runs pass all 46 public reads / 295,968 frames. ARM and
MeP recordings are byte-identical to the scalar reference and within two PCM16
steps of native FMOD. All seven source lifetimes close; the producer joins and
MeP finishes 97 jobs with no outstanding work. Reboot recovery verifies protected
files, restores the private executable and removes the test uploads.

This covers sequential source lifetimes. Studio playback, mixed-source capacity
and startup cost require their own checks. Evidence: `codec-corpus-20260927-033529`,
`033741`, and `034036`; frozen source `codec-corpus-source`.

## Studio playback with format matching

The broader matching rule also passes the existing eight-voice Studio UI test.
Native control, ARM and MeP runs cover all 876,800 frames / 1,720 callbacks;
candidate callbacks match scalar PCM exactly and submitted output stays within
two PCM16 steps of native FMOD, with silent unmatched tails. Eight decoder
lifetimes overlap, all close, and the producer joins. The MeP run executes 238
jobs and finishes quiescent. All three runs complete recovery and private-app
cleanup. Evidence: `codec-studio-format-20260927-034242`, `034417`, `034548`.

The same generalized adapter passes two original City piano streams plus mono
and stereo effects through direct files. Every callback and the complete
four-second output passes the prior mixed-audio checks. Bounded snapshots of
FMOD's native seek metadata also match each original source's chunk exactly:
223 music points, no points for the short mono sound, and two stereo points.
Evidence: `codec-format-mixed-20260927-034735`, `034925`, `035146`.

These builds retain the earlier reader to isolate format matching. They do not
resolve startup latency: MeP's longest first mixed callback remains about 98 ms.
They also do not establish general simultaneous-voice capacity or gameplay FPS.

A fresh inventory of all six owned original banks finds 4,969 samples: 3,983
mono and 986 stereo, all 48 kHz using the same two setup checksums. Explicit
channel/rate metadata is respected. This inventory confirms format coverage,
not native playback coverage; see `codec-format-full-inventory.json`.

## Native seek-index candidate

The observed native codec field at `+0x128` points to the original FSB seek
pairs, preceded by their setup checksum and byte length. The read-only probe
checks that the state, wave description and metadata are inside the live FMOD
pool before copying at most 4 KiB. All 32 captured tables in each mixed candidate
match original data. The observation does not make those pointers a public ABI.

A separate private candidate copies validated points into each decoder lifetime
and keeps them until its producer has joined. This avoids borrowing FMOD memory
from background work. Its parser passes synthetic ownership/bounds failures and
all 4,969 original seek chunks / 22,366 usable points under ASan/UBSan.
Native comparisons at 30, 60 and 180 seconds now pass, including backward seeks,
the final ten frames and rewinds across three source lifetimes. All 151,065
returned frames match the scalar reference exactly on ARM and MeP; indexed and
unindexed recordings are byte-identical for each backend. All six matched runs
complete recovery and private-app cleanup.

| Backend | Unindexed total | Indexed total | Unindexed maximum | Indexed maximum |
| --- | ---: | ---: | ---: | ---: |
| Native control | 1,542.1 ms | 1,581.7 ms | 117.6 ms | 126.3 ms |
| ARM replacement | 14,362.5 ms | 1,730.7 ms | 1,946.8 ms | 143.6 ms |
| MeP replacement | 14,418.9 ms | 1,799.3 ms | 1,942.3 ms | 127.7 ms |

Each duration includes the public seek and following read; totals cover 21
operations. Native controls do not use the replacement index. Remaining native
seek work still runs before replacement reads. A separate candidate tests
owning that operation for claimed sources, with its own native control.

The earlier unindexed ARM run returned correct PCM but exceeded the probe's
recording limit and remains failed. Both variants above use the same enlarged,
bounded capture; correctness thresholds are unchanged. The index integration
remains private. Evidence: `codec-long-matrix2-20260927-035732/comparison.json`.

## Decoder-owned seek experiment

Skipping the native codec seek for validated replacement sources preserves every
sample in the same 21-operation test. Native control `codec-owned-seek-20260927-040715`,
ARM `040826` and MeP `040949` pass and complete recovery. Each replacement owns
and frees all three seek-table copies, closes its decoders and joins the producer.

This is **not a latency improvement**. MeP's combined time changes from 1,799.3
to 1,804.2 ms, and its maximum from 127.7 to 131.7 ms. ARM changes from 1,730.7
to 1,741.4 ms. The seek calls become short, while following reads absorb the
delay. Compressed file I/O is the next measurement target; these results alone
do not identify whether that delay is storage, buffering or decoder work.

Evidence: `codec-owned-matrix-20260927-040715/seek-comparison.json`. Studio,
mixed playback and end-of-source checks are separate gates for this candidate.
The eight-voice Studio controls and replacements now pass and recover
(`codec-owned-studio-20260927-041102`, `041212`, `041324`), as does the mixed
music/effects harness (`codec-owned-mixed-20260927-041514`, `041637`, `041759`).
MeP Studio startup remains 99.4 ms for the first group of eight reads; groups
after frame 1,024 take at most 1.8 ms. These checks preserve their full PCM,
submitted-output and lifetime requirements.

## Declared length versus encoded tail

The native boundary control `codec-boundary-20260927-041921` remains failed
because its checker assumed all PCM after the declared sample length was
silence. All 48 public calls completed and recovery verified the protected
files. The actual encoded Vorbis tail is longer for each of its three sources:

| Source | Declared frames | Untrimmed frames |
| --- | ---: | ---: |
| City piano | 10,751,671 | 10,752,576 |
| Mono effect | 9,600 | 9,664 |
| Stereo UI effect | 109,600 | 110,272 |

A separate scalar decode without the final FSB length trim reproduces native
FMOD's extra samples within two PCM16 steps, including the non-silent music
tail. The first ten retained frames also match the earlier trimmed scalar
reference exactly. Evidence: `codec_untrimmed_tail.c` and
`codec-untrimmed-tail-proof/proof.json`.

Thus these requests cross the declared length but do not yet exhaust the encoded
packet output. The existing replacement deliberately trims to the declared
length, so raw public reads past that boundary still need explicit compatibility
work. No replacement was run against the failed control, and no PCM threshold
was relaxed. Normal playback and in-range seek proofs retain their stated scope.

## Compressed file reads

The measured seek adapter spends most of its time in FMOD's source-file reads.
On ARM, 72 reads requesting 281,139 bytes consume 1,460.6 ms of a 1,736.1 ms
public seek/read total. File seeks themselves take only 0.2 ms. These timings
include FMOD buffering and waiting; they are not direct storage throughput.

Retaining the portable reader's compressed cache across PCM restarts reduces
the request count to 57 and the requested bytes to 228,900, but fails to improve
elapsed time in the matched run. ARM totals rise to 1,853.3 ms and MeP totals to
1,909.8 ms. All PCM and lifetime checks pass, as do 194-fixture sanitizer suites
with one and two retained PCM windows. This candidate is not promoted as a
performance improvement. Evidence: `codec-io-matrix-20260927-042128/comparison.json`.

A separate build changes only FMOD's compressed file-buffer setting from
128 KiB to 32 KiB, retaining the original cache behavior. Native readback checks
the setting. All public PCM remains byte-identical for each backend, and ARM
and MeP still make exactly the same 72 compressed read requests.

| Backend | 128 KiB total | 32 KiB total | 128 KiB maximum | 32 KiB maximum |
| --- | ---: | ---: | ---: | ---: |
| Native | 1,543.0 ms | 623.9 ms | 119.1 ms | 42.7 ms |
| ARM replacement | 1,736.1 ms | 690.3 ms | 144.1 ms | 47.6 ms |
| MeP replacement | 1,804.7 ms | 815.8 ms | 131.2 ms | 51.3 ms |

All three smaller-buffer runs pass and recover. Continuous mixed playback is a
separate pending check; this setting has not changed in the playable game.
Evidence: `codec-refinement-matrix-20260927-042931/file32-comparison.json`.

## Encoded-tail compatibility

The private adapter now measures the natural encoded extent from a validated
seek anchor, while retaining FMOD's declared playback duration. Its packet-header
walker passes ASan/UBSan checks against independent full walks of all 4,969
original samples. The largest encoded tail is 1,023 frames. Measuring the extent
can read up to 41,454 compressed bytes, so its startup cost still needs evaluation.

Native `codec-boundary-raw-20260927-043304`, ARM `043406` and MeP `043507`
pass all 48 public reads across six source lifetimes and complete recovery.
All 49,758 replacement frames match the untrimmed scalar reference exactly;
native output remains within two PCM16 steps. Return statuses, lengths, rewind,
index ownership and producer shutdown also pass. These reads cross the declared
length; a separate test will exhaust the actual encoded output.

## Startup resource cleanup

`codec-startup` injects ARM startup failures after each semaphore, decoder
warming, producer startup and each of the three hooks. All seven cases must
release their owned resources and allow another startup. Native `043616`, ARM
`043718` and MeP `043823` pass these injections, then complete the normal
eight-voice Studio content, output and shutdown checks. Recovery verifies all
protected player files after each run. The injections do not exercise media-worker
failure handling; MeP coverage here is successful startup and playback.

The first group of eight reads still spans approximately 99 ms on MeP. A private
instrumented build will separate decoder creation, initial PCM filling and source
I/O before changing scheduling or output-window sizes.

The smaller file buffer also passes the complete four-second mixed music/effects
sequence on all three backends: native `codec-file32-mixed-20260927-043940`, ARM
`044055`, MeP `044224`. Every replacement callback matches scalar PCM; the full
scheduled submitted output matches within two PCM16 steps, and recovery and
cleanup complete. This remains private evidence, not a production setting change.

## Channel seeks and measured startup costs

Three independently paused City piano channels seek to PCM frames 1,440,013,
8,640,127 and 2,884,095. Public position readback must be exact. Their scheduled
output contains three one-second excerpts separated by quarter-second gaps.
Native `codec-channel-20260927-044859`, ARM `045016` and MeP `045134` pass all
168,000 frames, including the gaps. Replacement output matches scalar exactly;
native output differs by at most two PCM16 steps. Every replacement callback is
also checked at its recorded absolute position. All three indices / 669 points
are freed and recovery completes. This verifies channel seeking through the mixer;
looping and gameplay integration remain separate checks.

The instrumented eight-voice startup runs all pass existing content and recovery
checks (`codec-startup-profile-20260927-044531`, `044639`, `044752`). They separate
the producer's decoder creation and first-window work:

| Backend | Eight decoder opens | Eight first fills | Source I/O, entire run |
| --- | ---: | ---: | ---: |
| ARM | 3.567 ms | 46.057 ms | 1.499 ms |
| MeP | 20.027 ms | 78.043 ms | 1.248 ms |

These memory-backed Studio sources spend little time in file reads. The next
private experiment limits only the first PCM window to 1,024 frames, retaining
16 KiB windows afterward. Its scheduler initially waits until only 256 frames
remain before refilling, allowing the mixer to introduce other voices.

## Actual encoded EOF

Native control `codec-eos-20260927-044338` remains failed because the checker
assumed a partial read would report the bytes it wrote. The pinned codec instead
publishes the count only when it satisfies the complete request. Its buffer still
contains the remaining scalar audio; unwritten bytes retain the caller's pattern.

The return code also depends on FSB alignment. Each zero padding pair is treated
as an invalid empty packet (`FILE_BAD`, 13). Once those bytes are exhausted,
reads return `FILE_EOF`, 16. An unpadded mono source returns EOF immediately.
Native disassembly confirms the count publication and error paths. Independent
full packet walks verify 0–31 zero alignment bytes in all 4,969 original samples.
`codec-native-eof-observation.json` explains every partial write in the failed
control within the unchanged two-step scalar tolerance; it does not relabel that
run as passed.

The private `codec-eos-native` adapter reproduces this behavior, including its
internal PCM advancement despite a reported count of zero. Its extended extent
helper passes ASan/UBSan against all 4,969 independent frame and padding counts.
A new 174-call suite drains all padding, repeats EOF reads and rewinds across six
source lifetimes. Native `codec-eos-native-20260927-045303`, ARM `045406` and MeP
`045509` all pass and recover. All 53,202 written replacement frames match scalar
exactly; public errors, reported counts, partial writes, untouched bytes and rewind
match the native control. This compatibility behavior
is confined to the pinned FMOD adapter, leaving the portable decoder API intact.

## Combined adapter and startup experiments

The 1,024-frame initial-window experiment passes content, output and recovery
checks but does not improve startup. The first eight-voice burst changes from
52.973 to 55.447 ms on ARM and 101.232 to 103.742 ms on MeP. Earlier voices'
full refills delay later arrivals, with another small stall at frame 1,024.
It is excluded from the combined adapter. Evidence:
`codec-first-window-matrix-20260927-045629/comparison.json`.

The combined adapter retains 16 KiB PCM windows, the 32 KiB compressed file
buffer, owned seek indices, native EOF compatibility, startup cleanup and
read-only profiling. All twelve Studio, mixed, public-channel-seek and EOF
stages pass on native FMOD, ARM and MeP, including recovery and private fixture
cleanup: `codec-integrated-matrix-20260927-050306`. Repeated channel loops also
pass all three backends: `codec-integrated-loop-matrix-20260927-051939`.
Each of three independently sought City piano sources repeats a 12,000-frame
section four times. All 168,000 submitted frames, silent gaps, replacement
callbacks, backwards resets and resource cleanup pass.

A setup-cache bug explains unnecessary decoder initialization: a new format
evicts the first unused prepared setup even when later cache slots are empty.
The private `setup-cache-library/jobs.c` candidate prefers an empty slot before
evicting a populated unused slot. Live formats remain pinned and exact header
matching is unchanged. The control reproduces the eviction; the candidate keeps
two warmed formats through 100 alternating lifetimes. Complete PCM across 194
fixtures in groups of up to eight passes ASan/UBSan. Evidence:
`setup-cache-mixed-validation/summary.json`.

The candidate MeP image and diagnostic/quiet providers are built and frozen in
`setup-cache-native-source`. Worker, queue and engine objects match the accepted
provider. The 474-RPC two-client replay passes. Three short exit attempts miss
the active decode interval and remain failed/recovered; the existing longer
validated workload passes a complete replay and then exit during an actual RPC,
followed by exact second-client playback (`worker-20260927-052751`, `052841`).
All MeP work stays at 222 MHz. Quiet-provider and mixed timing tests continue.

The bounded host allocator also passes two full scalar replays with 32 live
decoders after prewarming every requested format. Peak usage is 1,178,688 bytes
for stereo and 1,020,208 bytes for mixed sources, within the 1,830,912-byte arena.
The earlier mixed peak was 1,020,128 bytes. This memory check does not establish
32 simultaneous real-time voices. Evidence: `setup-cache-arena-validation`.
The installed game and canonical decoder source have not adopted the cache fix.

The quiet provider and the complete mixed native/ARM/MeP sequence now pass:
`setup-cache-native-20260927-052751`. MeP's mono-effect first callback drops from
99.250 to 17.132 ms; total decoder-open time drops from 92.887 to 10.557 ms.
The longest callback across the mix drops from 99.245 to 53.045 ms, now in music
startup. ARM's mono first callback drops from 17.460 to 8.003 ms, while its longest
read stays near 31 ms. Every replacement callback matches scalar PCM and the full
submitted mix remains within the existing two-step tolerance. These are single
instrumented comparisons, not gameplay gains. Exact measurements, including the
slower first MeP music read, are in `cache-comparison.json` in that matrix.

## Capacity fallback

A private adapter limits replacement decoding to eight sources. Additional
sources stay on native FMOD until close, even if a replacement slot becomes free.
Its 64-entry owner registry latches future admissions to native on overflow,
preventing an untracked advancing native source from switching to frame zero.
The caller serializes registry operations; only source closure frees admission.

Native `codec-admission-20260927-053505`, ARM `053612` and MeP `053721` pass a
twelve-live-source test. After closing two replacement sources, four native
sources advance before new sources reuse those slots. All remaining sources
seek, close, and a final new source opens. All 31 public reads / 15,872 frames,
individual callback backend identities, 11 replacement opens/closes, 22 freed
index points, producer shutdown and recovery pass. Replacement PCM is exact
scalar; forwarded native PCM is identical to the native control. Full simultaneous
Studio mixing is the next capacity check, not established by this raw-read test.

## Active Temple delivery

The sixteen-source adapter now passes stationary Temple content against an
independent desktop FMOD reference. Its complete six-second master capture also
matches continuous digital output within one PCM16 step. Active combat still
fails delivery: prioritizing blocked readers and using a 4 KiB initial fill
reduce accumulated delay, but a 30-second music recording still takes about
30.93 seconds. Uniform 16 KiB jobs increase steady-state work, and disabling
verbose tracing does not remove the delay. Choosing the shortest remaining
buffered duration for background refills also leaves the delay essentially
unchanged. These elapsed-time movement runs are diagnostic comparisons, not
deterministic gameplay or production FPS measurements.

A bounded callback audit identifies both remaining paths. During one capture,
all 8,983 native callbacks use replacement-supported formats; the adapter has
reached its sixteen-source limit, with no registry overflow. Those native
callbacks take 5.646432 seconds in total. There are also 172 replacement calls
lasting at least 10 ms, totaling 3.130108 seconds. Of 41 mixer gaps longer than
two blocks, 39 overlap replacement calls. These are elapsed intervals, which
can overlap other work; native fallback alone is not established as the cause.
The audit retains every qualifying callback in this run without truncation.

The next isolated candidate raises admission and queue capacity to the quiet
provider's existing 32-context limit. It keeps the decoder, per-source buffers,
refill policy, audio settings and 222 MHz clock unchanged. Local checks pass
96 concurrent stream lifetimes, seeks, closes, failure cleanup, capacity bounds
and refill priority under ASan/UBSan and TSan. The hardware retry reaches
26 simultaneous replacement owners with no native decoding and closes all
295 decoder lifetimes. It nevertheless worsens accumulated delay to 1.704801
seconds, with 49 repeated output blocks. All 59 long mixer gaps overlap
replacement callbacks. A first attempt was excluded for the previously observed
Mono startup-lock stall; both attempts recovered and verified player files.
Capacity alone is not an accepted fix. Earlier background refills, using the
existing queue space, are the next experiment.

Evidence is under `work/venezia-vorbis-20260925/`:

- `codec-startup4-action-temple-20260927-102005/summary.json`
- `codec-refill-action-temple-20260927-103249/summary.json`
- `codec-callback-audit-action-temple-20260927-104328/summary.json`
- `game-codec-action-callback-audit-20260927-104843/callback-stalls.json`
- `prefetch-capacity32-host/results.json`
- `codec-retry-action-temple-20260927-110359/summary.json`

All completed pairs recovered, restored private test files and verified the
seven protected player files. Production Celeste still uses converted banks.

## Startup investigation during long-session validation

The two ten-minute Temple controls at 151511 and 152015 stalled before gameplay.
Both recovered and verified the protected files; neither establishes long-session
sound output. An isolated linker diagnostic now records the immediate mutex caller
while that thread owns the VM code-write lock. Its three launches, 153456,
154123 and 154933, reached gameplay and shut down normally.
These successful starts do not identify or eliminate the intermittent stall.

A narrow local candidate releases the writer around switch-table allocation and
before final code-allocation commit. The old source acquires the domain lock from
inside the writer, opposing the allocator's domain-then-writer order. Extracted
source fragments reproduce that cycle under controlled host contention. The
candidate completes all twenty control/candidate sanitizer cases. Reusing the
previous ARM emulator harness adds 128 cases: identical emitted bytes, protected
stores, balanced resolver failures, and unlocked allocation/commit boundaries.
Other metadata calls and broad trampoline guards remain unchanged. This is not a
claim that the most recent hardware stall has been identified.

The candidate is `game-codec-emission-fix-v2-source`, SHA-256
`b1f29d2d33808589d0f8ac6bb694654f09a2bfddbe0e93fdb3ab611f70e35b43`.
It changes one archive member and retains diagnostics, the normal audio candidate,
and the quiet provider at 222 MHz. All 1,061 frozen-file hashes pass. Its first native/MeP combat pair has completed on the Vita. The earlier `game-codec-emission-fix-source` is invalid: a
copied `work/` symlink caused the first local build to replace the shared archive.
Before any deployment, the shared archive was restored to its exact prior hash,
`b43f49a7c1d7619a01eeaf5a32906cdabd90316235e9254c838ac972752fca42`.
The corrected builder uses a separate regular archive and checks both non-aliasing
and the unchanged shared hash. No production executable or device file changed
through that local build. Recovery evidence is in `mono-emission-archive-recovery`.


The emission candidate passes Temple combat in
`codec-emission-fix-v2-action-temple-20260927-155559`. Native and MeP launches
both complete with recovery, private restoration and seven protected hashes
verified. The MeP run observes ten deaths and Seeker attacks, closes all 280
source lifetimes without fallback, and has zero repeated output blocks. Its full
thirty-second master matches returned output within one PCM16 step (RMS 0.270645,
correlation 0.999999995637). Final music drift is 0.426333 ms; digital output lead
has median 76.536 ms. Sampled C-heap peak is 20,815 KiB, with OS-free minima of
12,288 KiB USER_RW and 7,168 KiB CDRAM. The native original-bank control again
fails real-time digital continuity. No production performance claim follows from
this comparison. Reflection and the longer validation remain pending.

Reflection also passes in `codec-emission-fix-v2-action-reflection-20260927-160806`.
Both native and MeP digital audits pass. The MeP run observes eight deaths with
boss projectiles and beams, closes all 169 lifetimes without fallback, and repeats
no output blocks. Its complete master differs from returned output by at most
one PCM16 step (RMS 0.283202). Final drift is -0.003667 ms. Sampled C-heap peak is
15,271 KiB; OS-free minima are 11,264 KiB USER_RW and 8,192 KiB CDRAM. Screenshots,
recovery, private restoration and seven protected hashes pass for both runs.
A same-build six-stop chapter route also passes in
`codec-emission-fix-v2-layered-20260927-162116`. MeP closes all 126 lifetimes
without fallback or failure. The final City recording has zero repeated blocks,
maximum difference one PCM16 step, RMS 0.271987 and final music drift 0.078333 ms.
Both screenshot sheets, recovery, private restoration and seven protected hashes
pass. Farewell stays in its opening dialogue; this establishes chapter loading,
not active Farewell combat. The sampled OS-free USER_RW minimum is 1,024 KiB,
excluding unused reserved-allocator space; diagnostic recording storage remains
enabled. The ten-minute Temple pair is running. A private LiveArea build is being
prepared locally and remains gated on that longer test.

The ten-minute pair codec-emission-fix-v2-long-temple-20260927-163539 now
completes its native control, but the MeP run fails the decoder error check at
shutdown. All 344 source lifetimes close, with zero remaining owners, cache
references or seek points. The buffered diagnostics report one failed FSB
stream open, then its failed read; the adapter retains that failure verdict.
The worker reports no failed RPC, and its peak source ownership is 29 of 32.
The existing trace does not distinguish allocation failure from invalid open
metadata, so neither is established as the cause.

Both runs recover, restore private files and verify all seven protected hashes;
their screenshots are reviewed. The failed MeP run's completed recordings were
not downloaded before cleanup, so it has no digital-continuity verdict. Native
original-bank output again fails continuity. The private LiveArea candidate has
built, but remains held. A separate diagnostic candidate records the open failure
stage, timestamp and ARM heap snapshot without changing decoder settings.

A separate local memory candidate removes unused playback windows from fully
cached clips. VitaSDK's compiled layout reduces each resident stream object from
196,760 to 136 bytes; queued streams retain the same three 64 KiB windows in
a separate allocation. All sixteen existing producer tests pass ASan/UBSan and
TSan. Four additional control/candidate cases deny large allocations: cached
playback and seeking still return exact PCM, while cold/partial failures release
their cache references and allow later playback and shutdown. The old layout
cannot open the cached clip under that constraint. Evidence is in
prefetch-resident-storage-host and resident-window-storage-proof. This candidate
is not deployed and does not yet identify or resolve the hardware open failure.

The diagnostic ten-minute pair `codec-open-diagnostic-20260927-171233` completes
without reproducing that failure. Its MeP run closes all 349 lifetimes, records
no open errors or fallback, and matches the full final thirty-second mix to
returned output within one PCM16 step (RMS 0.263553), with zero repeated blocks.
Final music drift is 0.753333 ms. Sampled C-heap peak is 20,816 KiB. Both runs
recover, restore private files and verify the seven protected files. The native
original-bank control again fails output continuity. This trace-only repeat
does not establish the earlier failure's cause or replace the acceptance gates.

The smaller resident-stream layout is now frozen in
`game-codec-resident-storage-source`, SELF SHA-256
`e1d30691186394fc3b129172ebf0064171900f356ad7e1c7c792cb92895b61d9`.
Its 1,194 artifact hashes pass. Only the producer allocation layout changes
from the diagnostic build; open-failure recording and the same audio/recovery
checks remain. Temple combat validation is starting. The change remains an
independent memory improvement under test, not an attributed repair of the
earlier failure.

The smaller allocation build passes Temple combat in
`codec-resident-storage-action-temple-20260927-174400`. It closes all 279
lifetimes, including 167 resident lifetimes, with no failure, fallback or open
trace. The full thirty-second mix matches returned output within one PCM16
step (RMS 0.271257), with zero repeated blocks and final music drift of
-0.233667 ms. Sampled C-heap peak is 20,432 KiB; differing elapsed-time gameplay
prevents treating the change in peak as an exact allocation saving. Both
screenshots, recovery and protected-file checks pass. Same-build Reflection,
chapter transitions and the long session are next.

The smaller allocation build also passes Reflection combat in
`codec-resident-storage-action-reflection-20260927-180607`: 172 closed lifetimes,
72 resident lifetimes, no failures or fallback, and zero repeated output blocks.
The complete captured master differs by at most one PCM16 step (RMS 0.284884),
with 0.070333 ms final music drift. Both screenshots and protected-file recovery
pass. An earlier attempt lost its FTP connection; the recovered log shows that
gameplay continued, but that incomplete attempt has no audio verdict.

The subsequent native chapter route fails in the private recording hook, before
the final City capture. The dump in `route-stall-followup-20260927-182408`
places the AudioOut thread at `capture_output` with a null hook reference.
Installing the hook while audio is running allows its callback to execute before
the installation call returns the reference. This failure occurs in native mode;
it does not implicate the MeP producer or explain the earlier FSB-open error.
Recovery restores the private files and verifies all seven protected hashes.

`output-hook-publication-host` reproduces that early callback in the actual old
recorder. Its fix installs into a local reference, publishes it with release/acquire
ordering, and forwards earlier callbacks through the application's separate
SceAudio import. Capture, restart, failed installation and both completion orders
pass ASan/UBSan and TSan. The isolated `game-codec-hook-publication-source`
changes only this recorder; its ARM code confirms the direct import and acquire
barrier. All 1,087 frozen hashes pass. Device validation is underway; the decoder,
provider and clocks are unchanged, and production audio still uses converted banks.

The recorder fix passes the Temple pair
`codec-hook-publication-action-temple-20260927-183509`. MeP closes all 291 source
lifetimes, including 169 resident-cache lifetimes, with no errors or fallback.
The full thirty-second master matches returned output within one PCM16 step
(RMS 0.270471), with zero repeated blocks and 0.510333 ms final drift. Both
screenshots, private restoration and seven protected-file hashes pass. Reflection,
chapter transitions and long-session checks are running on this same build.

Reflection and the six-stop route now pass on the recorder-fix build. Reflection
closes 177 lifetimes without errors or fallback, with zero repeated output blocks,
maximum master/output difference one PCM16 step and 0.572333 ms final drift.
The route closes 135 lifetimes with the same checks passing and -0.487667 ms
final drift. Both route modes reach and record the final City stop that previously
crashed. All screenshots, private restoration and seven protected hashes pass.
Farewell remains in its opening dialogue. These results support the recorder
repair; they do not attribute the earlier sporadic stream-open failure. The
ten-minute pair is now running, with open-failure diagnostics retained.

That ten-minute pair stops at its native control's exit-save check. The recorder
finishes, decoder callbacks join, and the process exits normally, but the managed
save coordinator reports unsuccessful completion. The run remains failed;
its complete recordings are retained separately as diagnostics. Recovery and
all seven protected hashes pass. A follow-up finds no new save exception and
matching, valid debug save/backup XML after exit. Those files do not establish
whether the three-second save deadline was met. A private managed diagnostic
is now measuring deadline versus coroutine/I/O completion without changing the
deadline or save behavior. The long MeP run and LiveArea matrix have not started.

The timing diagnostic completes its ten-minute native workload and saves in
596 ms, with 32 coroutine updates and a longest update of 424 ms. It does not
reproduce or explain the prior failure. Its recorder, native exit, recovery,
private managed restoration and seven protected-file hashes complete. The
result stays diagnostic-only. Separately, persistent launcher-log flushes still
cost hundreds of milliseconds. A private scratch-file benchmark is checking
append versus sequential-write behavior before any logger change; there is no
attributed connection to the save failure yet.

The standalone I/O benchmark remains inconclusive: the corrected scratch-file
probe times out without a timing report. Its private app and temporary files
are restored/removed, and protected hashes pass. No logger change was made.
Comparing existing game logs shows much longer flush wall times specifically
in native Temple, so scheduling cannot be excluded. The unchanged normal
long-Temple pair is being repeated with its original save/audio/recovery gates;
the earlier failed save is preserved as unresolved evidence.

The reusable Vita client and loader now expose C linkage to C++ consumers.
`vita-cpp-linkage/proof.json` reproduces the original link failure and verifies
the corrected headers with a host ASan/UBSan consumer and a VitaSDK C++
application linked through the actual standalone CMake target. C declarations
preprocess identically, and the frozen hardware candidate is unchanged.

The unchanged normal long pair now passes in
`codec-hook-publication-long-temple-20260927-200832`. Both modes save and exit
cleanly, restore private files, and verify all seven protected hashes. MeP closes
333 source lifetimes, including 166 resident lifetimes, with zero failures,
fallback or open-error records. The final thirty-second master matches returned
output within one PCM16 step (RMS 0.263848), with zero repeated blocks and
1.081333 ms final music drift. Its sampled C-heap peak is 20,434 KiB. Screenshots
and queue/callback/output-lead analyses are complete. The earlier save failure
remains unexplained; neither successful repeat changes that failed verdict.
A private observer build is now entering the foreground/LiveArea native/MeP
matrix. Full console sleep remains untested and needs a coordinated physical wake.

Both same-build foreground controls pass. MeP closes 281 lifetimes with no
errors or fallback; its complete thirty-second master matches returned output
within one PCM16 step (RMS 0.272229), with zero repeated blocks and -1.423667 ms
final drift. Screenshots, queue/callback/output-lead analyses and restoration
checks are complete. The first native LiveArea attempt exposes a controller
bug: the independent kernel observer records suspension, but the application
start log remains buffered, preventing the controller from polling that observer
and requesting resume. Recovery and all protected-file checks pass. The failed
attempt stays failed. A one-condition polling fix reproduces the failure and
its correction locally against the actual logs; final acceptance and recovery
functions are unchanged. The retry reuses both foreground controls.

The corrected controller observes an 11.168844-second same-process suspension
and resume, followed by successful observer cleanup. The full native run still
fails: ExitSave reports unsuccessful completion. This is a second normal native
save failure, after the earlier long-run failure. Recovery and seven protected
hashes pass, and the screenshot shows resumed Temple gameplay. The lifecycle
observation does not turn the full run into an accepted control. MeP LiveArea
is held while the existing private save-timing diagnostic runs on this exact
lifecycle workload, with the original deadline and save behavior unchanged.

The LiveArea save diagnostic completes in 1,146 ms, with 142 coroutine updates
and a longest update of 425 ms, inside the unchanged three-second budget. It
does not reproduce the failure. Its same-process cycle, private managed DLL
restoration, screenshot and seven protected hashes pass. The status remains
diagnostic-only. An unchanged normal LiveArea retry is running; the two earlier
native save failures remain unexplained, with no save-code or deadline change.

The normal retry completes the entire foreground/LiveArea matrix in
`codec-hook-publication-livearea-watch-20260927-211103`. Its native cycle lasts
11.473075 seconds; MeP lasts 7.035304 seconds. Both retain the same process,
receive AppMgr resume, release the independent observer, save and exit cleanly,
restore private files, and verify all seven protected hashes. All four matrix
screenshots are reviewed, including the reused foreground controls.

MeP closes 292 decoder lifetimes, including 169 resident-cache lifetimes, with
zero failures or fallback. Its complete post-resume thirty-second master matches
returned output within one PCM16 step (RMS 0.272437970, correlation
0.999999995711), with zero repeated blocks and 0.217333 ms final music drift.
Digital output lead has median 76.570 ms; it excludes analog and input latency.
One 84.134 ms replacement callback occurs, but there are no mixer gaps over two
blocks or repeated output blocks. Sampled C-heap peak is 20,266 KiB, with
13,312 KiB minimum free USER_RW. Queue, callback and output-lead analyses are
complete. Native original-bank continuity still fails as before.

The two normal native save failures remain unexplained; successful repeats do
not change their verdicts. The controller's buffered-log dependency is repaired,
with local reproduction and the completed hardware cycles supporting that fix.
Full console sleep remains untested pending coordinated physical wake. Production
audio still uses converted banks, and this work makes no new FPS claim.
