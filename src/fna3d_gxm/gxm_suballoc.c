/* See gxm_suballoc.h for the measurement that motivates this file. */

#include "gxm_suballoc.h"

#include <string.h>
#include <stdint.h>
#include <psp2/kernel/processmgr.h>

#define SUB_ALIGN        4096u
#define SUB_SLAB_BYTES   (4u * 1024u * 1024u)
#define SUB_MAX_SLABS    48
#define SUB_MAX_RUNS     256
#define SUB_POOLS        4

#define ALIGN_UP(v, a)   (((v) + ((a) - 1u)) & ~((a) - 1u))

/* A maximal free interval inside a slab. Kept sorted by offset so that freeing
 * can coalesce with both neighbours in one pass -- without coalescing, a long
 * run of load/unload cycles fragments a slab into unusable crumbs while
 * reporting plenty of free bytes. */
typedef struct {
	unsigned offset;
	unsigned length;
} sub_run;

typedef struct {
	SceUID         uid;
	unsigned char *base;
	unsigned       size;
	unsigned       used;
	sub_run        freelist[SUB_MAX_RUNS];
	int            nfree;
	SceGxmMemoryAttribFlags attribs;
} sub_slab;

static sub_slab g_slabs[SUB_POOLS][SUB_MAX_SLABS];
static int      g_slab_count[SUB_POOLS];

/* ---------------------------------------------------------------- free list */

static void
run_insert(sub_slab *s, unsigned offset, unsigned length)
{
	int i, at;

	if (length == 0)
		return;

	/* Find the sorted position. */
	at = s->nfree;
	for (i = 0; i < s->nfree; i++) {
		if (s->freelist[i].offset > offset) {
			at = i;
			break;
		}
	}

	/* Coalesce with the run before, if it abuts. */
	if (at > 0 &&
	    s->freelist[at - 1].offset + s->freelist[at - 1].length == offset) {
		s->freelist[at - 1].length += length;
		at = at - 1;
	} else {
		if (s->nfree >= SUB_MAX_RUNS) {
			/* Cannot record it. Losing the range is bad but silently
			 * corrupting the list is worse; the bytes stay accounted as used
			 * and the slab simply never becomes fully free. */
			return;
		}
		for (i = s->nfree; i > at; i--)
			s->freelist[i] = s->freelist[i - 1];
		s->freelist[at].offset = offset;
		s->freelist[at].length = length;
		s->nfree += 1;
	}

	/* Coalesce with the run after, if it abuts. */
	if (at + 1 < s->nfree &&
	    s->freelist[at].offset + s->freelist[at].length ==
	        s->freelist[at + 1].offset) {
		s->freelist[at].length += s->freelist[at + 1].length;
		for (i = at + 1; i < s->nfree - 1; i++)
			s->freelist[i] = s->freelist[i + 1];
		s->nfree -= 1;
	}
}

/* First fit. Returns the offset, or -1. */
static long
run_take(sub_slab *s, unsigned length)
{
	int i, j;

	for (i = 0; i < s->nfree; i++) {
		if (s->freelist[i].length < length)
			continue;
		unsigned off = s->freelist[i].offset;
		if (s->freelist[i].length == length) {
			for (j = i; j < s->nfree - 1; j++)
				s->freelist[j] = s->freelist[j + 1];
			s->nfree -= 1;
		} else {
			s->freelist[i].offset += length;
			s->freelist[i].length -= length;
		}
		return (long) off;
	}
	return -1;
}

/* ------------------------------------------------------------------- slabs */

/* WHICH ALLOCATION PATH COSTS THE GAMEPLAY HITCHES.
 *
 * Post-load texture creation shows up as 200-260 ms frames -- `create 108ms (3 textures)`,
 * about 36 ms each -- and the zero-fill inside create is separately instrumented and is
 * NOT it. That leaves the two paths here that enter the kernel: a direct GXM_MemAlloc for
 * a request big enough to own a memblock, and slab_new when no existing slab has room.
 * Both do sceKernelAllocMemBlock plus a GPU mapping.
 *
 * These are counted rather than reasoned about because guessing between two plausible
 * mechanisms is how this port produced several confident wrong attributions. */
