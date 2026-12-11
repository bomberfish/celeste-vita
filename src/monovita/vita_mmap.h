/* vita_mmap.h — virtual-memory emulation for Mono on PS Vita.
 *
 * The Vita has no <sys/mman.h>: newlib for arm-vita-eabi ships no mmap,
 * munmap, mprotect or madvise, and the kernel exposes no way to change the
 * protection of an already-mapped page. What it does expose is
 * sceKernelAllocMemBlock(), which hands back a fresh, page-aligned,
 * read+write mapping of a given size, and sceKernelFreeMemBlock().
 *
 * That is a *coarse* allocator: one syscall, one region, freed as a whole.
 * Mono's mono/utils/mono-mmap.c wants something finer:
 *
 *    mono_valloc      (addr, length, flags, type)  -> reserve/commit
 *    mono_valloc_aligned (length, alignment, ...)  -> SGen nursery/blocks
 *    mono_vfree       (addr, length, type)         -> release, possibly a
 *                                                    *sub-range* of a map
 *    mono_mprotect    (addr, length, flags)        -> change protection
 *    mono_setmmapjit  (bool)                       -> hint only
 *
 * This file provides the POSIX-shaped primitives (vita_mmap/vita_munmap/
 * vita_mprotect/vita_madvise) that mono-mmap.c's HAVE_MMAP path is compiled
 * against, backed by memblocks plus a bookkeeping table so that
 * partial-range munmap and per-range protection *accounting* work.
 *
 * IMPORTANT HONESTY NOTE, read before trusting this layer:
 *
 *  - Protection changes are BOOKKEEPING ONLY for data memory. The kernel
 *    gives us R+W pages and there is no user-mode API to revoke W or add X
 *    on an ordinary memblock. So vita_mprotect() records the requested
 *    protection and returns success, but the hardware permissions do not
 *    change. Consequences, all of which are real and are listed in
 *    docs/mono-port.md:
 *      * PROT_NONE guard pages do not trap. SGen's guard pages around the
 *        nursery become inert; a runaway write corrupts instead of faulting.
 *      * Mono's stack-overflow guard page (mono_setup_altstack) cannot work.
 *        We build --without-sigaltstack and rely on explicit stack-bound
 *        checks in vita_thread.c instead.
 *      * W^X for JIT code is not enforceable; see vita_codeman.c, which uses
 *        the separate VM-domain API to get genuinely executable memory.
 *    Anything that depends on a *fault* rather than on the recorded value
 *    must not be enabled. vita_mprotect() deliberately refuses (returns -1,
 *    ENOSYS) an attempt to ADD execute permission to an existing mapping, so
 *    a caller cannot silently believe it got W^X. (Nothing in Mono 6.12 does
 *    this: mono_codeman_enable_write/disable_write are no-ops outside
 *    macOS 11+, where they call pthread_jit_write_protect_np.)
 *
 *  - MAP_FIXED at a caller-chosen address is not supported. There is no way
 *    to ask the kernel for a specific VA. Requests with a non-NULL hint are
 *    served at whatever address we get; requests with MAP_FIXED fail loudly.
 *
 * Everything here is thread-safe: the range table is guarded by a Vita
 * mutex, because SGen and the JIT allocate from multiple threads.
 */

#ifndef MONOVITA_VITA_MMAP_H
#define MONOVITA_VITA_MMAP_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

/* --- POSIX-compatible constants ---------------------------------------
 * Named and valued to match Linux so that Mono's mono-mmap.c, which does
 * `if (flags & MONO_MMAP_READ) prot |= PROT_READ;` etc., needs no change.
 */
#define VITA_PROT_NONE   0x0
#define VITA_PROT_READ   0x1
#define VITA_PROT_WRITE  0x2
#define VITA_PROT_EXEC   0x4

#define VITA_MAP_SHARED    0x01
#define VITA_MAP_PRIVATE   0x02
#define VITA_MAP_FIXED     0x10
#define VITA_MAP_ANONYMOUS 0x20
#define VITA_MAP_ANON      VITA_MAP_ANONYMOUS
#define VITA_MAP_32BIT     0x40  /* accepted and ignored: we are 32-bit */
#define VITA_MAP_NORESERVE 0x4000

#define VITA_MAP_FAILED ((void *) -1)

/* madvise() advice values Mono actually passes. */
#define VITA_MADV_NORMAL     0
#define VITA_MADV_DONTNEED   4
#define VITA_MADV_FREE       8
#define VITA_MADV_HUGEPAGE  14

/* The Vita's MMU page size, and the granularity sceKernelAllocMemBlock
 * enforces for SCE_KERNEL_MEMBLOCK_TYPE_USER_RW. Allocations are rounded up
 * to this; anything smaller still costs a whole page. */
