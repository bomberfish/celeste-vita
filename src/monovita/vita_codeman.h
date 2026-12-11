/* vita_codeman.h — executable-memory backend for the Mono JIT on PS Vita.
 *
 * WHY THIS EXISTS
 * ---------------
 * Mono's JIT gets its code buffers from mono/utils/mono-codeman.c, whose
 * codechunk_valloc() asks for
 *
 *     mono_valloc (preferred, size, MONO_MMAP_READ|WRITE|EXEC|JIT, ...)
 *
 * On a normal POSIX host that is one mmap(PROT_READ|WRITE|EXEC). The Vita has
 * no mmap at all, and ordinary sceKernelAllocMemBlock() memory is never
 * executable: the MMU entry has no X bit and there is no user-mode API to add
 * one.
 *
 * The one exception is the "VM domain", a facility Sony added to the 3.x
 * firmware specifically so a managed VM could JIT (it is what Unity's
 * mono-vita.suprx uses):
 *
 *     SceUID sceKernelAllocMemBlockForVM (const char *name, SceSize size);
 *     int    sceKernelOpenVMDomain  (void);   // all VM memblocks -> executable
 *     int    sceKernelSyncVMDomain  (SceUID uid, void *data, SceSize size);
 *     int    sceKernelCloseVMDomain (void);   // all VM memblocks -> not exec
 *
 * Two hard constraints follow from the API shape:
 *
 *   1. A single VM memblock is capped at 16 MiB (documented in vitasdk's
 *      psp2/kernel/sysmem.h). Celeste + FNA + the BCL will JIT well past that
 *      in one run, so we cannot use one block; we allocate a series of slabs
 *      and sub-allocate inside them.
 *
 *   2. Open/Close are *process-global*, not per-block and not per-thread.
 *      Mono JITs on one thread while other threads are executing already-JITd
 *      code, so there is no window in which it is safe to have the domain
 *      closed. We therefore open the domain once at init and leave it open for
 *      the life of the process.
 *
 *      That means the JIT region is permanently W+X. We do not get W^X. This
 *      is a real, documented weakening and it is unavoidable with this API;
 *      see docs/mono-port.md. vita_codeman_begin_write()/_end_write() exist as
 *      the single choke point to change this if a future firmware or a
 *      hardware measurement shows the domain must instead be closed during
 *      writes — flip the two functions and nothing else changes.
 *
 * MEASURED ON HARDWARE (was UNVERIFIED; the probe is smoketest mode 9, and the
 * full table is in docs/mono-port.md):
 *
 *   - Legal block sizes are whole megabytes. 4 MiB, 2 MiB and 1 MiB are
 *     accepted; 256 KiB, 64 KiB and 4 KiB are refused with
 *     SCE_KERNEL_ERROR_ILLEGAL_MEMBLOCK_SIZE. That is why a slab is coarse.
 *
 *   - A CLOSED domain denies access altogether: a plain store faults, not just
 *     execution. So "close to write, open to execute" is NOT implementable on
 *     this firmware. The paragraph above used to offer it as a fallback and it
 *     is not one; permanent W+X is the only thing this API exposes, which makes
 *     the weakening unavoidable rather than a shortcut. The codeman is correct
 *     today only because it opens the domain during init, before the first slab
 *     exists, so it never writes to VM memory while closed.
 *
 *   - sceKernelSyncVMDomain() makes the ENTIRE block inaccessible to other
 *     threads while it runs, and the exclusion is block-wide rather than scoped
 *     to the range passed in: syncing the first 4 KiB of a 4 MiB block faults a
 *     store 1 KiB from its end. A concurrent store from another thread is
 *     therefore fatal, and narrowing the flush range does not help.
 *
 *   - EXECUTION during a sync is safe: 480,673,876 calls into a block while it
 *     was synced 400 times, every one returning the correct value. This is the
 *     load-bearing fact. Threads running JIT-compiled code do not have to be
 *     stopped for a flush, so no stop-the-world is required; only WRITERS need
 *     excluding.
 *
 * This is what killed the port on hardware: the first managed thread stored a
 * trampoline into a slab while the main thread flushed that slab, and the store
 * faulted. It stayed invisible for weeks because one thread is never inside a
 * sync and a store at the same instant, and because the emulator has no reason
 * to revoke access to anything.
 *
 * ICACHE COHERENCY — this is not optional
 * ---------------------------------------
 * Mono calls mono_arch_flush_icache() after emitting or patching code. On ARM
 * that is implemented with __builtin___clear_cache(). We measured what GCC 15
 * emits for arm-vita-eabi:
 *
 *     $ arm-vita-eabi-gcc -O2 -c -march=armv7-a ... clear_cache.c
 *     00000000 <f>:  0: 4770  bx lr
 *
 * It is a *complete no-op*. Cortex-A9 has a separate, non-coherent
 * instruction cache, so without an explicit flush the CPU will happily
 * execute whatever stale bytes were in the I-cache line before the JIT wrote
 * to it. That is a guaranteed source of nondeterministic crashes, and it is
 * silent — nothing reports the failure. sceKernelSyncVMDomain() is the
 * kernel-provided flush, and
 * patches/mono/0008-arm-route-flush-icache-through-vm-domain.patch redirects
 * mono_arch_flush_icache() here. Without that patch this function is compiled
 * but never called, and the JIT runs with an unflushed I-cache.
 */

#ifndef MONOVITA_VITA_CODEMAN_H
#define MONOVITA_VITA_CODEMAN_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Size of each VM-domain slab. The kernel caps a single
 * sceKernelAllocMemBlockForVM at 16 MiB. We use 4 MiB so that a program that
 * only JITs a little does not reserve 16 MiB of the Vita's ~330 MiB user
 * budget up front, while still keeping the number of kernel objects small
 * (an unknown but certainly finite resource) and — importantly for ARM —
 * keeping every code address within one slab inside the +/-32 MiB range of a
 * single B/BL instruction, so Mono's near-call fast path keeps working. */
