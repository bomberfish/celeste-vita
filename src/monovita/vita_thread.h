/* vita_thread.h — threading platform layer for Mono on PS Vita.
 *
 * WHY A WHOLE PLATFORM LAYER
 * --------------------------
 * mono/utils/mono-threads-posix.c is wrapped in
 *
 *     #if defined(_POSIX_VERSION) && !defined (HOST_WASM)
 *
 * and vitasdk's newlib does not define _POSIX_VERSION (verified: a TU with
 * `#include <unistd.h>` and `#ifdef _POSIX_VERSION #error #endif` compiles
 * cleanly). So that file becomes an empty translation unit and every
 * mono_thread_platform_*, mono_native_thread_* and mono_threads_platform_*
 * symbol goes missing. mono/utils/mono-threads-linux.c, which supplies
 * mono_threads_platform_get_stack_bounds, is guarded on __linux__ and is
 * likewise absent.
 *
 * This file declares the replacements. They are Mono-internal entry points, not
 * a public API — nothing outside the Mono runtime should call them — and they
 * are listed here so the set is auditable in one place and so the link error
 * for a missing one is traceable.
 *
 * SUSPENSION: THE LOAD-BEARING DESIGN DECISION
 * -------------------------------------------
 * A garbage collector must stop every thread at a point where its stack can be
 * scanned. Mono has two ways to do that:
 *
 *   preemptive — send a signal, the handler parks the thread and publishes its
 *                register state. This is the default on Unix.
 *   cooperative — threads poll a flag at compiler-inserted safepoints and park
 *                themselves.
 *
 * The Vita has no usable POSIX signal delivery, so preemptive suspension is not
 * merely slow here, it is impossible. That is why the build MUST be configured
 * --enable-cooperative-suspend (giving MONO_THREADS_SUSPEND_FULL_COOP at
 * mono/utils/mono-threads-coop.c:583). patches/mono/0003 excludes the
 * signal-based implementations, and the mono_threads_suspend_* functions
 * defined in vita_thread.c abort with a diagnostic naming themselves rather
 * than returning a fake success — if one is ever reached, the suspend policy is
 * wrong and silently corrupting the heap is the alternative.
 *
 * STACK BOUNDS
 * ------------
 * Mono needs each thread's stack extent to scan it for GC roots, and gets it
 * from pthread_getattr_np on Linux — which vitasdk does not have. We use
 * sceKernelGetThreadInfo(), whose SceKernelThreadInfo carries `stack` and
 * `stackSize` directly (psp2common/kernel/threadmgr.h:101-104). That is a
 * better source than the pthread attr anyway: it is what the kernel actually
 * allocated.
 *
 * There is a real consequence of having no signals here too: Mono's
 * stack-overflow detection normally works by mprotecting a guard page and
 * catching SIGSEGV. We build --without-sigaltstack and cannot fault on a guard
 * page (see vita_mmap.h), so a managed stack overflow is not turned into a
 * StackOverflowException — it corrupts whatever is below the stack. This is
 * recorded in docs/mono-port.md as an accepted, unfixed weakness.
 */

#ifndef MONOVITA_VITA_THREAD_H
#define MONOVITA_VITA_THREAD_H


#include <psp2/types.h>
#include <pthread.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called once from monovita_run() before mono_jit_init_version(). Creates the
 * thread-name table's lock and records the main thread's id so that
 * mono_threads_platform_is_main_thread() can answer. Returns 0 on success. */
int vita_thread_init (void);

/* Release the thread-name table. */
void vita_thread_shutdown (void);

/* Stack extent of the calling thread, from sceKernelGetThreadInfo.
 * Writes NULL/0 and returns -1 if the kernel refuses. Exposed because the
 * crash reporter wants it too. */
int vita_thread_stack_bounds (void **out_base, size_t *out_size);

/* Remaining stack headroom in bytes for the calling thread, or (size_t)-1 if
 * the bounds are unknown.
 *
 * This exists because we cannot have a guard page that faults. It is a
 * best-effort substitute, cheap enough to call from a deep-recursion check. */
size_t vita_thread_stack_remaining (void);

/* The name most recently set for `sce_thread_id` via mono_native_thread_set_name,
 * or NULL. Borrowed pointer, valid until the name is set again. */
const char *vita_thread_name_of (int sce_thread_id);

/* The same, addressed by pthread identity instead.
 *
 * Both exist because the two identities are recorded together when a thread is
 * named, and callers have one or the other: the port's own code knows SceUIDs,
 * while Mono's thread bookkeeping only ever holds a pthread_t. Diagnostics need
 * this form -- the thread worth naming in a fault report is never the one
 * asking, so a self-only lookup cannot answer. Borrowed pointer, same lifetime. */
