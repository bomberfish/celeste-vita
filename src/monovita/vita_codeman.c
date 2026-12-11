/* vita_codeman.c — executable-memory backend for the Mono JIT on PS Vita.
 *
 * See vita_codeman.h for the design rationale, the 16 MiB-per-memblock limit,
 * the process-global nature of the VM domain, and the (verified) fact that
 * __builtin___clear_cache() is a no-op on this target.
 *
 * HOW MONO REACHES THIS FILE
 * --------------------------
 * Not by a direct call. Two independent Mono paths ask for executable memory,
 * and both funnel through mono_valloc() with MONO_MMAP_EXEC set:
 *
 *   1. mono/utils/mono-codeman.c:136 — codechunk_valloc(), the JIT's normal
 *      chunk allocator:
 *          mono_valloc (preferred, size, MONO_PROT_RWX | ARCH_MAP_FLAGS, ...)
 *
 *   2. mono/utils/dlmalloc.c:1316 — the backing store for *dynamic* code
 *      managers (DynamicMethod, System.Linq.Expressions.Compile, and the
 *      wrappers mini.c:2237 builds):
 *          #define CALL_MMAP(s) mono_valloc(NULL, (s),
 *              MONO_MMAP_READ|MONO_MMAP_WRITE|MONO_MMAP_EXEC|MONO_MMAP_JIT, ...)
 *
 * mono_valloc() in turn is a thin wrapper over POSIX mmap(). Because we
 * supply mmap() ourselves (see vita_mmap.c and the src/monovita/include/sys/
 * mman.h shim), routing PROT_EXEC requests here needs *no patch to Mono at
 * all*: vita_mmap() sees VITA_PROT_EXEC and delegates. That is why this file
 * exports no Mono-named symbol.
 *
 * ALLOCATOR
 * ---------
 * A slab is one sceKernelAllocMemBlockForVM block. Inside a slab we keep a
 * page bitmap and do first-fit. Page granularity (not byte) because every
 * caller is already page-aligned — mono-codeman.c rounds chunk_size up to
 * mono_valloc_granule() == mono_pagesize(), and dlmalloc asks in multiples of
 * its own page setting — and because a bitmap keeps the metadata in BSS,
 * which matters: this allocator has to work before there is a usable C heap.
 *
 * First-fit rather than a free-list because the honouring of mono-codeman's
 * `preferred` hint (it tries to place each new chunk immediately after the
 * previous one, so ARM B/BL stays in range) is a direct bitmap query.
 */

#include "vita_codeman.h"
#include "vita_thread.h"


#include <errno.h>
#include "mono_boot.h"
#include <stdio.h>
#include <string.h>

#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/processmgr.h>   /* sceKernelGetProcessTimeWide */
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>

#define CODE_PAGE_SIZE   4096u
#define PAGES_PER_SLAB   (VITA_CODE_SLAB_SIZE / CODE_PAGE_SIZE)   /* 1024 */
#define BITMAP_WORDS     ((PAGES_PER_SLAB + 31u) / 32u)           /* 32    */

typedef struct {
	SceUID         uid;                     /* -1 when the slot is unused */
	unsigned char *base;
	size_t         size;
	unsigned int   used_pages;
	unsigned int   bitmap[BITMAP_WORDS];    /* 1 = page in use            */
	int            image;                   /* whole block is one AOT image */
} code_slab_t;

static code_slab_t g_slabs[VITA_CODE_MAX_SLABS];
static int         g_slab_count;
/* Serialises JIT compilation; see vita_jit_gate_enter. */
static SceUID g_jit_gate = -1;
static SceUID      g_lock = -1;
/* Serialises code writes, because the VM domain has exactly one owner thread.
 *
 * Measured on hardware (the numbers are in vita_codeman.h):
 *   - Only the thread that currently holds the domain open may WRITE to VM
 *     memory. A non-owner's store faults, even into a block it allocated
 *     itself, with nothing else happening on the machine.
 *   - A second thread's sceKernelOpenVMDomain() fails while another thread
 *     holds it, but ownership can be TRANSFERRED: the owner closes, another
 *     thread opens, and that thread can then write.
 *   - EXECUTION needs nothing. Code in a VM block runs from any thread, with
 *     the domain closed, and while another thread is syncing.
 *
 * So the domain is held only for the duration of a write, by the thread doing
 * the writing, under this mutex. Execution being unconditional is what makes
 * that safe: closing the domain between emissions cannot disturb a thread that
 * is running JIT-compiled code.
 *
 * RECURSIVE on purpose. Mono's sequence is "write, then flush", and the flush
 * takes this same bracket from inside the caller's -- a plain mutex would
 * deadlock against the one the thread already holds.
 *
 * Emission is therefore serial across threads. That is a real cost and a
 * deliberate one: it is what the hardware permits, since two threads cannot own
 * the domain at once. */
/* NOT A KERNEL MUTEX, and that is the whole point.
 *
 * MEASURED REASON. Mono propagates managed exceptions with longjmp, which does not
 * run the GCC cleanup handlers on the C frames it jumps over -- so an exception
 * thrown inside a code emitter leaks this lock permanently. That was known, and
 * there was a recovery path for it: after five seconds of waiting, declare the
 * lock abandoned and force it open. The recovery never worked, and three stalled
 * hardware runs say so exactly:
 *
 *     monovita: code-write mutex looks ABANDONED after 5s (owner 0x4004037F) ...
 *               Forcing a release so the process can continue
 *     code-write bracket: depth=0 waiters=1 owner=0x00000000     <- and then this
 *     code-write bracket: depth=0 waiters=1 owner=0x00000000        line, forever
 *
 * A waiter still waiting after the release it just performed. Two reasons, and the
 * second is fatal to the whole approach: the release unlocked g_write_nesting
 * times while zeroing that same bookkeeping, and -- decisively -- **a Vita mutex
 * can only be unlocked by the thread that owns it**. The thread doing the forcing
 * is by definition not the owner, so sceKernelUnlockMutex could never have
 * released anything. The log claimed a recovery it was incapable of performing,
 * and every later writer queued behind a holder that no longer exists.
 *
 * So ownership lives in an atomic word instead. Acquiring is a compare-exchange,
 * releasing is a store, and a forced takeover is also just a store -- which any
 * thread can do. Nothing is lost by dropping the kernel mutex: the waiter never
 * blocked on it anyway (see vita_thread_gc_safe_code_lock for why it must poll a
 * safepoint rather than block), so the mutex only ever provided the try-lock. */