#define VITA_CODE_SLAB_SIZE (4u * 1024u * 1024u)

/* The first slab prefers 4 MiB. Later slabs use the request rounded up to
 * whole MiB, avoiding unused code capacity when entering large rooms.
 * The first allocation also retries this size if its preferred block fails. */

/* Hard ceiling on total JIT code. A runaway JIT on a 512 MiB console must
 * fail with a clear message rather than starve FNA3D's texture pool. 12
 * slabs hold at most 48 MiB, more than a full-game Celeste JIT working set
 * and still within the +/-32 MiB branch range concern only *within* a slab
 * (cross-slab calls go through Mono's existing far-call thunks). */
#define VITA_CODE_MAX_SLABS 12

/* Must be called once before any other function here, from monovita_run().
 * Opens the VM domain. Returns 0 on success, negative on failure — and on
 * failure the JIT genuinely cannot work, so the caller must fall back to the
 * interpreter (see monovita_set_interp_mode) or abort. It does NOT pretend to
 * succeed. */
int vita_codeman_init (void);

/* Closes the VM domain and frees every slab. After this, any JITted code
 * still referenced is both non-executable and unmapped. Only safe at
 * shutdown. */
void vita_codeman_shutdown (void);

/* Allocate `size` bytes of writable+executable memory.
 *
 * `preferred` mirrors mono_valloc()'s address hint, which mono-codeman.c uses
 * to try to place a new chunk immediately after the previous one so ARM
 * relative branches stay in range. We honour it: if `preferred` points into a
 * slab and the pages there are free, that exact address is returned.
 * Otherwise we return the first fit anywhere.
 *
 * Returns NULL on exhaustion (never a fake pointer). Memory is zeroed. */
void *vita_codeman_alloc (void *preferred, size_t size);

/* Release a region previously returned by vita_codeman_alloc. `size` must be
 * the size that was requested; mono-codeman.c always passes it back. */
void vita_codeman_free (void *ptr, size_t size);
void *vita_codeman_alloc_image (size_t size, const char *tag);

/* True if `ptr` lies in any slab. Used by vita_mmap's munmap to route frees
 * and by the crash reporter to say "this PC was in JIT code". */
int vita_codeman_owns (const void *ptr);
int vita_codeman_is_aot_image (const void *ptr);

/* Flush D-cache to memory and invalidate I-cache for [ptr, ptr+size).
 * This is what mono_arch_flush_icache() must call on this platform.
 * Safe to call with a range that spans slabs. A range that is not in any slab
 * is a bug in the caller and is reported, not ignored. */
void vita_codeman_flush_icache (void *ptr, size_t size);

/* Bracket a code write. Currently these only maintain a nesting counter,
 * because the domain is held open for the process lifetime (see the header
 * comment). They are the hook point if that policy has to change. */
void vita_codeman_begin_write (void);
void vita_codeman_end_write (void);

/* One non-blocking attempt at the code-write lock; 1 when this thread holds it.
 * Recursive by owner. The waiting policy lives in vita_thread.c, which has to
 * poll a safepoint rather than block -- see vita_thread_gc_safe_code_lock. */
int vita_codeman_try_write_lock (void);

/* Where the current holder acquired the write lock (a return address, symbolise with
 * addr2line against the .velf), how long ago in microseconds, and the nesting depth at
 * the moment of acquisition. Depth 0 at acquire plus a long age is the signature of a
 * bracket leaked by a longjmp out of an emitter, as opposed to one legitimately held
 * across something slow. */
void vita_codeman_write_acquire_site (unsigned int *out_site, unsigned int *out_age_us,
                                     int *out_depth_at_acquire);

/* Which holder has the write bracket: "flush ...", "alloc ...", "patch" or "none".
 * Readable straight out of the log, unlike the return address. */
const char *vita_codeman_write_phase (void);

/* Age of the CURRENT phase in microseconds, and the byte count of a flush in progress.
 * Distinguishes "the sync is slow" from "the emission window is long". */
void vita_codeman_write_phase_detail (unsigned int *out_age_us,
                                     unsigned int *out_flush_bytes);

/* Release this thread's write bracket because Mono is about to longjmp past it.
 * Called from mono_restore_context; see the definition for why that is the right
 * place and why it is safe. */
void vita_codeman_release_if_unwinding (void);

/* Bytes reserved in slabs, bytes handed out, number of slabs. For the debug
 * overlay and for honest reporting of JIT memory cost. */
void vita_codeman_stats (size_t *out_reserved, size_t *out_used, int *out_slabs);

/* State of the code-write bracket: recursion depth, how many threads are queued
 * behind it, and the SceUID of the holder (0 when free). For diagnosing a hang:
 * a non-zero owner with waiters and no forward progress means the bracket is
 * the thing wedged. */
void vita_codeman_write_state (int *out_nesting, int *out_waiters,
                               unsigned int *out_owner);

#ifdef __cplusplus
}
#endif

/* The thread holding the code-write bracket, and a way to break it open.
 *
 * Needed because Mono's longjmp-based unwinding skips the cleanup handler that
 * would release the bracket, so an exception thrown inside a code emitter leaks it
 * and wedges every later writer. See vita_thread_gc_safe_code_lock. */
unsigned int vita_thread_code_lock_owner (void);
void         vita_thread_code_lock_force_release (void);

#endif /* MONOVITA_VITA_CODEMAN_H */