static uint64_t g_subDirectUs;
static uint32_t g_subDirectCount;
static uint64_t g_slabNewUs;
static uint32_t g_slabNewCount;
/* Failed attempts, separately.
 *
 * Post-load a single slab_new costs 69-75 ms where the identical call averaged 0.48 ms
 * during loading -- a 150x difference on the same code path, at the same time as the
 * watchdog reports `free CDRAM 0K`. The plausible story is that each allocation now pays
 * a slow *failing* CDRAM request before falling back to main RAM. Plausible is not
 * measured: a failing kernel call and a succeeding one in a different pool are two
 * different fixes (stop asking CDRAM vs. pre-warm the slabs), so count them apart. */
static uint64_t g_subFailUs;
static uint32_t g_subFailCount;

void GXM_SubAllocTakeStats(uint64_t *directUs, uint32_t *directN,
                           uint64_t *slabUs, uint32_t *slabN,
                           uint64_t *failUs, uint32_t *failN)
{
	if (failUs)   *failUs   = g_subFailUs;
	if (failN)    *failN    = g_subFailCount;
	g_subFailUs = 0; g_subFailCount = 0;
	if (directUs) *directUs = g_subDirectUs;
	if (directN)  *directN  = g_subDirectCount;
	if (slabUs)   *slabUs   = g_slabNewUs;
	if (slabN)    *slabN    = g_slabNewCount;
	g_subDirectUs = 0; g_subDirectCount = 0;
	g_slabNewUs = 0;   g_slabNewCount = 0;
}

static sub_slab *
slab_new(GXM_MemPool pool, SceGxmMemoryAttribFlags attribs, unsigned want)
{
	unsigned size = SUB_SLAB_BYTES;
	sub_slab *s;
	SceUID uid = -1;
	void *base;
	int index;

	/* Handles keep their table index, so reuse a vacant slot without moving
	 * live entries. Freed slabs must not consume the lifetime slot budget. */
	for (index = 0; index < g_slab_count[pool]; index++)
		if (g_slabs[pool][index].base == NULL)
			break;
	if (index >= SUB_MAX_SLABS)
		return NULL;
	if (want > size)
		size = ALIGN_UP(want, SUB_ALIGN);

	base = GXM_MemAlloc(pool, size, attribs, &uid);
	if (base == NULL) {
		/* Try one smaller slab before giving up: near the end of a pool there
		 * may be room for 1 MiB but not 4. */
		if (size > 1024u * 1024u) {
			size = 1024u * 1024u;
			if (want <= size)
				base = GXM_MemAlloc(pool, size, attribs, &uid);
		}
		if (base == NULL)
			return NULL;
	}

	if (index == g_slab_count[pool])
		g_slab_count[pool]++;
	s = &g_slabs[pool][index];
	memset(s, 0, sizeof(*s));
	s->uid     = uid;
	s->base    = (unsigned char *) base;
	s->size    = size;
	s->used    = 0;
	s->attribs = attribs;
	s->nfree   = 1;
	s->freelist[0].offset = 0;
	s->freelist[0].length = size;
	return s;
}

/* A few freed whole-memblock allocations, kept for reuse instead of handed back.
 *
 * MEASURED REASON. Textures churn during gameplay -- `texwork this second -- create
 * 116ms (3 textures)` with the live count flat at 905, and AddDisposeTexture appearing
 * in the same frames -- so the same sizes are allocated and released repeatedly. Each
 * kernel allocation costs **40 ms** once the partition is nearly full (measured:
 * `direct memblock 40008us x1`), which lands inside a frame as a 112-135 ms hitch.
 *
 * Sub-slab allocations were already effectively pooled: GXM_SubFree gives the run back
 * and the slab stays. Only requests at or above SUB_DIRECT_BYTES own a memblock and were
 * being returned to the kernel, so those are the ones that pay the price twice.
 *
 * BOUNDED ON PURPose. Holding memory back is not free -- this port reaches a level with
 * CDRAM at zero and a few MiB left in USER_RW -- so the cache is small, exact-size only,
 * and per pool. Exact-size matching is what makes it safe to hand the block straight back
 * out: no splitting, no partial reuse, no fragmentation introduced. */
