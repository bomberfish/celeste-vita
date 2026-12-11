/* vita_mmap.c — see vita_mmap.h for the contract and the honesty notes.
 *
 * Design in one paragraph: every vita_mmap() call allocates one
 * sceKernelAllocMemBlock of the rounded-up size and records
 * {base, size, uid, prot, live[]} in a flat table. A memblock cannot be
 * partially freed, so each entry carries the set of sub-ranges still
 * considered mapped, and munmap subtracts from that set: the block goes back
 * to the kernel when the set becomes empty, which may be after one whole-range
 * unmap or after many small ones. A flat table with a linear scan is fine here:
 * SGen holds on the order of tens to a few hundred maps, and the table is only
 * touched on map/unmap, never on the allocation fast path.
 *
 * The live set used to be a single [live_lo, live_hi) window, which can express
 * the "over-allocate, then trim the alignment slack" idiom in Mono's
 * mono_valloc_aligned() -- a prefix cut and a suffix cut -- and nothing else. An
 * unmap of the middle of a block was refused with ENOSYS on the stated grounds
 * that no Mono caller needed it. That was true of every caller reached during
 * startup, which is as far as this had been exercised when it was written; it is
 * not true of the collector. A minute of gameplay refused 89 of them, each a
 * distinct 64 KiB or 128 KiB piece of a larger block -- SGen releasing sections
 * one at a time. Refusing them cost more than the bookkeeping: because the
 * pieces never came out of the window, the block never became empty, so a region
 * SGen had released in full was held for the life of the process.
 */

#include "vita_mmap.h"
#include "vita_codeman.h"
#include "vita_span.h"

#include <errno.h>
#include "mono_boot.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <sys/mman.h>   /* our own shim: src/monovita/include/sys/mman.h */

#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>

/* Hard cap on tracked ranges. SGen with a 4 MiB nursery and the default
 * major collector holds well under 64 live maps; the JIT code manager does
 * not come through here at all (see vita_codeman.c). 256 leaves ample room
 * and keeps the table a fixed ~22 KiB of BSS, which matters because this
 * allocator must work before any heap exists. */
#define VITA_MMAP_MAX_RANGES 256

/* Return an emptied block to the kernel? YES. The experiment below is settled.
 *
 * This is the one behaviour the span set added: before it existed, a block
 * released in pieces never reached an empty live set and so was never freed. On
 * hardware that path fires constantly -- SGen returns blocks of 4 KiB up to 4.6 MiB
 * throughout startup -- while a 55-second emulator run under load freed not one, so
 * every emulator result that made this look safe exercised none of it.
 *
 * Two hardware coredumps then faulted in the same place, inside SGen's own sweep
 * (sweep_block_for_size, sgen-marksweep.c:1435, called from sweep_block), which is
 * precisely the shape vita_span.h's header warns about: memory handed back while
 * the collector still walks it.
 *
 * RESULT: this layer is NOT the cause. With it set to 0 -- all tracking kept, no
 * block ever returned, confirmed by the absence of any "returning block" line --
 * the same fault reproduced in the same place. So freeing emptied blocks is
 * exonerated and stays on; holding every block for the life of the process is not
 * affordable on a ~145 MiB partition anyway.
 *
 * Keep the switch. It cost one build and one run to clear a whole subsystem, and
 * the next memory-corruption suspicion will want the same lever. */
#define VITA_MMAP_RETURN_EMPTY_BLOCKS 1

/* Zero pages on MADV_DONTNEED / MADV_FREE? YES. Read the result below before
 * changing it.
 *
 * This is the last thing in this layer that can still WRITE to memory the
 * collector owns. The free path was cleared by test (nothing was ever unmapped and
 * the fault reproduced), which rules out corruption by unmapping -- but zeroing was
 * still active in that run.
 *
 * The symptom fits it. The fault is in sweep_block_for_size at
 * sgen-marksweep.c:1435, where the object being examined does not belong to the
 * block; a corrupt MSBlockInfo -- a garbage obj_size in particular -- makes the walk
 * run straight past the block's mark words. Zeroing a range SGen still has live
 * structure in would do exactly that.
 *
 * Setting this to 0 makes madvise a pure no-op, which is a DEVIATION FROM POSIX:
 * MADV_DONTNEED promises subsequent reads see zeroes, and SGen assumes fresh pages
 * read as zero. So it is a diagnostic, not a candidate fix.
 *
 * RESULT, stated carefully because it is weaker than it first looked. The run with
 * this at 0 faulted identically -- but it also logged NOT ONE skipped zeroing,
 * meaning madvise was never called with DONTNEED/FREE on a tracked range at all.
 * So the path was never exercised rather than exercised and exonerated. What that
 * does establish is that zeroing is not NECESSARY for the fault: a run in which no
 * page was ever zeroed still crashed in the same place. It does not establish that
 * zeroing is harmless when it does happen.
 *
 * The wider point is that this whole layer is now cleared as a NECESSARY condition:
 * the fault reproduces with nothing unmapped, nothing zeroed and no allocation
 * failure. Something else is corrupting SGen's block structure, or SGen is being
 * run in a state it does not expect. */
