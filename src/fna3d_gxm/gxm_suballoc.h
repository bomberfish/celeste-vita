/* Suballocating texture memory out of large GXM memblocks.
 *
 * WHY THIS EXISTS -- the measurement, because the number is the whole argument.
 *
 * A CDRAM memblock's size is rounded up to 256 KiB (gxm_mem.c, and it is a
 * kernel requirement, not a choice). One memblock per texture therefore costs
 * 256 KiB for a 5 KiB sprite. Celeste's startup working set is 868 textures
 * totalling 78.8 MiB of actual pixels, and measured over the staged content that
 * becomes:
 *
 *     Portraits/     736 files    20.25 MiB actual ->  197.00 MiB allocated
 *     Checkpoints/    80 files     2.85 MiB actual ->   21.75 MiB allocated
 *     Mountain/       36 files     6.34 MiB actual ->   11.50 MiB allocated
 *     ... 4 big atlases            48.00 MiB actual ->   48.00 MiB allocated
 *     TOTAL          868 files    78.76 MiB actual ->  281.75 MiB allocated
 *
 * 203 MiB of that is rounding. The texture budget is 96 MiB (CDRAM is ~112 MiB
 * and display buffers plus render targets take the rest), so the working set
 * fits comfortably as data and cannot possibly fit as allocations.
 *
 * This is also why shrinking assets barely helped. Halving a 5 KiB portrait to
 * 1.3 KiB does not change its 256 KiB footprint, which is exactly what the
 * hardware showed: two rounds of asset reduction moved the CDRAM peak by zero
 * bytes -- 98304K both times -- and the failure by one atlas group.
 *
 * HOW
 *
 * Allocate slabs of several MiB and carve textures out of them, so the 256 KiB
 * rounding is paid once per slab instead of once per texture. Sub-allocations
 * are 4 KiB-aligned, which is far more than sceGxm needs
 * (SCE_GXM_TEXTURE_ALIGNMENT is 16) and keeps the per-texture waste at ~2 KiB
 * average instead of ~250 KiB.
 *
 * sceGxmMapMemory is called once per slab rather than once per texture, which
 * also removes 868 GPU mappings.
 *
 * Allocations at or above SUB_DIRECT_BYTES get their own memblock: for those the
 * rounding is a small fraction, they would fragment a slab badly, and the four
 * big atlases are exactly page-sized anyway.
 */

#ifndef GXM_SUBALLOC_H
#define GXM_SUBALLOC_H

#include "gxm_mem.h"

#include <stddef.h>
#include <psp2/types.h>

/* At or above this, an allocation gets a memblock of its own. */
#define SUB_DIRECT_BYTES (1024u * 1024u)

/* What a caller must keep in order to free. Treat as opaque. */
typedef struct {
	void      *base;      /* NULL when the allocation failed              */
	SceUID     uid;       /* own memblock when direct, else the slab's     */
	unsigned   size;      /* aligned length actually reserved             */
	int        slab;      /* index into the pool's slab table, -1 = direct */
	unsigned   offset;    /* byte offset within that slab                 */
	unsigned char pool;
	/* The GPU mapping flags this block was created with. Recorded so a freed
	 * whole-memblock allocation can only be recycled for a request wanting the
	 * SAME mapping -- reusing a block under different attribs would hand the GPU
	 * memory mapped for the wrong access. */
	unsigned int attribs;
} GXM_SubHandle;

/* Returns the base pointer, or NULL. On success *out describes the allocation
 * and must be passed to GXM_SubFree exactly once. */
void *GXM_SubAlloc(
	GXM_MemPool pool,
	size_t size,
	SceGxmMemoryAttribFlags attribs,
	GXM_SubHandle *out
);

/* Reuse space in existing slabs without reserving or mapping more memory.
 * A miss leaves an empty handle; direct allocations are not served here. */
void *GXM_SubAllocExisting(
	GXM_MemPool pool,
	size_t size,
	SceGxmMemoryAttribFlags attribs,
	GXM_SubHandle *out
);

/* Idempotent: safe on a zeroed handle and on one already freed. */
void GXM_SubFree(GXM_SubHandle *h);

/* Diagnostics: bytes handed out, bytes held in slabs, and slab count. Lets a
 * failure report say whether the pool is genuinely full or merely fragmented,
 * which need different fixes. */
void GXM_SubStats(
	GXM_MemPool pool,
	size_t *out_used,
	size_t *out_reserved,
	int *out_slabs
);

/* Live sampled textures and the pixel bytes they hold (render targets excluded).
 * Compare against what the staged content weighs: a large gap means textures are
 * being loaded beyond the expected set, or not released. */
void GXM_TextureResidency(int *out_count, size_t *out_bytes);

/* Includes every retained buffer copy used for asynchronous GPU uploads. */
void GXM_BufferResidency(int *slots, size_t *bytes, size_t *dynamicBytes);

/* Time and call count for the two allocation paths that enter the kernel, since
 * the last call. Reading them clears them. */
void GXM_SubAllocTakeStats(uint64_t *directUs, uint32_t *directN,
                           uint64_t *slabUs, uint32_t *slabN,
                           uint64_t *failUs, uint32_t *failN);

/* Pre-create empty slabs so a later allocation does not enter the kernel. Returns
 * how many were made. See the definition for why this is worth doing even when
 * pre-warming costs the same as allocating late. */
int GXM_SubPrewarm(GXM_MemPool pool, SceGxmMemoryAttribFlags attribs, int count);

/* Recycled whole-memblock hits and misses since the last call; reading clears.
 * A hit is a 40 ms kernel allocation that did not happen. */
void GXM_SubCacheStats (unsigned int *hits, unsigned int *misses);

#endif /* GXM_SUBALLOC_H */
