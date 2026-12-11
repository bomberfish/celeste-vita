/* celeste-vita: GPU-visible memory helpers for the FNA3D GXM backend.
 *
 * Every buffer the GPU reads must live in a kernel memblock that has been
 * handed to sceGxmMapMemory. Allocation granularity differs per pool, and
 * getting it wrong fails at map time rather than alloc time, so all of that
 * is centralised here.
 */
#ifndef GXM_MEM_H
#define GXM_MEM_H

#include <psp2/gxm.h>
#include <psp2/kernel/sysmem.h>
#include <stddef.h>
#include <stdint.h>

/* Which physical pool an allocation should come from.
 *
 * CDRAM is 128MB of fast video memory: right for render targets and the
 * display buffers. LPDDR (main RAM) is larger and is where textures and
 * vertex data live -- Celeste's atlases alone would exhaust CDRAM. */
typedef enum GXM_MemPool
{
	GXM_MEM_LPDDR_RW,   /* main RAM, CPU cached      */
	GXM_MEM_LPDDR_RW_UNCACHED,
	GXM_MEM_CDRAM_RW,   /* video memory, 256KB grain */
	/* Physically contiguous main RAM, 1 MiB grain.
	 *
	 * A THIRD budget, separate from both USER_RW and CDRAM, and this port never
	 * touched it: every memory sample taken on hardware reported
	 * "phycont 26624K" free, unchanged, from boot to failure -- 26 MiB idle while
	 * the other two pools were simultaneously at zero. Uncached (NC), so it suits
	 * surfaces the GPU writes and the CPU rarely reads. */
	GXM_MEM_PHYCONT_NC_RW
} GXM_MemPool;

/* Allocates GPU-mapped memory. Returns the CPU-visible base address, or NULL.
 * `uid` receives the memblock id needed to free it. */
void *GXM_MemAlloc(
	GXM_MemPool pool,
	size_t size,
	SceGxmMemoryAttribFlags attribs,
	SceUID *uid
);

void GXM_MemFree(SceUID uid);

/* USSE (shader execution unit) memory. The shader patcher needs separate
 * vertex and fragment USSE regions, and each mapping yields an offset that
 * must be handed back to GXM rather than the address. */
void *GXM_VertexUsseAlloc(size_t size, SceUID *uid, unsigned int *usseOffset);
void *GXM_FragmentUsseAlloc(size_t size, SceUID *uid, unsigned int *usseOffset);
void GXM_VertexUsseFree(SceUID uid, void *base, size_t size);
void GXM_FragmentUsseFree(SceUID uid, void *base, size_t size);

/* Total bytes currently handed out, for the on-screen memory overlay and for
 * diagnosing out-of-memory on a console with no swap. */
size_t GXM_MemAllocated(GXM_MemPool pool);

/* The largest this pool has ever held. The device's budget is fixed at boot, so
 * the peak is what decides whether the port fits, and a spike during a level
 * load is invisible in the current figure. */
size_t GXM_MemPeakAllocated(GXM_MemPool pool);

/* Non-zero when the per-block pool table overflowed and the figures above may
 * under-report. Print alongside them rather than trusting them silently. */
int GXM_MemAccountingSuspect(void);

#endif /* GXM_MEM_H */