#define VITA_MMAP_ZERO_ON_DONTNEED 1

typedef struct {
	unsigned char  *base;     /* memblock base as returned by the kernel   */
	size_t          size;     /* rounded-up memblock size                  */
	size_t          reqSize;  /* size the CALLER asked for, before rounding */
	SceUID          uid;      /* memblock uid, or -1 for a free slot       */
	int             prot;     /* last protection *requested* (bookkeeping) */
	vita_span_set_t live;     /* empty means the block was released        */
} vita_range_t;

static vita_range_t  g_ranges[VITA_MMAP_MAX_RANGES];
static int           g_range_count;      /* high-water mark, not live count */
static SceUID        g_lock = -1;
static int           g_inited;

static size_t g_committed;   /* sum of live memblock sizes                */
static size_t g_live;        /* sum of bytes still inside a live span     */
static size_t g_refused;     /* splits declined for want of a span slot   */
static unsigned int g_roundLost;   /* live bytes erased by page rounding  */
static unsigned int g_roundEvents; /* how many times that happened        */

/* ---------------------------------------------------------------------- */

static inline size_t
round_up_page (size_t n)
{
	return (n + (VITA_PAGE_SIZE - 1)) & ~(size_t) (VITA_PAGE_SIZE - 1);
}

/* Implemented in vita_thread.c: this file cannot include Mono's internal headers,
 * and the safepoint poll needs them. */
extern void vita_thread_gc_safe_mutex_lock (SceUID mutex);

static void
lock (void)
{
	/* NOT sceKernelLockMutex, for the same reason the code manager's mutex is not.
	 *
	 * A thread parked in sceKernelLockMutex is GC-unsafe and not at a safepoint, so
	 * stop-the-world cannot complete while it waits. This mutex is reached from
	 * inside the JIT code-write bracket -- the code manager allocates through this
	 * layer -- so a thread can hold the bracket, block here, and deadlock the
	 * collector.
	 *
	 * MEASURED, AND THE SECOND HALF OF THE SAME BUG. Making the codeman's own mutex
	 * suspendable was not enough: the next run still logged
	 *
	 *     code-write lock owner 0x4002045D is STILL ALIVE (status 0x8, prio 159)
	 *     after 5s with a bracket open
	 *
	 * and the crash that followed was again a fault inside JIT-generated code
	 * (pc=0x83588a74), because the five-second takeover hands a second writer into
	 * memory the first is still emitting. Fixing one of the two blocking mutexes just
	 * moved the stall to the other. */
	if (g_lock >= 0)
		vita_thread_gc_safe_mutex_lock (g_lock);
}

static void
unlock (void)
{
	if (g_lock >= 0)
		sceKernelUnlockMutex (g_lock, 1);
}

int
vita_mmap_init (void)
{
	if (g_inited)
		return 0;

	/* Recursive so that a future vita_munmap() called from inside a
	 * callback cannot self-deadlock. SCE_KERNEL_MUTEX_ATTR_RECURSIVE is
	 * 0x02; spelled numerically because the constant's name has moved
	 * between vitasdk header revisions. */
	g_lock = sceKernelCreateMutex ("monovita_mmap", 0x02, 0, NULL);
	if (g_lock < 0) {
		/* Without the lock we would corrupt the table under SGen's
		 * threads. There is no safe degraded mode. */
		monovita_logf ("monovita: sceKernelCreateMutex failed: 0x%08X",
		         (unsigned) g_lock);
		return -1;
	}

	memset (g_ranges, 0, sizeof (g_ranges));
	for (int i = 0; i < VITA_MMAP_MAX_RANGES; i++)
		g_ranges[i].uid = -1;
	g_range_count = 0;
	g_committed = 0;
	g_live = 0;
	g_refused = 0;
	g_inited = 1;
	return 0;
}