#define VITA_PAGE_SIZE 4096u

/* sceKernelAllocMemBlock for USER_RW requires the size to be a multiple of
 * 4 KiB. Some memblock types demand 256 KiB or 1 MiB; USER_RW does not, and
 * we deliberately do not use those types for the general heap because the
 * rounding waste would be severe for SGen's many small maps. */

/* --- the POSIX-shaped surface ---------------------------------------- */

/* Reserve/commit `length` bytes. `addr` is a hint and is ignored unless
 * VITA_MAP_FIXED is set, in which case the call fails (ENOSYS) rather than
 * quietly returning a different address — a silently-relocated MAP_FIXED
 * corrupts whoever relied on it.
 *
 * VITA_PROT_EXEC is honoured, but not by this allocator: it is forwarded to
 * vita_codeman_alloc() (VM-domain memory) and `addr` is passed on as the
 * placement hint. vita_munmap() routes such addresses back to
 * vita_codeman_free(). This is deliberate — it is what lets Mono's two
 * executable-memory paths (mono-codeman.c:136 codechunk_valloc, and
 * dlmalloc.c:1316 CALL_MMAP for dynamic methods — both of which reach
 * mono_valloc() and hence mmap()) work with no patch to the Mono tree.
 *
 * Returns VITA_MAP_FAILED and sets errno on failure. Memory is zeroed:
 * sceKernelAllocMemBlock does not guarantee this, so we memset, because
 * SGen assumes fresh pages read as zero. */
void *vita_mmap (void *addr, size_t length, int prot, int flags, int fd, off_t offset);
/* Anonymous, non-executable mapping with kernel-provided alignment. */
void *vita_mmap_aligned (size_t length, size_t alignment, int prot);

/* Unmap [addr, addr+length). Handles four cases:
 *   1. the last live part of a tracked range -> free the memblock
 *   2. a prefix/suffix/interior sub-range    -> remove it from the range's
 *      live set and keep the memblock alive (we cannot partially free a
 *      memblock), i.e. the address space is retained but marked unused
 *   3. an address inside a JIT slab          -> vita_codeman_free()
 *   4. an otherwise untracked address        -> -1/EINVAL
 * Case 2 holds physical memory by design; see mono_valloc_aligned's
 * over-allocate-then-trim idiom. The block is returned as soon as its live set
 * empties, so a caller that frees a region in pieces does get it back -- which
 * is what SGen does with major heap sections. vita_mmap_stats() reports what is
 * held but unused.
 *
 * -1/ENOSYS if the cut would need more live spans than an entry can hold; the
 * live set is then unchanged and the memory stays mapped.
 * vita_mmap_refused_splits() counts those. */
int vita_munmap (void *addr, size_t length);

/* Record a protection change. See the honesty note at the top: this does
 * not alter hardware permissions for data pages. Returns 0 if the request
 * is representable, -1/ENOSYS if VITA_PROT_EXEC was requested (use
 * vita_codeman.h for executable memory). */
int vita_mprotect (void *addr, size_t length, int prot);

/* Accepted, and a no-op except for VITA_MADV_DONTNEED/VITA_MADV_FREE on a
 * whole tracked range, which zeroes the pages so the "you will read zeroes
 * back" half of the POSIX contract holds. Always returns 0: madvise is
 * advisory, and failing it makes SGen abort for no reason. */
int vita_madvise (void *addr, size_t length, int advice);

/* Page size, for mono_pagesize(). */
int vita_getpagesize (void);

/* --- extras Mono's mono-mmap.c needs --------------------------------- */

/* Number of bytes currently committed through vita_mmap, and bytes lost to
 * partial-munmap slack. Wired to mono_runtime_resource_limit reporting and
 * to the on-screen debug overlay; also the honest answer to "how much did
 * the emulation cost us". */
void vita_mmap_stats (size_t *out_committed, size_t *out_wasted, int *out_blocks);

/* How many partial unmaps were declined because an entry ran out of live spans.
 * Nonzero means memory the runtime released is being held for the life of the
 * process, so it belongs in the status line rather than only in the log. */
size_t vita_mmap_refused_splits (void);

/* Called once from monovita_run() before any allocation. Sets up the range
 * table mutex. Safe to call twice. Returns 0 on success. */
int vita_mmap_init (void);

/* Query whether `addr` lies inside any range we handed out. Used by
 * vita_thread.c to sanity-check stack bounds and by the crash handler to
 * label addresses. */
int vita_mmap_owns (const void *addr);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_VITA_MMAP_H */