#define SUB_CACHE_SLOTS 4

typedef struct {
	void        *base;
	SceUID       uid;
	unsigned     size;
	SceGxmMemoryAttribFlags attribs;
	int          valid;
} sub_cached_block;

static sub_cached_block g_cache[SUB_POOLS][SUB_CACHE_SLOTS];
static unsigned int     g_cacheHits;
static unsigned int     g_cacheMisses;

/* Take a cached block of exactly this size and attribs, or return 0. */
static int
cache_take (GXM_MemPool pool, unsigned size, SceGxmMemoryAttribFlags attribs,
            void **out_base, SceUID *out_uid)
{
	int i;

	for (i = 0; i < SUB_CACHE_SLOTS; i++) {
		sub_cached_block *c = &g_cache[pool][i];
		if (c->valid && c->size == size && c->attribs == attribs) {
			*out_base = c->base;
			*out_uid  = c->uid;
			c->valid  = 0;
			g_cacheHits += 1;
			return 1;
		}
	}
	g_cacheMisses += 1;
	return 0;
}

/* Keep a freed block if there is room; otherwise say so and let the caller free it. */
static int
cache_put (GXM_MemPool pool, void *base, SceUID uid, unsigned size,
           SceGxmMemoryAttribFlags attribs)
{
	int i;

	/* MEASURED AND DISABLED. The theory was that gameplay churns whole-memblock
	 * allocations -- `create 116ms (3 textures)` with the live count flat at 905 and
	 * AddDisposeTexture in the same frames -- so recycling them would remove a 40 ms
	 * kernel allocation from inside a frame. On hardware the cache reported
	 * **recycled 0 (missed 1)**: only one direct allocation happens per hitch window
	 * and nothing of that size was freed beforehand, so there is nothing to recycle.
	 *
	 * With zero hits it is not neutral, it is harmful: holding blocks back in a port
	 * that reaches a level with a few MiB free in USER_RW makes the allocations that
	 * DO happen slower. So frees go straight to the kernel, as before.
	 *
	 * The machinery is left in place and inert because the measurement is the useful
	 * part -- and because the real cost turned out to be elsewhere: `new slab
	 * 72200us` against `direct memblock 36980us`, i.e. slab CREATION dominates, and
	 * this cache never touched that path. */
	(void) pool; (void) base; (void) uid; (void) size; (void) attribs;
	return 0;

	for (i = 0; i < SUB_CACHE_SLOTS; i++) {
		sub_cached_block *c = &g_cache[pool][i];
		if (!c->valid) {
			c->base = base; c->uid = uid; c->size = size;
			c->attribs = attribs; c->valid = 1;
			return 1;
		}
	}
	return 0;
}

void GXM_SubCacheStats (unsigned int *hits, unsigned int *misses)
{
	if (hits)   *hits   = g_cacheHits;
	if (misses) *misses = g_cacheMisses;
	g_cacheHits = 0;
	g_cacheMisses = 0;
}

/* ---------------------------------------------------------------- public */

void *
GXM_SubAllocExisting(
	GXM_MemPool pool,
	size_t size,
	SceGxmMemoryAttribFlags attribs,
	GXM_SubHandle *out
) {
	unsigned need;
	int i;

	if (out == NULL)
		return NULL;
	memset(out, 0, sizeof(*out));
	out->slab = -1;
	out->uid = -1;
	out->pool = (unsigned char) pool;
	if (size == 0 || size >= SUB_DIRECT_BYTES || (unsigned) pool >= SUB_POOLS)
		return NULL;
	need = (unsigned) ALIGN_UP(size, SUB_ALIGN);

	/* Access flags belong to the mapping, so only reuse matching slabs. */
	for (i = 0; i < g_slab_count[pool]; i++) {
		sub_slab *s = &g_slabs[pool][i];
		long off;

		if (s->base == NULL || s->attribs != attribs)
			continue;
		off = run_take(s, need);
		if (off < 0)
			continue;
		s->used += need;
		out->base   = s->base + off;
		out->uid    = s->uid;
		out->size   = need;
		out->slab   = i;
		out->offset = (unsigned) off;
		return out->base;
	}

	return NULL;
}