/* Caller must hold the lock. */
static vita_range_t *
find_range_locked (const void *addr)
{
	const unsigned char *p = (const unsigned char *) addr;
	for (int i = 0; i < g_range_count; i++) {
		vita_range_t *r = &g_ranges[i];
		if (r->uid < 0)
			continue;
		if (p >= r->base && p < r->base + r->size)
			return r;
	}
	return NULL;
}

/* Caller must hold the lock. */
static vita_range_t *
alloc_slot_locked (void)
{
	for (int i = 0; i < g_range_count; i++)
		/* -2 belongs to a caller currently allocating outside this lock. */
		if (g_ranges[i].uid == -1)
			return &g_ranges[i];
	if (g_range_count < VITA_MMAP_MAX_RANGES)
		return &g_ranges[g_range_count++];
	return NULL;
}

/* ---------------------------------------------------------------------- */

/* Optional tracing of every mapping.
 *
 * SGen reserves its heap through this layer during Mono's GC init, which runs
 * inside mono_jit_init_version before Mono's own logger produces anything. If
 * startup hangs in there, the last mapping printed is the only clue about which
 * request it was. Off unless MONOVITA_TRACE_MMAP is defined, because SGen makes
 * a lot of these and each line is a synchronous file write. */
/* Off now. It did its job -- it showed mscorlib being mapped successfully, which
 * ruled this layer out of the startup failure -- and every line is a synchronous
 * write to the memory card. Define it to bring the tracing back. */
#if 0
#define MONOVITA_TRACE_MMAP 1
#endif

#ifdef MONOVITA_TRACE_MMAP
#define MMAP_TRACE(...) monovita_logf ("vita_mmap: " __VA_ARGS__)
#else
#define MMAP_TRACE(...) do { } while (0)
#endif

