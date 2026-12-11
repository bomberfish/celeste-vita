# Experimental Vita backend

The selected packet-batch engine runs at **222 MHz** with a 4 MiB CDRAM reservation.
The standalone provider uses no logger; its compiled engine, worker, queue
and embedded image match the diagnostic provider used for lifecycle validation.
See [BUILD.md](../BUILD.md) for the standalone targets and the
[current validation report](../../../docs/audio-venezia-2026-09-28.md) for current
game coverage. Earlier 333 MHz capacity results below are historical; they do
not establish correctness of concurrent synthesis at that clock. The current
isolated game passes a verified 10.87-second LiveArea suspension and a complete
thirty-second post-resume digital audio comparison, with no repeated blocks and
at most one PCM16 step of difference. Full console sleep remains unverified,
and this backend is enabled only in the separate original-bank beta.

The exact packaged provider also passes all 4,969 complete original-bank PCM
hashes in a sequential native sweep. Its native foreground control and a
7.74-second LiveArea suspension retain exact PCM and clean ownership through
the same active decoder context. All three runs recover and restore their
fixtures. These results do not cover full system sleep.

This directory separates Vita ownership and transport from Vorbis packets,
container I/O, and FMOD. Celeste's opt-in caller is documented in
[the integration guide](../../../docs/venezia-integration.md). The current
engine needs the tested firmware fingerprints and the first 4 MiB of physical
CDRAM. Its firmware bridge follows the Venezia research and examples in
[GrapheneCt's VVNZRunner](https://github.com/GrapheneCt/VVNZRunner).

`engine.c` runs exclusively on a kernel worker. It owns its arena and the
PID-specific range reference, restores the previous execution clock after each
RPC, and completes a paired restore reset before releasing memory. Ordinary
codec errors are returned in `vv_job_reply.status`; ambiguous hardware failures
retain ownership and require recovery. The image must pass `check-image.py`
before it is embedded. Runtime checks are not a general ELF loader.

`worker.c` provides the resident `VvWorkerV1` syscall library. It has one leased
client, one immutable request, and one cached reply/PCM window. Only its kernel
thread calls the engine. Syscalls copy at most 64 KiB of request or output data;
they neither wait for a decode nor retain an application pointer. The provider
has no filenames or game dependencies. A module wrapper supplies an embedded
image and an optional logger.

The client protocol in `worker_api.h` is serialized by the caller:

1. Query the current generation, then attach using that observed generation and
   a nonzero nonce. Retrying an accepted attach returns the same generation.
2. Submit OPEN at sequence 1, then poll until its result is cached. OPEN uses
   the provider's embedded image, so clients cannot supply executable code.
3. Submit JOB requests at successive sequences. A duplicate must have the same
   operation and complete payload; it never executes again. A new sequence is
   accepted only after the preceding one completes.
4. Poll into a caller-owned PCM buffer. Copy failures preserve the cached
   result for retry. A subsequent sequence replaces the old result.
5. Submit CLOSE and wait for verified quiescence, then detach. A new process
   can attach only after explicit detach or completed owner-exit reclamation.

Every logical syscall also has a nonzero `call_id`, echoed in the reply. Clear
the reply magic before invoking the syscall and accept only a matching receipt.
Retry an undelivered call with unchanged metadata and payload. Job sequences
provide exactly-once execution even if a submit reply is lost. Do not confuse
the syscall's `VV_VITA_CALL_BUSY` with the portable status inside a delivered
reply: Vita translates small negative syscall returns, so the boundary uses
native error values instead.

The process-exit callback only invalidates the owner and wakes the worker. The
worker discards queued work or finishes its active RPC, closes and resets the
engine, then publishes quiescence and releases the lease. A dead PID alone never
permits reuse. The portable queue logic is independently tested under ASan and
UBSan. Two native processes now pass complete UI PCM replay through one provider,
including changed duplicates, stale generations, failed output/reply copies,
ordinary codec errors, close/reopen, and explicit handoff. Normal exit with an
open engine, forced closure during playback, and cancellation before queued
work starts also pass, each followed by a complete replay in a new process.
In the forced-closure run, the final exit callback occurred after the last RPC.
Two subsequent full music replays each produce all 26,528,136 PCM bytes exactly.

`client.c` is a synchronous convenience layer for an audio callback or worker
thread. The caller serializes one client instance, loads the provider/shim, and
supplies a wait callback. Native busy returns and lost replies are retried without
resubmitting a new job sequence. Insufficient output capacity returns
`VV_NEED_OUTPUT`; `vv_vita_client_read` retrieves the cached result before another
job is allowed. A failed transport poisons that client instance because its last
request may still be pending. Host sanitizer tests cover these cases. Native
FMOD UI playback has matching onset and at most one PCM16 step of difference
from original FMOD. With buffered probe logging, the three-layer City loop
also matches within two PCM16 steps across about 30.4 seconds of audible
music. Its unmatched non-silent recording tail is reported separately; this
comparison does not establish gameplay voice capacity.

`modules.c` is the optional user-side loader. Supply the provider and shim paths
to a zeroed `vv_vita_modules` instance. It first resolves the shim's versioned
import against an already resident provider. Only
`SCE_KERNEL_ERROR_MODULEMGR_NO_LIB` permits loading a new provider; filesystem,
memory, ABI and start failures are returned without a second load attempt.
The successful binding exposes `modules.call` for `vv_vita_client_open`.
Join all callers, close and detach the client, then call
`vv_vita_modules_close` to unbind the user shim. The provider stays resident.
An ambiguous failure is not retried by resetting the instance.

The standalone loader control (`worker-20260925-215321`) validates this discovery
on the device: a first process observes `8002d003` and loads the provider; a
second resolves it directly. Both produce identical complete UI PCM, use
successive lease generations, and unload their own shims. All 68 RPCs and four
engine open/close sessions pass.

The isolated game now also uses the loader. A converted-bank control completes
two launches through generations 1 and 2, loading the provider first and binding
the resident provider on relaunch. Both runs play music, save, exit, and release
their callbacks and leases. The first original-bank test completes its first
launch and binds generation 2, but its second managed startup fails with
`FATAL mono_coop_mutex_lock` while installing runtime patches. The later lookup
build passes both launches for converted and original banks in
`game-autoload-20260926-003832/` and `game-autoload-20260926-004357/` under
`work/venezia-vorbis-20260925/`. Both sequences save, close their clients, and
recover with protected files unchanged. These are historical City checks on
the earlier provider and game build; the September 27 report describes the
current decoder candidate.

Earlier native game recordings exposed a music scheduling issue: City's
original-bank piano started 1,024 mixer frames behind its other two layers at
24 kHz. The selected sixteen-slot provider, 128 KiB file buffer and 2,000 ms
scheduling lead now pass three City and three Mirror Temple comparisons,
including independent layer timing checks. Temple needs twelve simultaneous
music streams. These stationary recordings establish the tested mixes, not
general gameplay voice capacity or correctness during transitions.

A longer quiet-provider Temple run later failed with one music-bank callback
error at cleanup. Its final 30-second recording remains intact, and verified
reboot recovery completed, but the run is excluded from acceptance. A focused
repeat confirms a rejected OPEN with exactly sixteen live contexts at a music
loop boundary. A 32-slot candidate fits the bounded host arena and passes native
replay, exit during DECODE, next-client reclamation and fresh FMOD comparisons.
It also retains the sixteen-short-stream and four-music-stream deadline results.
The 32-simultaneous-stream stress reproduces PCM exactly but misses its deadlines.
The chapter route and long Temple repeat now complete without callback errors.
The long repeat's complete final recording passes a separate scalar-source check;
its direct pair comparison remains failed for insufficient recording overlap.
Movement checks remain in progress.

Host ASan/UBSan fault injection additionally checks unrelated module errors,
provider-load failure, failed rebinding, invalid start status, missing entry
points, repeated opens and ambiguous unload results. Only the missing-import
error starts a provider, and ambiguous failures preserve the instance for
process-exit recovery. This checks the loader policy with mocked SDK calls;
it does not reproduce firmware failures. Evidence:
`work/venezia-vorbis-20260925/modules-failure-host/result.json`.

Native JPEG controls pass both initialization orders and concurrent callers:
795 recorded music jobs produce the complete exact PCM reference alongside
238 exact JPEG decodes. This validates the tested JPEG API, not all media
clients or simultaneous execution on a particular hardware core.

Full power suspend and gameplay voice capacity remain separate requirements.
An isolated four-copy music benchmark passes all 1,628 delivery deadlines,
including client transport and waits, with complete byte-exact PCM. It uses
52.25% of the track's playback duration at ARM 444 MHz / MeP 333 MHz. The
repeated fixture and absence of game load limit that result's scope.
The resident worker also passes a verified 4.65-second LiveArea suspension
between jobs, with the same process resuming and complete exact PCM afterward.
Integration must also reserve the required CDRAM before graphics allocation.

A synthetic GXM workload now runs after the worker reserves its arena. The
four-copy full-track test passes all 1,628 audio deadlines and exact PCM while
rendering 5,050 frames; sampled pixels and the complete final framebuffer match.
Rendering also succeeds after worker close. Delivery takes 52.44% of playback
duration, versus 52.25% in the earlier resident control without graphics. This
does not measure the actual FNA renderer, gameplay voice limits or GPU load.
The provider stays resident because
ordinary syscall-library unload is restricted by retail firmware. Diagnostic
recovery verifies the protected player files after reboot.