void *
GXM_SubAlloc(
	GXM_MemPool pool,
	size_t size,
	SceGxmMemoryAttribFlags attribs,
	GXM_SubHandle *out
) {
	unsigned need;

	if (out == NULL)
		return NULL;
	memset(out, 0, sizeof(*out));
	out->slab = -1;
	out->uid  = -1;
	out->pool = (unsigned char) pool;
	if (size == 0 || (unsigned) pool >= SUB_POOLS)
		return NULL;

	/* Big enough to own a memblock: the rounding is a small fraction of it and
	 * it would carve up a slab badly. */
	if (size >= SUB_DIRECT_BYTES) {
		SceUID uid = -1;
		void *base;
		uint64_t dt0_;

		/* A recycled block first: exact size, same attribs, no kernel call. This is
		 * the 40 ms per allocation that shows up as a gameplay hitch. */
		if (cache_take (pool, (unsigned) size, attribs, &base, &uid)) {
			out->base    = base;
			out->uid     = uid;
			out->size    = (unsigned) size;
			out->slab    = -1;
			out->offset  = 0;
			out->pool    = (unsigned char) pool;
			out->attribs = (unsigned int) attribs;
			return base;
		}

		dt0_ = (uint64_t) sceKernelGetProcessTimeWide();
		base = GXM_MemAlloc(pool, size, attribs, &uid);
		if (base == NULL) {
			g_subFailUs += (uint64_t) sceKernelGetProcessTimeWide() - dt0_;
			g_subFailCount += 1;
		} else {
			g_subDirectUs += (uint64_t) sceKernelGetProcessTimeWide() - dt0_;
			g_subDirectCount += 1;
		}
		if (base == NULL)
			return NULL;
		out->base   = base;
		out->uid    = uid;
		out->size   = (unsigned) size;
		out->slab   = -1;
		out->offset = 0;
		out->attribs = (unsigned int) attribs;
		return base;
	}

	need = (unsigned) ALIGN_UP(size, SUB_ALIGN);

	if (GXM_SubAllocExisting(pool, size, attribs, out) != NULL)
		return out->base;

	{
		sub_slab *s;
		long off;
		uint64_t st0_ = (uint64_t) sceKernelGetProcessTimeWide();
		s = slab_new(pool, attribs, need);
		/* NO SPARE SLAB HERE. It was tried: create one extra alongside the demanded
		 * one, on the reasoning that a slab is only created because demand proved it
		 * necessary, so the frame already paying ~72 ms could pay for two and leave
		 * the next demand free.
		 *
		 * Hardware said the premise was wrong. The hitch simply doubled --
		 * `new slab 143244us` against `new slab 72200us` -- and there was no second
		 * allocation window for the spare to absorb: slab demand here is a one-off,
		 * not a burst. It also took USER_RW from 4096K to 3072K free, which on this
		 * port makes every later allocation slower.
		 *
		 * Together with the earlier timer-based pre-warm (reserve at overlay-end;
		 * consumed by the rest of the load) that is both obvious shapes of "allocate
		 * it earlier" measured and rejected. The 72 ms is slow *because the partition
		 * is nearly full* -- during loading the same call averages 0.48 ms -- so the
		 * lever is total residency, not allocation timing. 905 live textures and
		 * 93 MB of pixels, with CDRAM at zero. */
		if (s == NULL) {
			g_subFailUs += (uint64_t) sceKernelGetProcessTimeWide() - st0_;
			g_subFailCount += 1;
		} else {
			g_slabNewUs += (uint64_t) sceKernelGetProcessTimeWide() - st0_;
			g_slabNewCount += 1;
		}

		if (s == NULL)
			return NULL;
		off = run_take(s, need);
		if (off < 0)
			return NULL;        /* a fresh slab cannot fail to fit `need` */
		s->used += need;
		out->base   = s->base + off;
		out->uid    = s->uid;
		out->size   = need;
		out->slab   = (int) (s - g_slabs[pool]);
		out->offset = (unsigned) off;
		return out->base;
	}
}