static void *
vita_mmap_impl (void *addr, size_t length, int prot, int flags, int fd, off_t offset, size_t alignment)
{
	if (!g_inited && vita_mmap_init () != 0) {
		errno = ENOMEM;
		return VITA_MAP_FAILED;
	}

	if (length == 0 || length > SIZE_MAX - (VITA_PAGE_SIZE - 1)) {
		errno = EINVAL;
		return VITA_MAP_FAILED;
	}

	/* File-backed mappings: there is no page cache we can hook and sceIoRead
	 * cannot be made lazy, so a lazy mmap is impossible. But the only
	 * file-backed mapping Mono actually needs is the one in
	 * mono/metadata/image.c:1557, which maps a whole assembly
	 * MONO_MMAP_READ|MONO_MMAP_PRIVATE at offset 0 and never writes to it.
	 * For a read-only private mapping of the entire file, "eagerly read the
	 * bytes into anonymous memory" is not an approximation — it is
	 * observationally identical. So we implement exactly that, and refuse
	 * anything else.
	 *
	 * We do this rather than leaning on Mono's own mono_file_map_fileio()
	 * fallback (which is compiled in, and remains our safety net) because
	 * fileio uses malloc: on newlib the malloc arena is a fixed sbrk pool
	 * shared with everything else, and pulling a 2.5 MiB Celeste.exe plus
	 * ~10 MiB of BCL assemblies through it fragments the one heap that the
	 * managed allocator also depends on. A memblock keeps assembly images
	 * out of the C heap entirely, which on a 340 MiB budget matters. */
	if (fd >= 0) {
		if (prot & VITA_PROT_WRITE) {
			/* A writable file mapping would need write-back on unmap,
			 * which we do not implement. Do not pretend. */
			errno = ENOSYS;
			return VITA_MAP_FAILED;
		}
		if (flags & VITA_MAP_SHARED) {
			/* MAP_SHARED means other processes see our writes and we see
			 * theirs. Unimplementable here, and silently downgrading it to
			 * PRIVATE would corrupt whoever relied on the sharing. */
			errno = ENOSYS;
			return VITA_MAP_FAILED;
		}
	}

	/* MAP_FIXED cannot be honoured: there is no user-mode API to place a
	 * memblock at a chosen VA. Returning a different address would silently
	 * break the caller's invariant, so refuse. */
	if (flags & VITA_MAP_FIXED) {
		errno = ENOSYS;
		return VITA_MAP_FAILED;
	}

	/* Executable mappings are served from the VM domain, not from an
	 * ordinary memblock — plain USER_RW memory has no X bit and no user-mode
	 * API can add one.
	 *
	 * Delegating here (rather than making Mono call vita_codeman_alloc
	 * directly) is what lets this port carry NO patch for JIT memory. Both
	 * of Mono's executable-memory paths end up in mono_valloc(), which is a
	 * wrapper over mmap(), which is us:
	 *
	 *   mono/utils/mono-codeman.c:136  codechunk_valloc()  -> the JIT proper
	 *   mono/utils/dlmalloc.c:1316     CALL_MMAP()         -> dynamic methods
	 *
	 * `addr` is forwarded as the placement hint: mono-codeman.c uses it to
	 * pack chunks contiguously so ARM B/BL stays in range. */
	if (prot & VITA_PROT_EXEC) {
		if (fd >= 0) {
			/* Executing straight out of a file mapping is not something we
			 * can offer, and no Mono path asks for it. */
			errno = ENODEV;
			return VITA_MAP_FAILED;
		}
		void *code = vita_codeman_alloc (addr, length);
		if (!code) {
			errno = ENOMEM;
			return VITA_MAP_FAILED;
		}
		return code;
	}

	size_t sz = round_up_page (length);

	lock ();
	vita_range_t *slot = alloc_slot_locked ();
	if (!slot) {
		unlock ();
		monovita_logf ("monovita: vita_mmap: range table full (%d entries). "
		         "Raise VITA_MMAP_MAX_RANGES.\n", VITA_MMAP_MAX_RANGES);
		errno = ENOMEM;
		return VITA_MAP_FAILED;
	}
	/* Claim the slot before dropping the lock for the syscall. */
	slot->uid = -2; /* -2 = reserved, not yet valid */
	unlock ();

	/* USER_RW: cacheable, read+write, plain main memory. Not
	 * MAIN_GAME_RW: that pool is a fixed partition sized by the SFO's
	 * ATTRIBUTE2 and is better left for FNA3D's textures. Not NC_RW: SGen
	 * scans the heap constantly and uncached reads would be catastrophic. */
	SceKernelAllocMemBlockOpt options;
	memset (&options, 0, sizeof (options));
	options.size = sizeof (options);
	options.attr = 4; /* SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT */
	options.alignment = alignment;
	SceUID uid = sceKernelAllocMemBlock ("monovita_heap",
	                                     SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
	                                     (SceSize) sz,
	                                     alignment > VITA_PAGE_SIZE ? &options : NULL);
	if (uid < 0) {
		/* Say so. This was silent, which is the worst possible place for it.
		 *
		 * A failure here returns MAP_FAILED and Mono's callers are not uniformly
		 * careful with it: SGen taking a null block and then walking it is
		 * exactly the shape of the hardware fault under investigation
		 * (sweep_block_for_size, sgen-marksweep.c:1435). So "did an allocation
		 * fail just before the crash" is the question, and nothing in the log
		 * could answer it.
		 *
		 * Bounded, because if the partition is full this will fire repeatedly and
		 * the first few carry all the information. The free figures come from the
		 * kernel so the log shows the budget at the moment of failure, not an
		 * inference about it. */
		static unsigned int failures;

		failures += 1;
		if (failures <= 8) {
			SceKernelFreeMemorySizeInfo fm;
			fm.size = sizeof (fm);
			if (sceKernelGetFreeMemorySize (&fm) == 0)
				monovita_logf ("monovita: vita_mmap: sceKernelAllocMemBlock(%lu "
				               "bytes) FAILED 0x%08X -- free USER_RW %dK, "
				               "CDRAM %dK, phycont %dK (failure #%u)",
				               (unsigned long) sz, (unsigned) uid,
				               (int) (fm.size_user / 1024),
				               (int) (fm.size_cdram / 1024),
				               (int) (fm.size_phycont / 1024), failures);
			else
				monovita_logf ("monovita: vita_mmap: sceKernelAllocMemBlock(%lu "
				               "bytes) FAILED 0x%08X (failure #%u)",
				               (unsigned long) sz, (unsigned) uid, failures);
		}

		lock ();
		slot->uid = -1;
		unlock ();
		errno = ENOMEM;
		return VITA_MAP_FAILED;
	}

	void *base = NULL;
	int rc = sceKernelGetMemBlockBase (uid, &base);
	if (rc < 0 || base == NULL ||
	    (alignment > VITA_PAGE_SIZE && ((uintptr_t) base & (alignment - 1)) != 0)) {
		sceKernelFreeMemBlock (uid);
		lock ();
		slot->uid = -1;
		unlock ();
		errno = ENOMEM;
		return VITA_MAP_FAILED;
	}

	/* POSIX anonymous mappings read as zero and SGen relies on it (a fresh
	 * card/block is assumed clear). sceKernelAllocMemBlock makes no such
	 * promise, so pay for the memset. */
	memset (base, 0, sz);

	/* Eager fill for the file-backed case. Note we deliberately do NOT
	 * restore-and-reuse the fd's own file position with a single lseek at
	 * the end: mono_file_map()'s caller closes the fd immediately
	 * afterwards (image.c calls mono_file_map_close right after), but
	 * mono_file_map_fileio does preserve it, so we match that behaviour to
	 * stay a drop-in replacement. */
	if (fd >= 0) {
		off_t saved = lseek (fd, 0, SEEK_CUR);
		if (saved == (off_t) -1 || lseek (fd, offset, SEEK_SET) != offset) {
			sceKernelFreeMemBlock (uid);
			lock ();
			slot->uid = -1;
			unlock ();
			errno = EINVAL;
			return VITA_MAP_FAILED;
		}
		size_t got = 0;
		while (got < length) {
			ssize_t n = read (fd, (unsigned char *) base + got, length - got);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (n == 0)
				break;          /* short file: leave the tail zeroed */
			got += (size_t) n;
		}
		lseek (fd, saved, SEEK_SET);
		if (got != length) {
			/* A partial read of an assembly image would produce a
			 * confusing "invalid metadata" error much later. Fail here. */
			monovita_logf ("monovita: vita_mmap: short read on fd %d: %lu of %lu bytes",
			         fd, (unsigned long) got, (unsigned long) length);
			sceKernelFreeMemBlock (uid);
			lock ();
			slot->uid = -1;
			unlock ();
			errno = EIO;
			return VITA_MAP_FAILED;
		}
	}

	lock ();
	slot->base    = (unsigned char *) base;
	slot->size    = sz;
	slot->reqSize = length;   /* unrounded: everything past this is padding */
	slot->uid     = uid;
	slot->prot    = prot;
	vita_span_reset (&slot->live, (uint32_t) sz);
	g_committed += sz;
	g_live += sz;
	unlock ();

	(void) addr; /* hint ignored, documented */
	return base;
}

