/* src/monovita/include/sys/mman.h — shim <sys/mman.h> for arm-vita-eabi.
 *
 * WHY THIS FILE EXISTS AND WHY IT IS A HEADER, NOT A PATCH
 * -------------------------------------------------------
 * mono/utils/mono-mmap.c does
 *
 *     #ifndef HOST_WIN32
 *     ...
 *     #include <sys/mman.h>
 *
 * *unconditionally* — the include is NOT guarded by HAVE_MMAP. vitasdk's
 * newlib ships no <sys/mman.h> at all, so mono-mmap.c cannot even be
 * preprocessed on this target. The same is true of mono-threads-posix.c and
 * a handful of others.
 *
 * Two ways to fix that: patch every #include in the Mono tree, or put a
 * <sys/mman.h> on the include path ahead of newlib's (nonexistent) one. The
 * second is one file, needs no patch, and cannot drift out of sync with
 * upstream — so that is what we do. scripts/build-mono.sh puts
 * src/monovita/include on CPPFLAGS.
 *
 * The second, more important reason to define HAVE_MMAP and provide real
 * mmap()/munmap()/mprotect() rather than letting Mono fall back to its
 * "dummy malloc-based implementation":
 *
 *     void* mono_valloc (void *addr, size_t length, int flags, ...)
 *     {
 *             g_assert (addr == NULL);          <-- mono-mmap.c:497
 *
 * The malloc fallback *asserts* that the address hint is NULL, and
 * mono/utils/mono-codeman.c:136 calls
 *
 *     mono_valloc (preferred, size, MONO_PROT_RWX | ARCH_MAP_FLAGS, ...)
 *
 * with a non-NULL `preferred` on every code-chunk growth after the first.
 * So the fallback path aborts the runtime as soon as the JIT needs a second
 * chunk. HAVE_MMAP is therefore not optional for a JIT-enabled build.
 *
 * A third consequence, relied upon in mono/metadata/image.c:1558: the
 * fileio fallback for assembly loading is itself gated on
 * `#if defined(HAVE_MMAP) && !defined (HOST_WIN32)`. Defining HAVE_MMAP
 * keeps that safety net compiled in.
 *
 * The values below deliberately match Linux/asm-generic so that
 * prot_from_flags() in mono-mmap.c needs no adjustment.
 *
 * All of these are thin renames of the vita_* functions in vita_mmap.c;
 * see vita_mmap.h for the semantics and, importantly, for the list of
 * places where the emulation is weaker than POSIX (mprotect is bookkeeping
 * only, MAP_FIXED is refused, PROT_NONE guard pages do not trap).
 */

#ifndef MONOVITA_SHIM_SYS_MMAN_H
#define MONOVITA_SHIM_SYS_MMAN_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PROT_NONE   0x0
#define PROT_READ   0x1
#define PROT_WRITE  0x2
#define PROT_EXEC   0x4

#define MAP_SHARED    0x01
#define MAP_PRIVATE   0x02
#define MAP_FIXED     0x10
#define MAP_ANONYMOUS 0x20
#define MAP_ANON      MAP_ANONYMOUS
#define MAP_32BIT     0x40
#define MAP_NORESERVE 0x4000

#define MAP_FAILED ((void *) -1)

#define MADV_NORMAL     0
#define MADV_RANDOM     1
#define MADV_SEQUENTIAL 2
#define MADV_WILLNEED   3
#define MADV_DONTNEED   4
#define MADV_FREE       8
#define MADV_HUGEPAGE  14

/* mono-mmap.c calls these by their POSIX names. vita_mmap.c defines them as
 * real (non-inline, non-weak) symbols so that the Mono objects link against
 * libmonovita.a without any -D renaming games. */
void *mmap (void *addr, size_t length, int prot, int flags, int fd, off_t offset);
void *vita_mmap_aligned (size_t length, size_t alignment, int prot);
int   munmap (void *addr, size_t length);
int   mprotect (void *addr, size_t length, int prot);
int   madvise (void *addr, size_t length, int advice);

/* Some Mono paths (and glib's gutils) reach for these. */
int   msync (void *addr, size_t length, int flags);
#define MS_ASYNC      1
#define MS_INVALIDATE 2
#define MS_SYNC       4

int   mlock (const void *addr, size_t len);
int   munlock (const void *addr, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_SHIM_SYS_MMAN_H */