static volatile unsigned int g_write_holder;  /* SceUID of the owner, 0 if free */
static int         g_domain_open;
static SceUID      g_domain_owner_tid = -1;   /* thread the domain is open for */
static int         g_inited;
static int         g_write_nesting;
/* Diagnostics for the write bracket. A thread blocked in sceKernelLockMutex is
 * NOT at a GC safepoint, so if the holder ever waits for a collection while
 * others queue here, the process wedges with no error anywhere -- which is
 * exactly the shape of hang being investigated. These make that visible. */
static volatile int          g_write_waiters;
static volatile unsigned int g_write_owner;   /* reported owner, for diagnostics */
static int         g_noted_self_leak;         /* said "you leaked it" once */

/* WHERE THE LOCK WAS TAKEN, and when.
 *
 * The stall that keeps killing boots reports an owner that is ALIVE and "in compiling a
 * method", blocked on a Mono semaphore -- which cannot happen if the bracket only ever
 * spans a store and its flush. Either some path holds it across a call into Mono, or a
 * longjmp leaked it and the thread later went off to compile something while still
 * nominally the owner. Those two have completely different fixes and the stall message
 * cannot currently tell them apart: it names the owner but not what the owner was doing
 * when it acquired.
 *
 * So record the acquiring call site and the tick. One stalled boot then says whether the
 * lock was taken by an emitter that never released, or is being held legitimately across
 * something that blocks. Cheap, and it settles a question that has cost several redesign
 * guesses. */
static volatile unsigned int g_write_acq_site;   /* caller that OPENED the bracket */
/* A word for WHICH holder has the bracket, so the stall report is readable without
 * addr2line. There are only three, and they imply completely different fixes:
 *   "flush"  -- inside sceKernelSyncVMDomain; the sync itself is the stall
 *   "alloc"  -- creating a slab; the memblock allocation or its memset is
 *   "patch"  -- one of mono_boot.c's own patch sites
 * A holder that is none of these while the log says "compiling a method" would mean the
 * bracket really is leaked, since nothing else opens one. */
static const char * volatile g_write_phase = "none";
/* When the CURRENT phase began, and the size of the flush in progress.
 *
 * The stall report timestamps the OUTER acquire, so "20.8s" says the emission window has
 * been open that long -- not that the sync inside it is slow. Those need different fixes:
 * a slow sceKernelSyncVMDomain is a kernel cost to chunk differently, whereas a long
 * window doing many things is a Mono-side problem. Timing the phase separates them. */
static volatile unsigned int g_phase_tick;
static volatile unsigned int g_flush_bytes;
static volatile unsigned int g_write_acq_tick;   /* process time (us, low word) at acquire */


/* ---------------------------------------------------------------------- */

/* LOCK ORDER, and it matters: the write lock is always acquired BEFORE g_lock.
 *
 * Three paths need both -- flush_icache (exclusive against writers, then reads
 * slab metadata), alloc (it may create a slab, whose memset and initial sync are
 * themselves a code write), and the write bracket. Taking them in one order
 * everywhere is what keeps that deadlock-free. The write lock is recursive, so a
 * flush nested inside a caller's own write bracket is fine. */
/* Raw mutex only. Everything that actually writes or syncs goes through
 * vita_codeman_begin_write()/_end_write(), which additionally take ownership of
 * the VM domain -- without that ownership the write faults. */
static void
write_lock (void)
{
	/* Wait at a SAFEPOINT rather than blocking, which is the whole point here.
	 *
	 * A thread waiting on a raw kernel mutex is, as far as Mono is concerned,
	 * running GC-unsafe code: it is not at a safepoint and cannot be suspended.
	 * So if the collector stops the world while one thread is queued here and the
	 * holder needs that collection to finish, neither can move and the process
	 * wedges silently. Not hypothetical -- the diagnostic caught it in the act:
	 *
	 *     code-write bracket: depth=1 waiters=1 owner=0x400D033F
	 *
	 * printed unchanged for fourteen minutes while the loader sat in the JIT and
	 * the audio thread kept mixing (which is also why the stall watchdog stayed
	 * quiet: something was still logging). Entering GC-safe around the wait makes
	 * a queued thread suspendable, the collection completes, and the holder
	 * finishes its emission and releases.
	 *
	 * Only for threads Mono knows about: the codeman runs during startup before
	 * any thread is attached, and the transition would be invalid there. */
	/* ATOMIC, because this counter is read as evidence.
	 *
	 * These were `+= 1` and `-= 1` on a shared volatile int -- a non-atomic
	 * read-modify-write from every thread that wants to emit code. Two concurrent
	 * increments both read the old value and write the same new one, so updates are
	 * lost, and the counter drifts. Hardware duly produced:
	 *
	 *     code-write: depth=0 waiters=-1 owner=0x00000000
	 *
	 * printed repeatedly -- a negative number of waiters on a lock that is free.
	 *
	 * This is an accounting fault, not the freeze itself: depth and owner say the
	 * lock was unheld, so nothing was stuck at that moment. It matters because this
	 * counter is the instrument for diagnosing the freeze in
	 * mono_arch_build_imt_trampoline, and an instrument that drifts cannot be used
	 * to decide whether a waiter is real -- the same failure mode as the profile
	 * report billing itself and the upload counter that nothing incremented. */
	__sync_fetch_and_add (&g_write_waiters, 1);
	/* Implemented in vita_thread.c: this file is built against Mono's PUBLIC
	 * headers only, and the safepoint poll needs the internal ones. */
	vita_thread_gc_safe_code_lock ();
	__sync_fetch_and_sub (&g_write_waiters, 1);
	g_write_owner = (unsigned int) sceKernelGetThreadId ();
}

/* One attempt at the write lock. Returns 1 when this thread holds it.
 *
 * Recursive by owner: a flush nested inside a caller's own bracket takes the fast
 * path. Called from the polling loop in vita_thread.c, which owns the waiting
 * policy; this function never blocks. */