int
vita_munmap (void *addr, size_t length)
{
	if (!addr || length == 0) {
		errno = EINVAL;
		return -1;
	}

	/* Executable allocations live in the code manager's slabs, not in the
	 * range table, so route them first. This is the counterpart of the
	 * VITA_PROT_EXEC branch in vita_mmap(): mono_vfree() and dlmalloc's
	 * CALL_MUNMAP both come through here. */
	if (vita_codeman_owns (addr)) {
		vita_codeman_free (addr, length);
		return 0;
	}

	unsigned char *p = (unsigned char *) addr;
	size_t sz = round_up_page (length);

	lock ();
	vita_range_t *r = find_range_locked (addr);
	if (!r) {
		unlock ();
		/* Mono unmaps things it did not get from us in a few paths
		 * (e.g. freeing a mapping that a failed init never made). Report
		 * the error rather than pretending. */
		errno = EINVAL;
		return -1;
	}

	size_t off = (size_t) (p - r->base);
	size_t end = off + sz;
	uint32_t before, after;

	/* Callers round lengths up to a page, so the last unmap of a block can run
	 * past its end. Clamp rather than reject: the intent is unambiguous. */
	if (end > r->size)
		end = r->size;

	/* DID ROUNDING ERASE BYTES THE CALLER DID NOT RELEASE?
	 *
	 * `sz` is round_up_page(length) while `off` is the raw offset, so an unmap of a
	 * length that is not a page multiple removes up to a page MORE than was asked
	 * for. If that surplus is still live and happens to be the last live span, the
	 * set reaches empty, the block goes back to the kernel, and the collector is
	 * left holding freed memory -- which is exactly the use-after-free this layer is
	 * warned about, and would fit the three corruption-shaped failures seen on
	 * hardware (a garbage TLS key, a fault inside a kernel call on a bad handle, and
	 * a thread in SGen's sweep_block).
	 *
	 * That is a hypothesis, not a finding, and this port has a bad record of acting
	 * on plausible mechanisms. So it reports itself instead: if the surplus was
	 * never live, the hypothesis is dead for the cost of one counter. */
	if (sz > length) {
		uint32_t surplusLo = (uint32_t) (off + length);
		uint32_t surplusHi = (uint32_t) end;
		uint32_t ownedHi;
		uint32_t lost;

		/* ONLY BYTES THE CALLER ACTUALLY OWNS COUNT.
		 *
		 * The first version of this check compared the surplus against the live
		 * span set and immediately "confirmed" a use-after-free on hardware:
		 *
		 *   page rounding released 512 LIVE byte(s) past the requested
		 *   [0x85280000+773632) in block [0x85280000,0x8533d000)
		 *
		 * It was wrong, and the block size gives it away: 773632 rounds up to
		 * exactly 774144, the whole block. vita_mmap rounds the allocation up and
		 * calls vita_span_reset with the ROUNDED size, so the tail of every block
		 * whose request was not a page multiple is marked live despite being
		 * padding the caller never received -- here, 512 bytes past the end of a
		 * 773632-byte assembly image. Releasing padding is correct, and POSIX
		 * munmap rounds up to whole pages anyway.
		 *
		 * The real question is whether rounding reaches bytes INSIDE the caller's
		 * own request, so the comparison is clipped to reqSize. */
		ownedHi = (uint32_t) r->reqSize;
		if (surplusHi > ownedHi)
			surplusHi = ownedHi;
		lost = vita_span_live_in (&r->live, surplusLo, surplusHi);

		if (lost != 0) {
			g_roundLost += lost;
			g_roundEvents += 1;
			if (g_roundEvents <= 4)
				monovita_logf ("monovita: vita_munmap: page rounding released %u "
				               "LIVE byte(s) past the requested [%p+%lu) in block "
				               "[%p,%p) -- possible use-after-free (%u event(s))",
				               lost, addr, (unsigned long) length,
				               (void *) r->base, (void *) (r->base + r->size),
				               g_roundEvents);
		}
	}

	before = vita_span_live_bytes (&r->live);
	if (vita_span_remove (&r->live, (uint32_t) off, (uint32_t) end) != 0) {
		g_refused += 1;
		unlock ();
		/* Only the first few, and then never again. This fires from the
		 * collector, so it is either rare or a flood, and a flood in the log
		 * costs more than it explains -- vita_mmap_refused_splits() carries the
		 * count for the runtime status line. */
		if (g_refused <= 3)
			monovita_logf ("monovita: vita_munmap: [%p+%lu) would split block "
			         "[%p,%p) past %d live spans; holding it\n",
			         addr, (unsigned long) sz,
			         (void *) r->base, (void *) (r->base + r->size),
			         VITA_MMAP_MAX_SPANS);
		errno = ENOSYS;
		return -1;
	}
	after = vita_span_live_bytes (&r->live);
	g_live -= (before - after);

	/* Nothing of the block is mapped any more, whether that took one unmap or
	 * twenty. This is the only path that returns memory to the system, and
	 * reaching it after a series of partial unmaps is the whole point of
	 * tracking spans rather than a single window. */
	if (r->live.n == 0 && VITA_MMAP_RETURN_EMPTY_BLOCKS) {
		/* Log every block actually returned to the kernel.
		 *
		 * This path is new -- before the span set existed, a block released in
		 * pieces never reached an empty set and so was never freed -- and it is the
		 * one place this layer can cause a use-after-free in the collector, which
		 * is the failure vita_span.h's header warns about. A hardware coredump
		 * caught a thread faulting in SGen's sweep_block, and "did a free happen
		 * just before that" is the difference between this layer being the cause
		 * and merely being nearby -- and a coredump taken today again had a thread
		 * inside sweep_block_for_size, so the correlation is still wanted.
		 *
		 * IT IS NOT RARE, THOUGH. This logged unconditionally on the stated
		 * reasoning that "a 55-second emulator run under load freed none at all".
		 * On hardware it fires **185 times during a single load** -- 51% of all
		 * load-time log lines -- and a log line costs 18-45 ms here. That is the
		 * emulator being more permissive than hardware yet again, this time by
		 * making a hot path look cold.
		 *
		 * So: the first few individually, because the first free is the one that
		 * matters, then a running summary. The diagnostic (are blocks being
		 * returned, how many, how much) survives; the 185 lines do not. */
		{
			static unsigned long freedCount;
			static unsigned long freedBytes;

			freedCount += 1;
			freedBytes += (unsigned long) r->size;
			if (freedCount <= 4 || (freedCount % 64) == 0)
			{
				monovita_logf ("monovita: vita_munmap: returning block [%p,%p) to "
				               "the kernel (%lu bytes, its live set is now empty) "
				               "-- %lu block(s), %lu KiB returned so far",
				               (void *) r->base, (void *) (r->base + r->size),
				               (unsigned long) r->size, freedCount,
				               freedBytes / 1024u);
			}
		}
		SceUID uid = r->uid;
		r->uid = -1;
		r->base = NULL;
		g_committed -= r->size;
		unlock ();
		sceKernelFreeMemBlock (uid);
		return 0;
	}

	unlock ();
	return 0;
}

