/* Exercise slab ownership without a Vita. Build with ASan and UBSan. */
#include "gxm_suballoc.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *blocks[256];
static unsigned allocations;
static unsigned attempts;
static unsigned releases;
static int refuse_allocations;

uint64_t sceKernelGetProcessTimeWide(void)
{
    static uint64_t ticks;
    return ++ticks;
}

void *GXM_MemAlloc(GXM_MemPool pool, size_t size,
                  SceGxmMemoryAttribFlags attributes, SceUID *uid)
{
    (void) pool;
    (void) attributes;
    *uid = -1;
    attempts++;
    if (refuse_allocations)
        return NULL;
    for (unsigned i = 1; i < 256; i++)
    {
        if (!blocks[i])
        {
            blocks[i] = malloc(size);
            assert(blocks[i]);
            allocations++;
            *uid = (SceUID) i;
            return blocks[i];
        }
    }
    abort();
}

void GXM_MemFree(SceUID uid)
{
    assert(uid > 0 && uid < 256 && blocks[uid]);
    free(blocks[uid]);
    blocks[uid] = NULL;
    releases++;
}

static void churn(void)
{
    for (unsigned i = 0; i < 200; i++)
    {
        GXM_SubHandle handle;
        assert(GXM_SubAlloc(GXM_MEM_CDRAM_RW, 4096, 1, &handle));
        memset(handle.base, (int) i, handle.size);
        GXM_SubFree(&handle);
        GXM_SubFree(&handle);
        size_t used, reserved;
        int slabs;
        GXM_SubStats(GXM_MEM_CDRAM_RW, &used, &reserved, &slabs);
        assert(!used && !reserved && !slabs);
    }
}

static void reuse_holes(void)
{
    GXM_SubHandle older, later, replacement;
    assert(GXM_SubAlloc(GXM_MEM_LPDDR_RW, 4096, 1, &older));
    /* Different GPU access flags require a different slab. */
    assert(GXM_SubAlloc(GXM_MEM_LPDDR_RW, 4096, 3, &later));
    memset(later.base, 0x5a, later.size);
    GXM_SubFree(&older);
    assert(GXM_SubAlloc(GXM_MEM_LPDDR_RW, 4096, 1, &replacement));
    assert(replacement.base != later.base);
    memset(replacement.base, 0xa5, replacement.size);
    GXM_SubFree(&replacement);
    for (unsigned i = 0; i < later.size; i++)
        assert(((unsigned char *) later.base)[i] == 0x5a);
    GXM_SubFree(&later);
    size_t used, reserved;
    GXM_SubStats(GXM_MEM_LPDDR_RW, &used, &reserved, NULL);
    assert(!used && !reserved);
}

static void reuse_under_pressure(void)
{
    GXM_SubHandle handles[8];
    for (unsigned i = 0; i < 8; i++)
        assert(GXM_SubAlloc(GXM_MEM_PHYCONT_NC_RW, 512 * 1024, 3, &handles[i]));
    void *hole = handles[3].base;
    GXM_SubFree(&handles[3]);
    refuse_allocations = 1;
    GXM_SubHandle denied;
    unsigned before = attempts;
    assert(!GXM_SubAllocExisting(GXM_MEM_PHYCONT_NC_RW, 4096, 1, &denied));
    assert(GXM_SubAllocExisting(GXM_MEM_PHYCONT_NC_RW, 512 * 1024, 3, &handles[3]) == hole);
    assert(!GXM_SubAllocExisting(GXM_MEM_PHYCONT_NC_RW, 4096, 3, &denied));
    assert(attempts == before);
    assert(!GXM_SubAlloc(GXM_MEM_PHYCONT_NC_RW, 4096, 3, &denied));
    refuse_allocations = 0;
    for (unsigned i = 0; i < 8; i++)
        GXM_SubFree(&handles[i]);
}

static void capacity_and_prewarm(void)
{
    GXM_SubHandle handles[48], denied;
    for (unsigned i = 0; i < 48; i++)
        assert(GXM_SubAlloc(GXM_MEM_LPDDR_RW_UNCACHED, 4096, i + 1, &handles[i]));
    assert(!GXM_SubAlloc(GXM_MEM_LPDDR_RW_UNCACHED, 4096, 49, &denied));
    GXM_SubFree(&handles[12]);
    assert(GXM_SubPrewarm(GXM_MEM_LPDDR_RW_UNCACHED, 13, 1) == 1);
    assert(GXM_SubAllocExisting(GXM_MEM_LPDDR_RW_UNCACHED, 4096, 13, &handles[12]));
    for (unsigned i = 0; i < 48; i++)
        GXM_SubFree(&handles[i]);
}

int main(void)
{
    churn();
    reuse_holes();
    reuse_under_pressure();
    capacity_and_prewarm();
    assert(allocations == releases);
    puts("PASS: 200 slab lifetimes, hole reuse, independent ownership, pressure, capacity, prewarm");
    return 0;
}