/* Create `count` empty slabs in `pool` now, so a later allocation finds room without
 * entering the kernel.
 *
 * WHY, MEASURED. A successful slab allocation costs about 4 ms during loading and
 * **72-76 ms during gameplay**, on identical code -- because by then the partition it
 * comes from is nearly full (`free USER_RW 7168K CDRAM 0K`). That 72 ms lands inside a
 * frame and shows up as a 200-260 ms hitch.
 *
 * The point is NOT that pre-warming is cheaper. It may well cost the same 72 ms. The point
 * is *when* it is paid: a 72 ms stall on the loading screen is invisible, and the same
 * stall in a gameplay frame is a visible hitch. Moving it is the whole benefit, so this is
 * worth doing even if it turns out to be just as slow here.
 *
 * FOOTPRINT-NEUTRAL ONLY IF THE SLAB WOULD HAVE BEEN ALLOCATED ANYWAY. Reserving a slab
 * that never gets used wastes 4 MiB, and this port has ended runs with 7 MiB free in
 * USER_RW -- so the count is deliberately small and caller-chosen, not generous. Reports
 * what it actually did, because a pre-warm that silently failed would look like a
 * pre-warm that did not help.
 *
 * Returns the number of slabs created. */
int GXM_SubPrewarm(GXM_MemPool pool, SceGxmMemoryAttribFlags attribs, int count)
{
	int made = 0;

	if ((unsigned) pool >= SUB_POOLS || count <= 0)
		return 0;
	while (made < count) {
		uint64_t t0 = (uint64_t) sceKernelGetProcessTimeWide();
		sub_slab *s = slab_new(pool, attribs, 1);
		uint64_t us = (uint64_t) sceKernelGetProcessTimeWide() - t0;

		if (s == NULL) {
			g_subFailUs += us;
			g_subFailCount += 1;
			break;
		}
		g_slabNewUs += us;
		g_slabNewCount += 1;
		made += 1;
	}
	return made;
}

void
GXM_SubFree(GXM_SubHandle *h)
{
	sub_slab *s;

	if (h == NULL || h->base == NULL)
		return;

	if (h->slab < 0) {
		/* Offer it for reuse first. Only an exact size AND the same attribs are ever
		 * handed back out, so a cached block cannot fragment anything and cannot be
		 * mapped for the wrong access; a full cache frees to the kernel as before. */
		if (!cache_put ((GXM_MemPool) h->pool, h->base, h->uid, h->size,
		                (SceGxmMemoryAttribFlags) h->attribs))
			GXM_MemFree(h->uid);
		memset(h, 0, sizeof(*h));
		h->slab = -1;
		h->uid  = -1;
		return;
	}

	if ((unsigned) h->pool >= SUB_POOLS || h->slab >= g_slab_count[h->pool]) {
		memset(h, 0, sizeof(*h));
		h->slab = -1;
		return;
	}
	s = &g_slabs[h->pool][h->slab];
	run_insert(s, h->offset, h->size);
	if (s->used >= h->size)
		s->used -= h->size;
	else
		s->used = 0;

	/* Give the slab back once nothing is left in it. Without this the port
	 * would hold every slab it ever needed for the life of the process, which
	 * on a fixed budget is the same as leaking. */
	if (s->used == 0 && s->nfree == 1 && s->freelist[0].length == s->size) {
		GXM_MemFree(s->uid);
		s->base = NULL;
		s->uid  = -1;
		s->size = 0;
		s->nfree = 0;
	}

	memset(h, 0, sizeof(*h));
	h->slab = -1;
	h->uid  = -1;
}

void
GXM_SubStats(GXM_MemPool pool, size_t *out_used, size_t *out_reserved,
             int *out_slabs)
{
	size_t used = 0, reserved = 0;
	int live = 0, i;

	if ((unsigned) pool < SUB_POOLS) {
		for (i = 0; i < g_slab_count[pool]; i++) {
			if (g_slabs[pool][i].base == NULL)
				continue;
			live += 1;
			used     += g_slabs[pool][i].used;
			reserved += g_slabs[pool][i].size;
		}
	}
	if (out_used)     *out_used = used;
	if (out_reserved) *out_reserved = reserved;
	if (out_slabs)    *out_slabs = live;
}