int
vita_mprotect (void *addr, size_t length, int prot)
{
	(void) length;

	/* Never let a caller believe it obtained executable memory here. */
	if (prot & VITA_PROT_EXEC) {
		errno = ENOSYS;
		return -1;
	}

	lock ();
	vita_range_t *r = find_range_locked (addr);
	if (r)
		r->prot = prot;
	unlock ();

	if (!r) {
		errno = EINVAL;
		return -1;
	}

	/* Bookkeeping only — the MMU permissions are unchanged. This is the
	 * single largest semantic gap in the port; see vita_mmap.h and
	 * docs/mono-port.md. We return success because every Mono caller
	 * treats mprotect failure as fatal, and the alternative (abort) would
	 * make the runtime unusable for a guarantee it only needs for
	 * debugging aids. */
	return 0;
}

int
vita_madvise (void *addr, size_t length, int advice)
{
	if (advice != VITA_MADV_DONTNEED && advice != VITA_MADV_FREE)
		return 0;

	/* MADV_DONTNEED promises subsequent reads see zeroes. We can honour
	 * that literally, which is what SGen wants when it releases a block
	 * back to its own free list. */
	lock ();
	vita_range_t *r = find_range_locked (addr);
	if (r) {
		unsigned char *p = (unsigned char *) addr;
		size_t off = (size_t) (p - r->base);
		size_t end = off + length;
		if (end > r->size)
			end = r->size;
		if (end > off && VITA_MMAP_ZERO_ON_DONTNEED)
			memset (r->base + off, 0, end - off);
		if (end > off && !VITA_MMAP_ZERO_ON_DONTNEED) {
			static unsigned int skipped;
			skipped += 1;
			if (skipped <= 4)
				monovita_logf ("monovita: vita_madvise: NOT zeroing %lu bytes at "
				               "%p (VITA_MMAP_ZERO_ON_DONTNEED is 0, diagnostic "
				               "build) -- skip #%u",
				               (unsigned long) (end - off),
				               (void *) (r->base + off), skipped);
		}
	}
	unlock ();
	return 0;
}

