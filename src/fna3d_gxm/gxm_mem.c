#include "gxm_mem.h"

#include <psp2/kernel/sysmem.h>
#include <string.h>

/* GXM requires 4KB alignment for LPDDR mappings and 256KB for CDRAM. */
#define ALIGN_UP(value, align) (((value) + ((align) - 1)) & ~((align) - 1))

#define MAX_TRACKED 4

static size_t allocated[MAX_TRACKED];

/* High-water marks, never decremented.
 *
 * What matters on this console is not what is held right now but the largest
 * the port has ever asked for: the app's budget is fixed at boot and an
 * allocation that fails there fails on the device, in the player's hands, with
 * no swap to fall back on. Current use alone hides a spike that only happens
 * during a level transition. */
static size_t peak[MAX_TRACKED];

/* Which pool each live block came from.
 *
 * sceKernel cannot tell us, so GXM_MemFree used to decrement the LPDDR counter
 * for every block whatever its origin. That left the CDRAM and uncached figures
 * as allocation-only high-water marks while they were reported -- and read, and
 * reasoned from -- as current residency, and it let LPDDR's counter be driven
 * down by frees of CDRAM blocks. Real memory decisions in this port were taken
 * off those numbers, so this table makes the counters mean what they say.
 *
 * Linear scan: direct allocations are few now that textures and static buffers
 * come from the suballocator, and a free is already several kernel calls deep. */
#define MAX_LIVE_BLOCKS 512

typedef struct {
	SceUID uid;
	unsigned char pool;
	size_t size;
} live_block;

static live_block live[MAX_LIVE_BLOCKS];
static int live_overflowed;

void *GXM_MemAlloc(
	GXM_MemPool pool,
	size_t size,
	SceGxmMemoryAttribFlags attribs,
	SceUID *uid
) {
	SceKernelMemBlockType type;
	size_t alignedSize;
	void *base = NULL;
	SceUID block;

	switch (pool)
	{
	case GXM_MEM_CDRAM_RW:
		type = SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW;
		alignedSize = ALIGN_UP(size, 256 * 1024);
		break;
	case GXM_MEM_PHYCONT_NC_RW:
		/* 1 MiB grain, and a pool of its own -- see the enum comment. */
		type = SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW;
		alignedSize = ALIGN_UP(size, 1024 * 1024);
		break;
	case GXM_MEM_LPDDR_RW_UNCACHED:
		type = SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE;
		alignedSize = ALIGN_UP(size, 4 * 1024);
		break;
	case GXM_MEM_LPDDR_RW:
	default:
		type = SCE_KERNEL_MEMBLOCK_TYPE_USER_RW;
		alignedSize = ALIGN_UP(size, 4 * 1024);
		break;
	}

	block = sceKernelAllocMemBlock("celeste_gxm", type, alignedSize, NULL);
	if (block < 0)
	{
		*uid = -1;
		return NULL;
	}
	if (sceKernelGetMemBlockBase(block, &base) < 0)
	{
		sceKernelFreeMemBlock(block);
		*uid = -1;
		return NULL;
	}
	if (sceGxmMapMemory(base, alignedSize, attribs) < 0)
	{
		sceKernelFreeMemBlock(block);
		*uid = -1;
		return NULL;
	}

	allocated[pool] += alignedSize;
	if (allocated[pool] > peak[pool])
	{
		peak[pool] = allocated[pool];
	}
	{
		int i, at_slot = -1;

		for (i = 0; i < MAX_LIVE_BLOCKS; i++)
		{
			if (live[i].uid <= 0) { at_slot = i; break; }
		}
		if (at_slot >= 0)
		{
			live[at_slot].uid = block;
			live[at_slot].pool = (unsigned char) pool;
			live[at_slot].size = alignedSize;
		}
		else
		{
			/* Past this point the counters drift, and a silently drifting
			 * memory report is worse than none, so it is flagged instead. */
			live_overflowed = 1;
		}
	}
	*uid = block;
	return base;
}

void GXM_MemFree(SceUID uid)
{
	void *base = NULL;
	int i;

	if (uid < 0) return;

	if (sceKernelGetMemBlockBase(uid, &base) == 0)
	{
		/* Decrement the pool this block actually came from. */
		for (i = 0; i < MAX_LIVE_BLOCKS; i++)
		{
			if (live[i].uid != uid)
				continue;
			if (allocated[live[i].pool] >= live[i].size)
				allocated[live[i].pool] -= live[i].size;
			else
				allocated[live[i].pool] = 0;
			live[i].uid = 0;
			break;
		}
		sceGxmUnmapMemory(base);
	}
	sceKernelFreeMemBlock(uid);
}

int GXM_MemAccountingSuspect(void)
{
	return live_overflowed;
}

void *GXM_VertexUsseAlloc(size_t size, SceUID *uid, unsigned int *usseOffset)
{
	void *base = NULL;
	SceUID block;
	size_t alignedSize = ALIGN_UP(size, 4 * 1024);

	block = sceKernelAllocMemBlock(
		"celeste_vertex_usse",
		SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
		alignedSize,
		NULL
	);
	if (block < 0) { *uid = -1; return NULL; }
	if (sceKernelGetMemBlockBase(block, &base) < 0)
	{
		sceKernelFreeMemBlock(block);
		*uid = -1;
		return NULL;
	}
	if (sceGxmMapVertexUsseMemory(base, alignedSize, usseOffset) < 0)
	{
		sceKernelFreeMemBlock(block);
		*uid = -1;
		return NULL;
	}
	*uid = block;
	return base;
}

void *GXM_FragmentUsseAlloc(size_t size, SceUID *uid, unsigned int *usseOffset)
{
	void *base = NULL;
	SceUID block;
	size_t alignedSize = ALIGN_UP(size, 4 * 1024);

	block = sceKernelAllocMemBlock(
		"celeste_fragment_usse",
		SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
		alignedSize,
		NULL
	);
	if (block < 0) { *uid = -1; return NULL; }
	if (sceKernelGetMemBlockBase(block, &base) < 0)
	{
		sceKernelFreeMemBlock(block);
		*uid = -1;
		return NULL;
	}
	if (sceGxmMapFragmentUsseMemory(base, alignedSize, usseOffset) < 0)
	{
		sceKernelFreeMemBlock(block);
		*uid = -1;
		return NULL;
	}
	*uid = block;
	return base;
}

void GXM_VertexUsseFree(SceUID uid, void *base, size_t size)
{
	(void) size;
	if (uid < 0) return;
	if (base) sceGxmUnmapVertexUsseMemory(base);
	sceKernelFreeMemBlock(uid);
}

void GXM_FragmentUsseFree(SceUID uid, void *base, size_t size)
{
	(void) size;
	if (uid < 0) return;
	if (base) sceGxmUnmapFragmentUsseMemory(base);
	sceKernelFreeMemBlock(uid);
}

size_t GXM_MemAllocated(GXM_MemPool pool)
{
	return (pool < MAX_TRACKED) ? allocated[pool] : 0;
}

size_t GXM_MemPeakAllocated(GXM_MemPool pool)
{
	return (pool < MAX_TRACKED) ? peak[pool] : 0;
}