int
vita_codeman_try_write_lock (void)
{
	unsigned int me = (unsigned int) sceKernelGetThreadId ();
	unsigned int free_ = 0;

	if (__atomic_load_n (&g_write_holder, __ATOMIC_ACQUIRE) == me) {
		/* Ours already. Two ways that happens, and they are distinguishable.
		 *
		 * nesting > 0 is an honest recursive acquire -- a flush inside a caller's
		 * own bracket -- and the caller's nesting++ handles the depth.
		 *
		 * nesting == 0 means this thread holds the lock with no bracket recorded,
		 * which is exactly the leak: it longjmp'd out of an emitter, skipping the
		 * cleanup handler that releases. Nobody else could have taken it over yet
		 * (that takes five seconds of waiting), so it is still ours and continuing
		 * is correct -- the bookkeeping simply restarts here. Worth saying out
		 * loud, because until now a leak was invisible unless a second thread
		 * happened to queue behind it. */
		if (g_write_nesting == 0 && !g_noted_self_leak) {
			g_noted_self_leak = 1;
			monovita_logf ("monovita: thread 0x%08X still held the code-write lock "
			               "with no bracket open -- it unwound out of an emitter "
			               "and skipped the release. Reclaiming it (reported once).",
			               me);
		}
		return 1;
	}

	if (__atomic_compare_exchange_n (&g_write_holder, &free_, me,
	                                 0 /* strong */,
	                                 __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		g_write_acq_tick = (unsigned int) sceKernelGetProcessTimeWide ();
		return 1;
	}
	return 0;
}

/* Who took the lock, from where, and how long ago (microseconds). For the stall report. */
void
vita_codeman_write_acquire_site (unsigned int *out_site, unsigned int *out_age_us,
                                int *out_depth_at_acquire)
{
	unsigned int now = (unsigned int) sceKernelGetProcessTimeWide ();

	if (out_site != NULL)
		*out_site = g_write_acq_site;
	if (out_age_us != NULL)
		*out_age_us = now - g_write_acq_tick;
	if (out_depth_at_acquire != NULL)
		*out_depth_at_acquire = 0;     /* retired: see the note in begin_write */
}

/* Which of the three holders currently has the bracket. Never NULL. */
const char *
vita_codeman_write_phase (void)
{
	const char *p = g_write_phase;

	return (p != NULL) ? p : "none";
}

/* How long the current phase has been running, and the size of any flush in progress. */
void
vita_codeman_write_phase_detail (unsigned int *out_age_us, unsigned int *out_flush_bytes)
{
	if (out_age_us != NULL)
		*out_age_us = (unsigned int) sceKernelGetProcessTimeWide () - g_phase_tick;
	if (out_flush_bytes != NULL)
		*out_flush_bytes = g_flush_bytes;
}

static void
write_unlock (void)
{
	/* Only the outermost bracket hands the lock back; g_write_nesting has already
	 * been decremented by the caller.
	 *
	 * Guarded on actually being the holder: an unbalanced end_write (one more end
	 * than begin) would otherwise hand away a lock another thread is holding, which
	 * is the same class of bug as the release this replaces. */
	if (g_write_nesting == 0) {
		unsigned int me = (unsigned int) sceKernelGetThreadId ();

		if (__atomic_load_n (&g_write_holder, __ATOMIC_ACQUIRE) == me) {
			/* Clear the phase HERE, with the release -- not on every end_write. The
			 * bracket is recursive (a flush nests inside alloc's), so clearing it on
			 * an inner end_write reported "none" while the outer holder still held
			 * the lock. That is exactly what one stall capture showed, and it was my
			 * instrumentation lying rather than a leaked bracket. */
			g_write_phase = "none";
			g_write_owner = 0;
			__atomic_store_n (&g_write_holder, 0u, __ATOMIC_RELEASE);
		}
	}
}

/* Implemented in vita_thread.c: this file is built against Mono's PUBLIC headers
 * only, and the safepoint poll needs the internal ones. */
extern void vita_thread_gc_safe_mutex_lock (SceUID mutex);

static void
lock (void)
{
	/* Not sceKernelLockMutex: a thread parked in it is GC-unsafe and not at a
	 * safepoint, so a collection cannot complete while it waits -- and this mutex is
	 * taken *underneath* the code-write bracket by flush_icache and alloc. A coredump
	 * at a five-second stall caught the bracket holder blocked right here. See
	 * vita_thread_gc_safe_mutex_lock. */
	if (g_lock >= 0)
		vita_thread_gc_safe_mutex_lock (g_lock);
}

static void
unlock (void)
{
	if (g_lock >= 0)
		sceKernelUnlockMutex (g_lock, 1);
}

static inline int
bit_test (const code_slab_t *s, unsigned int page)
{
	return (s->bitmap[page >> 5] >> (page & 31u)) & 1u;
}

static inline void
bit_set (code_slab_t *s, unsigned int page)
{
	s->bitmap[page >> 5] |= 1u << (page & 31u);
}

static inline void
bit_clear (code_slab_t *s, unsigned int page)
{
	s->bitmap[page >> 5] &= ~(1u << (page & 31u));
}

/* Caller must hold the lock. Returns the slab containing `p`, or NULL. */
static code_slab_t *
slab_of_locked (const void *p)
{
	const unsigned char *c = (const unsigned char *) p;
	for (int i = 0; i < g_slab_count; i++) {
		code_slab_t *s = &g_slabs[i];
		if (s->uid < 0)
			continue;
		if (c >= s->base && c < s->base + s->size)
			return s;
	}
	return NULL;
}

/* Caller must hold the lock. Adds one slab. Returns it, or NULL. */
static code_slab_t *
grow_locked (size_t minimum)
{
	if (g_slab_count >= VITA_CODE_MAX_SLABS) {
		monovita_logf ("monovita: codeman: hit VITA_CODE_MAX_SLABS (%d slabs, at most %u MiB "
		         "of JIT code). Raise the cap or enable the interpreter.\n",
		         VITA_CODE_MAX_SLABS,
		         (unsigned) ((VITA_CODE_MAX_SLABS * (unsigned long long) VITA_CODE_SLAB_SIZE) >> 20));
		return NULL;
	}

	/* The name is visible in kernel memory dumps; number the slabs so an
	 * exhaustion report can be correlated with a dump. */
	char name[32];
	snprintf (name, sizeof (name), "monovita_jit_%d", g_slab_count);

	/* Keep later growth small even in an easier room. Otherwise its spare
	 * code capacity can exhaust memory when the player enters Farewell. */
	const size_t granule = 1024u * 1024u;
	size_t minimum_block = (minimum + granule - 1) & ~(granule - 1);
	size_t size = g_slab_count == 0 ? VITA_CODE_SLAB_SIZE : minimum_block;
	SceUID uid = sceKernelAllocMemBlockForVM (name, (SceSize) size);
	if (uid < 0) {
		/* A late 64 KiB code request must not require 4 MiB of spare RAM.
		 * VM blocks require whole MiB; retry with the smallest legal block
		 * that can contain this request. */
		if (minimum_block < size) {
			size = minimum_block;
			uid = sceKernelAllocMemBlockForVM (name, (SceSize) size);
		}
	}
	if (uid < 0) {
		monovita_logf ("monovita: codeman: sceKernelAllocMemBlockForVM(%u) failed: 0x%08X",
		         (unsigned) size, (unsigned) uid);
		return NULL;
	}

	void *base = NULL;
	int rc = sceKernelGetMemBlockBase (uid, &base);
	if (rc < 0 || base == NULL) {
		monovita_logf ("monovita: codeman: sceKernelGetMemBlockBase failed: 0x%08X",
		         (unsigned) rc);
		sceKernelFreeMemBlock (uid);
		return NULL;
	}

	code_slab_t *s = &g_slabs[g_slab_count++];
	s->uid        = uid;
	s->base       = (unsigned char *) base;
	s->size       = size;
	s->used_pages = 0;
	s->image      = 0;
	memset (s->bitmap, 0, sizeof (s->bitmap));

	/* A fresh VM memblock's contents are undefined, and Mono's thunk area
	 * (mono-codeman.c's BIND_ROOM) is only explicitly zeroed on the MALLOC
	 * path — the mmap path assumes the kernel gave it zeroes. Zero it, then
	 * sync so the I-cache cannot hold stale lines for these addresses from
	 * a previous mapping of the same physical pages. */
	memset (base, 0, size);
	sceKernelSyncVMDomain (uid, base, (SceSize) size);
	if (size != VITA_CODE_SLAB_SIZE)
		monovita_logf ("monovita: codeman: smaller JIT slab %uK for %uK request",
		               (unsigned) (size >> 10), (unsigned) (minimum >> 10));

	return s;
}

/* Caller must hold the lock. Finds `npages` consecutive free pages in `s`
 * starting at or after `from_page`. Returns the start page or -1. */
static int
find_run_locked (const code_slab_t *s, unsigned int npages, unsigned int from_page)
{
	unsigned int pages = (unsigned int) (s->size / CODE_PAGE_SIZE);
	if (npages == 0 || npages > pages)
		return -1;
	for (unsigned int start = from_page; start + npages <= pages; ) {
		unsigned int i = 0;
		while (i < npages && !bit_test (s, start + i))
			i++;
		if (i == npages)
			return (int) start;
		/* Skip past the blocker: the page at start+i is in use. */
		start = start + i + 1;
	}
	return -1;
}

/* Caller must hold the lock. */
static void *
claim_locked (code_slab_t *s, unsigned int start_page, unsigned int npages)
{
	for (unsigned int i = 0; i < npages; i++)
		bit_set (s, start_page + i);
	s->used_pages += npages;
	return s->base + (size_t) start_page * CODE_PAGE_SIZE;
}

/* ---------------------------------------------------------------------- */

int
vita_codeman_init (void)
{
	if (g_inited)
		return 0;

	g_lock = sceKernelCreateMutex ("monovita_codeman", 0x02 /* RECURSIVE */, 0, NULL);
	/* The JIT gate; see vita_jit_gate_enter. RECURSIVE because compiling one
	 * method can require compiling another on the same thread. */
	g_jit_gate = sceKernelCreateMutex ("monovita_jitgate", 0x02 /* RECURSIVE */,
	                                   0, NULL);
	if (g_lock < 0) {
		monovita_logf ("monovita: codeman: sceKernelCreateMutex failed: 0x%08X",
		         (unsigned) g_lock);
		return -1;
	}

	for (int i = 0; i < VITA_CODE_MAX_SLABS; i++)
		g_slabs[i].uid = -1;
	g_slab_count = 0;

	/* Open the domain to prove the facility exists, then CLOSE it again.
	 *
	 * This used to hold the domain open for the life of the process, reasoning
	 * that threads execute JIT code while another compiles, so there could be no
	 * safe interval with it closed. Hardware says otherwise: execution does not
	 * require the domain at all, and a WRITE requires the writing thread to be
	 * its sole owner. Holding it open on one thread therefore bought nothing and
	 * actively broke every other thread's writes -- which is what killed the port
	 * on its first managed thread.
	 *
	 * A welcome consequence: the JIT region is now writable only inside a write
	 * bracket, on one thread at a time. That is very nearly W^X, which the old
	 * arrangement had written off as impossible on this API. */
	/* No kernel mutex to create: ownership is an atomic word (see g_write_holder). */


	int rc = sceKernelOpenVMDomain ();
	if (rc < 0) {
		/* Do NOT pretend this worked. Without the domain, code written into
		 * a VM memblock will fault on execution, and the caller must switch
		 * to the interpreter. */
		monovita_logf ("monovita: codeman: sceKernelOpenVMDomain failed: 0x%08X — "
		         "JIT is unavailable, caller must use the interpreter\n",
		         (unsigned) rc);
		sceKernelDeleteMutex (g_lock);
		g_lock = -1;
		return -1;
	}
	/* Release it: from here on it is acquired per write bracket. */
	sceKernelCloseVMDomain ();
	g_domain_open = 0;
	g_inited = 1;
	return 0;
}

void
vita_codeman_shutdown (void)
{
	if (!g_inited)
		return;

	lock ();
	for (int i = 0; i < g_slab_count; i++) {
		if (g_slabs[i].uid >= 0) {
			sceKernelFreeMemBlock (g_slabs[i].uid);
			g_slabs[i].uid = -1;
			g_slabs[i].base = NULL;
		}
	}
	g_slab_count = 0;
	unlock ();

	if (g_domain_open) {
		sceKernelCloseVMDomain ();
		g_domain_open = 0;
	}
	if (g_lock >= 0) {
		sceKernelDeleteMutex (g_lock);
		g_lock = -1;
	}

	g_inited = 0;
}

void *
vita_codeman_alloc (void *preferred, size_t size)
{
	if (!g_inited) {
		/* Refusing here rather than lazily initialising is deliberate:
		 * sceKernelOpenVMDomain() must happen before any code is written,
		 * and a lazy path would hide an ordering bug in monovita_run(). */
		monovita_logf ("monovita: codeman: alloc before vita_codeman_init");
		return NULL;
	}
	if (size == 0)
		return NULL;

	size_t rounded = (size + CODE_PAGE_SIZE - 1) & ~(size_t) (CODE_PAGE_SIZE - 1);
	if (rounded > VITA_CODE_SLAB_SIZE) {
		/* A single request larger than a slab cannot be served: slabs are
		 * separate memblocks and are not guaranteed to be adjacent in the
		 * address space, so we cannot span them. Report it — a silent NULL
		 * here would surface as an inscrutable JIT failure. */
		monovita_logf ("monovita: codeman: request of %lu bytes exceeds slab size %u; "
		         "raise VITA_CODE_SLAB_SIZE (kernel max is 16 MiB)\n",
		         (unsigned long) size, (unsigned) VITA_CODE_SLAB_SIZE);
		return NULL;
	}
	unsigned int npages = (unsigned int) (rounded / CODE_PAGE_SIZE);

	/* Before g_lock, per the ordering rule above. This path can create a slab,
	 * and slab creation memsets the whole block and syncs it -- both are code
	 * writes as far as the hardware is concerned, so they must not overlap
	 * another thread's sync. */
	vita_codeman_begin_write ();
	g_write_phase = "alloc (slab create/memset)";
	g_phase_tick = (unsigned int) sceKernelGetProcessTimeWide ();
	lock ();

	/* 1. Honour the placement hint. mono-codeman.c passes
	 *    (last_chunk->data + last_chunk->size), i.e. "immediately after the
	 *    previous chunk", so that ARM's +/-32 MiB B/BL range covers calls
	 *    between chunks. Getting this right keeps Mono on its near-call fast
	 *    path instead of burning thunk space. */
	if (preferred) {
		code_slab_t *s = slab_of_locked (preferred);
		if (s && !s->image) {
			size_t off = (size_t) ((unsigned char *) preferred - s->base);
			if ((off & (CODE_PAGE_SIZE - 1)) == 0) {
				unsigned int page = (unsigned int) (off / CODE_PAGE_SIZE);
				if (page + npages <= s->size / CODE_PAGE_SIZE) {
					unsigned int i = 0;
					while (i < npages && !bit_test (s, page + i))
						i++;
					if (i == npages) {
						void *p = claim_locked (s, page, npages);
						unlock ();
						vita_codeman_end_write ();
						return p;
					}
				}
			}
		}
	}

	/* 2. First fit in an existing slab. */
	for (int i = 0; i < g_slab_count; i++) {
		code_slab_t *s = &g_slabs[i];
		if (s->uid < 0 || s->image)
			continue;
		int start = find_run_locked (s, npages, 0);
		if (start >= 0) {
			void *p = claim_locked (s, (unsigned int) start, npages);
			unlock ();
			vita_codeman_end_write ();
			return p;
		}
	}

	/* 3. Grow. */
	code_slab_t *s = grow_locked (rounded);
	if (!s) {
		unlock ();
		vita_codeman_end_write ();
		return NULL;
	}
	int start = find_run_locked (s, npages, 0);
	if (start < 0) {
		/* A fresh slab is free and growth always covers the request.
		 * Report rather than returning a bogus pointer. */
		monovita_logf ("monovita: codeman: internal error, fresh slab "
		                 "cannot satisfy %u pages\n", npages);
		unlock ();
		vita_codeman_end_write ();
		return NULL;
	}
	void *p = claim_locked (s, (unsigned int) start, npages);
	unlock ();
	vita_codeman_end_write ();
	return p;
}

/* A dedicated VM block for one prelinked AOT image (vita_aot_loader.c). It is a
 * slab like any other for flush_icache/owns, so detours planted in AOT code work
 * exactly as they do in JIT code, but the JIT never allocates from it. The caller
 * fills it inside its own begin_write/end_write bracket and flushes it. */
void *
vita_codeman_alloc_image (size_t size, const char *tag)
{
	const size_t granule = 1024u * 1024u;
	size_t rounded = (size + granule - 1) & ~(granule - 1);
	char name[32];
	void *base = NULL;
	SceUID uid;

	/* Executable memory is ~20 MiB per process in whole-MiB blocks, so a small
	 * image goes into the unused tail of the previous image's block when it
	 * fits, instead of costing a MiB of its own. */
	static code_slab_t *tail_slab;
	static size_t tail_used;
	size_t paged = (size + CODE_PAGE_SIZE - 1) & ~(size_t) (CODE_PAGE_SIZE - 1);

	if (!g_inited || size == 0 || rounded > 16u * granule)
		return NULL;
	lock ();
	if (tail_slab && tail_slab->size - tail_used >= paged) {
		void *p = tail_slab->base + tail_used;
		tail_used += paged;
		unlock ();
		monovita_logf ("monovita: codeman: AOT image %s packed into an earlier image block (%uK left)",
		               tag, (unsigned) ((tail_slab->size - tail_used) >> 10));
		return p;
	}
	if (g_slab_count >= VITA_CODE_MAX_SLABS) {
		unlock ();
		monovita_logf ("monovita: codeman: no slab slot for AOT image %s", tag);
		return NULL;
	}
	snprintf (name, sizeof (name), "monovita_aot_%s", tag);
	uid = sceKernelAllocMemBlockForVM (name, (SceSize) rounded);
	if (uid < 0 || sceKernelGetMemBlockBase (uid, &base) < 0 || !base) {
		if (uid >= 0)
			sceKernelFreeMemBlock (uid);
		unlock ();
		monovita_logf ("monovita: codeman: AOT image %s: VM block of %uK failed: 0x%08X",
		               tag, (unsigned) (rounded >> 10), (unsigned) uid);
		return NULL;
	}
	code_slab_t *s = &g_slabs[g_slab_count++];
	s->uid        = uid;
	s->base       = (unsigned char *) base;
	s->size       = rounded;
	s->used_pages = (unsigned int) (rounded / CODE_PAGE_SIZE);
	s->image      = 1;
	memset (s->bitmap, 0, sizeof (s->bitmap));
	if (!tail_slab || rounded - paged > tail_slab->size - tail_used) {
		tail_slab = s;
		tail_used = paged;
	}
	unlock ();
	return base;
}

void
vita_codeman_free (void *ptr, size_t size)
{
	if (!ptr || size == 0)
		return;

	size_t rounded = (size + CODE_PAGE_SIZE - 1) & ~(size_t) (CODE_PAGE_SIZE - 1);
	unsigned int npages = (unsigned int) (rounded / CODE_PAGE_SIZE);

	lock ();
	code_slab_t *s = slab_of_locked (ptr);
	if (!s) {
		unlock ();
		monovita_logf ("monovita: codeman: free of untracked pointer %p", ptr);
		return;
	}
	size_t off = (size_t) ((unsigned char *) ptr - s->base);
	unsigned int page = (unsigned int) (off / CODE_PAGE_SIZE);
	if (page + npages > s->size / CODE_PAGE_SIZE) {
		unlock ();
		monovita_logf ("monovita: codeman: free of %lu bytes at %p runs past "
		                 "the end of its slab\n", (unsigned long) size, ptr);
		return;
	}
	for (unsigned int i = 0; i < npages; i++) {
		if (bit_test (s, page + i)) {
			bit_clear (s, page + i);
			s->used_pages--;
		}
	}
	/* We deliberately do NOT release a slab that has become empty. Mono's
	 * codechunk_vfree() keeps a freelist and reuses chunk sizes, so a slab
	 * that empties now is very likely to be refilled immediately; churning
	 * memblocks would cost syscalls and risk fragmenting the VA space we
	 * cannot control. Slabs are released only at shutdown. */
	unlock ();
}

/* True when ptr lies in a prelinked AOT image (vita_aot_loader.c). Detours refuse
 * such targets: AOT callers may reach the method directly or have inlined it,
 * so only methods built out of the images (scripts/build-aot.sh) are patched. */
int
vita_codeman_is_aot_image (const void *ptr)
{
	lock ();
	code_slab_t *s = slab_of_locked ((void *) ptr);
	int image = s != NULL && s->image;
	unlock ();
	return image;
}

/* Lock-free range check for the profiler, which runs inside the safepoint poll.
 * Slabs are only ever appended, so a stale count is merely conservative. */
int
vita_codeman_contains_nolock (uintptr_t p)
{
	int n = g_slab_count;
	for (int i = 0; i < n; i++)
		if (p >= (uintptr_t) g_slabs[i].base && p < (uintptr_t) g_slabs[i].base + g_slabs[i].size)
			return 1;
	return 0;
}

int
vita_codeman_owns (const void *ptr)
{
	lock ();
	int owned = slab_of_locked (ptr) != NULL;
	unlock ();
	return owned;
}

void
vita_codeman_flush_icache (void *ptr, size_t size)
{
	if (!ptr || size == 0)
		return;

	unsigned char *p   = (unsigned char *) ptr;
	unsigned char *end = p + size;

	/* Writers out for the duration: a store anywhere in a block being synced
	 * faults, block-wide (vita_codeman.h). Executors are unaffected and are
	 * deliberately not stopped. */
	vita_codeman_begin_write ();
	g_write_phase = "flush (sceKernelSyncVMDomain)";
	g_phase_tick = (unsigned int) sceKernelGetProcessTimeWide ();
	g_flush_bytes = (unsigned int) size;
	lock ();
	/* A range may straddle two slabs when Mono patches a call that was
	 * emitted across a chunk boundary, so walk slab by slab rather than
	 * assuming one lookup suffices. */
	int flushed_any = 0;
	while (p < end) {
		code_slab_t *s = slab_of_locked (p);
		if (!s)
			break;
		unsigned char *slab_end = s->base + s->size;
		unsigned char *chunk_end = end < slab_end ? end : slab_end;
		/* sceKernelSyncVMDomain is the kernel's D-cache-clean +
		 * I-cache-invalidate for VM memory. It is the ONLY thing that makes
		 * freshly written code executable on Cortex-A9: the compiler's
		 * __builtin___clear_cache() assembles to a bare `bx lr` on
		 * arm-vita-eabi (verified with objdump — see vita_codeman.h), so
		 * without this call the CPU can execute stale I-cache lines. */
		sceKernelSyncVMDomain (s->uid, p, (SceSize) (chunk_end - p));
		flushed_any = 1;
		p = chunk_end;
	}
	unlock ();
	vita_codeman_end_write ();

	if (!flushed_any) {
		/* Mono asked us to make non-JIT memory executable-coherent. That
		 * means code was emitted somewhere we do not manage, which would
		 * fault on execution. Say so loudly instead of silently doing
		 * nothing, which is how this class of bug stays hidden for weeks. */
		monovita_logf ("monovita: codeman: flush_icache(%p, %lu) is not in any JIT "
		         "slab — code was emitted outside the VM domain and will not "
		         "be executable\n", ptr, (unsigned long) size);
	}
}

/* Make this thread the VM domain's owner if it is not already. Caller holds the
 * code-write lock.
 *
 * Keep the domain open across consecutive emissions by the same thread: opening
 * and closing per bracket costs two syscalls per code write, which made loading
 * pathologically slow. Ownership only has to change when a DIFFERENT thread
 * writes. The JIT region therefore stays W+X between emissions (a hardening
 * regression recorded in vita_codeman.h; only the owner can write either way). */
static void
own_domain (void)
{
	SceUID me = sceKernelGetThreadId ();

	if (g_domain_open && g_domain_owner_tid == me)
		return;
	if (g_domain_open) {
		sceKernelCloseVMDomain ();
		g_domain_open = 0;
	}
	int rc = sceKernelOpenVMDomain ();
	if (rc < 0) {
		/* A write without the domain is a hard fault with no signal and no
		 * handler, so staying silent would surface as an unrelated crash. */
		static int complained;
		if (!complained) {
			complained = 1;
			monovita_logf ("monovita: codeman: sceKernelOpenVMDomain for a write "
			               "failed: 0x%08X -- code writes will fault",
			               (unsigned) rc);
		}
	} else {
		g_domain_open = 1;
		g_domain_owner_tid = me;
	}
}

void
vita_codeman_begin_write (void)
{
	/* Hold off any sync for as long as the caller is writing code. The hardware
	 * measurement that made this necessary is in vita_codeman.h: a store racing
	 * sceKernelSyncVMDomain is fatal, block-wide.
	 *
	 * EVERY code write must be inside this bracket. A write that is not remains
	 * exactly as vulnerable as before, and the failure is a hard fault with no
	 * signal and no handler -- so an unbracketed site does not degrade, it kills
	 * the process.
	 *
	 * WHO CALLS THIS. Mono's mono_codeman_enable_write()/_disable_write() route here --
	 * see ext/mono/mono/utils/mono-codeman.c, where this port's patch replaces the
	 * Apple-only body, and ext/mono/mono/mini/mini-arm.h for the ARM32 emission sites
	 * Mono never bracketed. Plus vita_codeman_flush_icache(), vita_codeman_alloc() when
	 * it creates a slab, and mono_boot.c's own patch sites.
	 *
	 * (A previous edit of this comment claimed Mono does NOT route here, on the strength
	 * of grepping patches/ and src/ but not ext/mono, where the patched call actually
	 * lives. It does route here. The emission window is therefore as wide as Mono's
	 * enable/disable pair, which is what makes a holder blocking inside it plausible.) */
	write_lock ();
	/* Only the holder of the recursive mutex touches these, so nothing further
	 * guards them. */
	if (g_write_nesting++ == 0) {
		/* RECORD WHO OPENED THE BRACKET, not who won the compare-exchange.
		 *
		 * The first attempt at this stored __builtin_return_address(1) inside the CAS
		 * and got 0x00000000 -- -O2 on Thumb does not keep a frame chain that deep --
		 * and it also reported "nesting 0 at acquire" as a leak signature, which is
		 * simply the normal case since the increment happens here, afterwards. Both
		 * were wrong and the capture told us nothing.
		 *
		 * __builtin_return_address(0) HERE is reliable and is the address that matters:
		 * this function is what Mono's mono_codeman_enable_write() routes into, so the
		 * caller is the emission site whose window is holding the lock. */
		g_write_acq_site = (unsigned int) (uintptr_t) __builtin_return_address (0);
		/* Default tag. flush_icache and alloc overwrite this immediately; anything that
		 * does not is Mono's own mono_codeman_enable_write() window
		 * (ext/mono/mono/utils/mono-codeman.c), which is by far the widest holder. With
		 * this, "none" in a stall report means the lock is NOT held -- previously it
		 * just meant the holder was untagged, which read as a leak and was not one. */
		g_write_phase = "mono emission (mono_codeman_enable_write)";
		g_phase_tick = (unsigned int) sceKernelGetProcessTimeWide ();
		own_domain ();
	}
}

/* The lock-order fix (see mono_os_mutex_lock in ext/mono/mono/utils/mono-os-mutex.h).
 *
 * The code-write lock only keeps stores away from sceKernelSyncVMDomain. Mono
 * holds it across a whole emission window, and that window takes Mono mutexes:
 * a holder blocked on a Mono mutex whose owner was itself waiting for the
 * code-write lock froze loading on roughly one launch in four. A thread that is
 * about to sleep on a Mono mutex is not storing code, so it hands the lock back
 * for the wait and retakes it -- and the VM domain -- before it continues. No
 * holder ever sleeps on a Mono lock, so the cycle cannot form. Never called from
 * inside a flush: that path takes only the codeman's own kernel mutex. */
static volatile unsigned int g_released_for_wait;

int
vita_codeman_release_for_wait (void)
{
	unsigned int me;
	int depth;

	if (!g_inited)
		return 0;
	me = (unsigned int) sceKernelGetThreadId ();
	if (__atomic_load_n (&g_write_holder, __ATOMIC_ACQUIRE) != me)
		return 0;
	depth = g_write_nesting > 0 ? g_write_nesting : 1;
	g_write_nesting = 0;
	write_unlock ();
	__sync_fetch_and_add (&g_released_for_wait, 1);
	return depth;
}

void
vita_codeman_reacquire_after_wait (int depth)
{
	write_lock ();
	g_write_nesting = depth;
	g_write_phase = "mono emission (retaken after a Mono lock wait)";
	g_phase_tick = (unsigned int) sceKernelGetProcessTimeWide ();
	own_domain ();
}

unsigned int
vita_codeman_released_for_wait (void)
{
	return g_released_for_wait;
}

void
vita_codeman_end_write (void)
{
	/* Deliberately does NOT close the domain: see begin_write. It stays open and
	 * owned by this thread until another thread needs it, which makes repeated
	 * emission on one thread free of syscalls. */
	if (g_write_nesting > 0)
		g_write_nesting--;
	write_unlock ();
}

void
vita_codeman_stats (size_t *out_reserved, size_t *out_used, int *out_slabs)
{
	lock ();
	size_t used = 0, reserved = 0;
	int live = 0;
	for (int i = 0; i < g_slab_count; i++) {
		if (g_slabs[i].uid < 0)
			continue;
		live++;
		used += (size_t) g_slabs[i].used_pages * CODE_PAGE_SIZE;
		reserved += g_slabs[i].size;
	}
	if (out_reserved)
		*out_reserved = reserved;
	if (out_used)
		*out_used = used;
	if (out_slabs)
		*out_slabs = live;
	unlock ();
}

void
vita_codeman_write_state (int *out_nesting, int *out_waiters, unsigned int *out_owner)
{
	if (out_nesting) *out_nesting = g_write_nesting;
	if (out_waiters) *out_waiters = g_write_waiters;
	if (out_owner)   *out_owner   = g_write_owner;
}

unsigned int
vita_thread_code_lock_owner (void)
{
	return g_write_owner;
}

/* Release this thread's code-write bracket because it is about to be unwound past.
 *
 * THIS IS THE LEAK, FIXED AT SOURCE. The bracket is taken by a GCC cleanup-attribute
 * guard in the ARM32 emitters, and Mono propagates managed exceptions with longjmp,
 * which does not run cleanup handlers on the C frames it jumps over. So an exception
 * thrown while a thread is inside an emitter used to abandon the lock permanently,
 * and every later writer queued behind a holder that would never return.
 *
 * mono_restore_context is the one funnel for that jump -- it calls the
 * architecture's restore-context trampoline and is marked
 * g_assert_not_reached() after it -- so a call from there runs at exactly the
 * moment the C frames (and their cleanup handlers) are being discarded. Releasing
 * here is what those handlers would have done.
 *
 * ON PARTIAL UNWINDS. Releasing the whole bracket would be wrong if the handler
 * being jumped to were itself inside one -- the outer frame would carry on
 * emitting without the lock. That cannot happen in practice: the brackets wrap
 * individual emitter calls, which contain no managed code, so a managed exception
 * cannot originate inside one. An exception raised while compiling unwinds to a
 * handler outside the whole compilation, well outside any bracket.
 *
 * The domain bookkeeping is deliberately NOT touched. The VM domain stays open and
 * owned by this thread, which is true, and the next writer on another thread closes
 * and reopens it through the normal path in begin_write. Zeroing g_domain_open here
 * would make that path reopen an already-open domain. */
void
vita_codeman_release_if_unwinding (void)
{
	unsigned int me = (unsigned int) sceKernelGetThreadId ();
	static int noted;

	if (__atomic_load_n (&g_write_holder, __ATOMIC_ACQUIRE) != me)
		return;                          /* not ours: nothing to release */
	if (g_write_nesting == 0)
		return;                          /* held with no bracket open */

	if (!noted) {
		noted = 1;
		monovita_logf ("monovita: releasing the code-write bracket (depth %d) on "
		               "thread 0x%08X, which is unwinding past it. Before this the "
		               "lock leaked here and wedged every later writer "
		               "(reported once).",
		               g_write_nesting, me);
	}
	g_write_nesting = 0;
	g_write_owner = 0;
	__atomic_store_n (&g_write_holder, 0u, __ATOMIC_RELEASE);
}

void
vita_thread_code_lock_force_release (void)
{
	/* A store, so it works regardless of which thread calls it -- which is the
	 * entire reason ownership is not a kernel mutex. The previous version called
	 * sceKernelUnlockMutex from the waiting thread, and a Vita mutex can only be
	 * unlocked by its owner, so it reported a recovery it never performed and the
	 * process stayed wedged. See g_write_holder for the hardware evidence.
	 *
	 * Still a correctness risk taken deliberately: if the owner really is mid-write
	 * rather than gone, this lets a second writer in. Weighed against a guaranteed
	 * permanent hang, and logged loudly by the caller either way. */
	g_write_nesting = 0;
	g_write_owner = 0;
	g_domain_open = 0;
	__atomic_store_n (&g_write_holder, 0u, __ATOMIC_RELEASE);
}


/* ------------------------------------------------------------- JIT gate ---- */

/* Serialise JIT compilation, to break a lock inversion that freezes loading.
 *
 * THE BUG THIS FIXES, diagnosed rather than guessed at. Loading froze on roughly
 * 40-50% of launches. At the stall:
 *
 *   WAITER is 0x40010003 'CVSM00001' -- wants the code-write lock 0x40040397 holds
 *   thread 0x40040397 'GAME_LOADER' status 0x8 waitId 0x400101D7 in compiling a method (JIT)
 *   blocked on SEMAPHORE 0x400101D7 '' (count 0 of max 32767)
 *
 * So: GAME_LOADER holds the code-write lock and is blocked on an unnamed POSIX
 * semaphore at count 0 -- which is how PTE backs a pthread_mutex, so it is one of
 * Mono's internal locks, not a GC primitive (the SGen worker was parked on its own
 * job queue, so no collection was even running). The main thread meanwhile wants
 * the code-write lock. Mono holds that lock across mono_resolve_patch_target and
 * mono_domain_code_commit (mini.c, inside the mono_codeman_enable_write bracket),
 * both of which take Mono locks. Two threads compiling at once can therefore each
 * hold what the other needs.
 *
 * WHY A GATE RATHER THAN NARROWING THE BRACKET. Narrowing is the textbook fix, but
 * that bracket exists to stop a store to code memory racing an icache flush --
 * sceKernelSyncVMDomain makes the whole VM block inaccessible while it runs, and a
 * store that races it takes an unrecoverable fault. Getting a narrowed bracket
 * subtly wrong therefore faults the console rather than failing a test. Both halves
 * of the cycle need TWO threads compiling concurrently, so serialising compilation
 * removes the inversion without touching that invariant at all.
 *
 * THE COST is no parallel JIT. On this port compilation is already effectively
 * serialised by the code-write lock for most of its duration, so the expected loss
 * is small -- but it is a real cost, and no-jit-gate.txt turns it off so the
 * difference can be measured rather than assumed.
 *
 * GC-SAFE, deliberately: the wait goes through vita_thread_gc_safe_mutex_lock so a
 * thread queued here still reaches safepoints. A plain lock here would trade this
 * deadlock for a collector one. */
static int
jit_gate_wanted (void)
{
	static int loaded = 0;
	static int on = 1;              /* on by default: this is a bug fix */

	if (!loaded) {
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/no-jit-gate.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			sceIoClose (fd);
			on = 0;
			monovita_logf ("monovita: no-jit-gate.txt present; JIT compilation is "
			               "NOT serialised. Loading may freeze on the code-write "
			               "lock inversion this gate exists to prevent.");
		}
	}
	return on;
}

void
vita_jit_gate_enter (void)
{
	if (g_jit_gate >= 0 && jit_gate_wanted ())
		vita_thread_gc_safe_mutex_lock (g_jit_gate);
}

void
vita_jit_gate_leave (void)
{
	if (g_jit_gate >= 0 && jit_gate_wanted ())
		sceKernelUnlockMutex (g_jit_gate, 1);
}


/* Should the code-write bracket be released around mono_resolve_patch_target?
 *
 * ON BY DEFAULT: it is the fix for a freeze that hit 40-50% of launches. The
 * marker exists to turn it OFF, because the invariant being adjusted is one whose
 * violation faults the console rather than failing a test, so being able to revert
 * from the memory card without a rebuild is worth the four lines.
 *
 * See the comment at the call site in mini.c for the captured evidence and why
 * releasing there is safe.
 */
int
vita_split_patch_bracket (void)
{
	static int loaded = 0;
	static int on = 1;

	if (!loaded) {
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/no-split-bracket.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			sceIoClose (fd);
			on = 0;
			monovita_logf ("monovita: no-split-bracket.txt present; the code-write "
			               "lock is held across mono_resolve_patch_target again. "
			               "Loading may freeze on the lock inversion this avoids.");
		}
	}
	return on;
}