int
vita_getpagesize (void)
{
	return (int) VITA_PAGE_SIZE;
}

int
vita_mmap_owns (const void *addr)
{
	lock ();
	int owned = find_range_locked (addr) != NULL;
	unlock ();
	return owned;
}

void
vita_mmap_stats (size_t *out_committed, size_t *out_wasted, int *out_blocks)
{
	lock ();
	if (out_committed)
		*out_committed = g_committed;
	if (out_wasted)
		/* Derived rather than accumulated: committed minus what is still
		 * inside a live span is the held-but-unused total by construction, so
		 * it cannot drift out of step with the table the way a separately
		 * maintained counter can. */
		*out_wasted = g_committed - g_live;
	if (out_blocks) {
		int n = 0;
		for (int i = 0; i < g_range_count; i++)
			if (g_ranges[i].uid >= 0)
				n++;
		*out_blocks = n;
	}
	unlock ();
}

size_t
vita_mmap_refused_splits (void)
{
	return g_refused;
}

/* ======================================================================
 * POSIX-named entry points.
 *
 * mono/utils/mono-mmap.c calls mmap/munmap/mprotect/madvise by their POSIX
 * names, and our src/monovita/include/sys/mman.h shim declares them. We
 * define them here as real symbols so the Mono objects resolve against
 * libmonovita.a with no -D renaming and no patch to mono-mmap.c.
 *
 * The VITA_* and POSIX constant values are defined identically (see
 * vita_mmap.h and the shim), so the flags pass straight through.
 * ====================================================================== */