const char *vita_thread_name_of_pthread (pthread_t tid);

/* Turn a fatal cooperative-suspend failure into a deliberate fault, so the psp2
 * coredump captures every thread's registers -- including the stuck one's PC,
 * which an abort does not record and which is the missing piece in
 * docs/mono-port.md weakness 0. Set by the launcher from the presence of
 * ux0:data/Celeste/dump-on-suspend-failure.txt; off by default, because a player
 * gets nothing from several megabytes of dump. */
void vita_thread_set_fault_on_suspend_failure (int on);
int  vita_thread_fault_on_suspend_failure (void);

/* ---- what a thread is currently doing -------------------------------- */

/* Coarse markers a thread sets around work worth attributing in a fault report.
 *
 * This exists for one specific question. The cooperative-suspend race in this
 * port fails on Celeste's FILE_LOADING thread (docs/mono-port.md, weakness 0),
 * and the thread is in GC Unsafe rather than blocked in a syscall -- i.e. it is
 * running and never reaching a poll point. FILE_LOADING is also the thread that
 * runs this port's own texture decoding, so whether the marker is set at the
 * moment of failure decides something actionable: set implicates the port's decode
 * loop, which can be changed; clear sends the search into Celeste's own loading
 * code, which cannot.
 *
 * Codes rather than strings, because the reader is a different thread than the
 * writer -- see vita_thread.c. Cheap enough to set once per texture; not for
 * per-pixel use. */
#define VITA_THREAD_MARK_NONE            0
#define VITA_THREAD_MARK_TEXTURE_DECODE  1
/* Reserved, and nothing sets it yet. The hook currently marks its whole reload --
 * file read and decode together -- because that is the span the question is about.
 * Splitting them is only worth doing if a decode mark is seen and the next question
 * becomes which half of it was running. */
#define VITA_THREAD_MARK_TEXTURE_READ    2
/* Set inside Mono, by patches/mono/0022, at the three sites the hardware dumps keep
 * showing. They exist because this platform cannot run a fault handler (no signal
 * delivery) and a psp2 dump flags no faulting thread, so the only way to learn what a
 * thread was doing when the process died is to have recorded it beforehand and read it
 * back out of the dump's memory image. */
#define VITA_THREAD_MARK_JIT_COMPILE     3
#define VITA_THREAD_MARK_TRAMPOLINE      4

/* Set the calling thread's marker. Managed callers reach this through the static
 * P/Invoke table; see src/monovita/vita_pinvoke.def. */
void vita_thread_mark (int code);

/* The marker another thread last set, and a human-readable name for it.
 * vita_thread_mark_name returns NULL for VITA_THREAD_MARK_NONE. */
int         vita_thread_mark_of_pthread (pthread_t tid);

/* Describe every marked thread in one line, for a caller that logs periodically.
 * Writes "name=what, name=what" and returns how many threads it described, so a caller
 * can skip logging when nothing is marked. */
int         vita_thread_snapshot (char *out, size_t len);
const char *vita_thread_mark_name (int code);

#ifdef __cplusplus
}
#endif

/* Lock a kernel mutex while the calling thread is in a GC-SAFE region, so the
 * collector can suspend it while it waits.
 *
 * A thread blocked on a raw sceKernelLockMutex is GC-unsafe by Mono's reckoning:
 * not at a safepoint, not suspendable. Stop-the-world then cannot complete, and
 * if the mutex holder is itself waiting on that collection the process wedges
 * with no error -- observed, with the code-write bracket showing depth=1
 * waiters=1 unchanged for fourteen minutes. Use this for any lock that a thread
 * running managed code may block on for an unbounded time.
 *
 * Falls back to a plain lock for threads Mono has not attached (startup). */
void vita_thread_gc_safe_code_lock (void);

/* Fault deliberately, to capture a coredump of a state nothing else can catch.
 * Exported for the managed content hook, whose state probe can tell that map
 * loading has stopped advancing while everything else still looks alive. */
void vita_thread_force_fault (void);

/* Heartbeat from managed code, so a native thread can tell that ALL managed
 * threads have stopped -- which is what a stop-the-world that never completes
 * looks like, and which neither the log-based watchdog nor the managed state
 * probe can detect on its own. */
void         vita_thread_managed_heartbeat (void);
unsigned int vita_thread_managed_heartbeat_count (void);

/* A number the managed side updates as loading advances, watched natively.
 * Detection lives on the native side because a watchdog thread keeps running
 * through anything that freezes managed code. */
void         vita_thread_managed_progress (unsigned int value);
unsigned int vita_thread_managed_progress_value (void);

#endif /* MONOVITA_VITA_THREAD_H */