/* Traced wrapper. Logging both the request and its result is what makes a hang
 * locatable: a request line with no matching result line means the call never
 * came back, which names the mapping to look at. Logging only requests cannot
 * distinguish that from "the next thing after mmap hung".
 *
 * %zu is not supported by this libc's vsnprintf -- it emits the literal "zu"
 * and consumes no argument, silently shifting every field after it -- so
 * lengths are cast and printed with %lu. */
void *
vita_mmap (void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
	void *result;

	MMAP_TRACE ("-> addr=%p length=%lu prot=0x%x flags=0x%x fd=%d",
	            addr, (unsigned long) length, prot, flags, fd);
	result = vita_mmap_impl (addr, length, prot, flags, fd, offset, 0);
	MMAP_TRACE ("<- %p%s", result,
	            result == VITA_MAP_FAILED ? " (MAP_FAILED)" : "");
	return result;
}

/* Mono normally overallocates, aligns and unmaps the two ends. Vita cannot
 * return those ends until the whole memblock is free, wasting 1 MiB for each
 * 1 MiB LOS section. Ask the kernel for alignment without doubling the block. */
void *
vita_mmap_aligned (size_t length, size_t alignment, int prot)
{
	static int enabled = -1;
	if (length == 0 || alignment < VITA_PAGE_SIZE ||
	    (alignment & (alignment - 1)) != 0 || (prot & VITA_PROT_EXEC)) {
		errno = EINVAL;
		return VITA_MAP_FAILED;
	}
	if (enabled < 0) {
		enabled = access ("ux0:data/Celeste/mmap-aligned-off.txt", F_OK) != 0;
		monovita_logf ("monovita: aligned heap blocks %s", enabled ? "enabled" : "disabled");
	}
	if (enabled)
		return vita_mmap_impl (NULL, length, prot,
		                      VITA_MAP_PRIVATE | VITA_MAP_ANON, -1, 0, alignment);

	/* Diagnostic control: retain Mono's previous allocation/trim behavior. */
	if (length > SIZE_MAX - alignment) {
		errno = ENOMEM;
		return VITA_MAP_FAILED;
	}
	unsigned char *base = vita_mmap (NULL, length + alignment, prot,
	                                VITA_MAP_PRIVATE | VITA_MAP_ANON, -1, 0);
	if (base == VITA_MAP_FAILED)
		return base;
	unsigned char *aligned = (unsigned char *)
		(((uintptr_t) base + alignment - 1) & ~(uintptr_t) (alignment - 1));
	if (aligned > base)
		vita_munmap (base, aligned - base);
	if (aligned + length < base + length + alignment)
		vita_munmap (aligned + length, base + length + alignment - aligned - length);
	return aligned;
}

void *
mmap (void *addr, size_t length, int prot, int flags, int fd, off_t offset)
{
	return vita_mmap (addr, length, prot, flags, fd, offset);
}

int
munmap (void *addr, size_t length)
{
	return vita_munmap (addr, length);
}

int
mprotect (void *addr, size_t length, int prot)
{
	return vita_mprotect (addr, length, prot);
}

int
madvise (void *addr, size_t length, int advice)
{
	return vita_madvise (addr, length, advice);
}

/* Every page we hand out is already backed by a committed memblock and is
 * never paged out, so there is nothing for msync/mlock/munlock to do. These
 * are genuinely no-ops on this platform rather than unimplemented, which is
 * why they report success. */
int
msync (void *addr, size_t length, int flags)
{
	(void) addr; (void) length; (void) flags;
	return 0;
}

int
mlock (const void *addr, size_t len)
{
	(void) addr; (void) len;
	return 0;
}

int
munlock (const void *addr, size_t len)
{
	(void) addr; (void) len;
	return 0;
}

/* mono_pagesize() falls back to getpagesize() when sysconf(_SC_PAGESIZE) is
 * unavailable; scripts/build-mono.sh seeds ac_cv_func_sysconf=no so that is
 * the path taken. newlib declares getpagesize() but arm-vita-eabi provides no
 * definition, so supply one. */
int
getpagesize (void)
{
	return (int) VITA_PAGE_SIZE;
}
