// Force large-block failures and check real allocation, reuse and flush bounds.
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int SceUID;
typedef size_t SceSize;

#define MIB (1024u * 1024u)

static struct { unsigned char *base; size_t size; } blocks[12];
static size_t budget, committed, last_sync;
static int block_count, g_inited = 1, write_depth;
static const char *g_write_phase;
static unsigned int g_phase_tick, g_flush_bytes;

static void lock(void) {}
static void unlock(void) {}
static void monovita_logf(const char *format, ...) { (void) format; }
static uint64_t sceKernelGetProcessTimeWide(void) { return 0; }
void vita_codeman_begin_write(void) { write_depth++; }
void vita_codeman_end_write(void) { assert(write_depth > 0); write_depth--; }

static SceUID sceKernelAllocMemBlockForVM(const char *name, SceSize size)
{
    (void) name;
    assert(size % MIB == 0);
    if (size > budget - committed)
        return -1;
    assert(block_count < 12);
    unsigned char *base = malloc(size);
    assert(base);
    memset(base, 0xa5, size);
    blocks[block_count].base = base;
    blocks[block_count].size = size;
    committed += size;
    return ++block_count;
}

static int sceKernelGetMemBlockBase(SceUID uid, void **base)
{
    *base = blocks[uid - 1].base;
    return 0;
}

static int sceKernelFreeMemBlock(SceUID uid)
{
    committed -= blocks[uid - 1].size;
    free(blocks[uid - 1].base);
    blocks[uid - 1].base = NULL;
    return 0;
}

static int sceKernelSyncVMDomain(SceUID uid, void *base, SceSize size)
{
    uintptr_t offset = (uintptr_t) base - (uintptr_t) blocks[uid - 1].base;
    assert(write_depth > 0);
    assert(offset <= blocks[uid - 1].size);
    assert(size <= blocks[uid - 1].size - offset);
    last_sync = size;
    return 0;
}

#include "codeman-under-test.inc"

static void reset(size_t capacity)
{
    for (int i = 0; i < block_count; i++)
        free(blocks[i].base);
    memset(blocks, 0, sizeof(blocks));
    memset(g_slabs, 0, sizeof(g_slabs));
    for (int i = 0; i < VITA_CODE_MAX_SLABS; i++)
        g_slabs[i].uid = -1;
    block_count = g_slab_count = 0;
    committed = 0;
    budget = capacity;
    assert(write_depth == 0);
}

static void stats(size_t reserved, size_t used, int slabs)
{
    size_t actual_reserved, actual_used;
    int actual_slabs;
    vita_codeman_stats(&actual_reserved, &actual_used, &actual_slabs);
    assert(actual_reserved == reserved && actual_used == used && actual_slabs == slabs);
}

int main(void)
{
    // Entering an easier room first must not reserve a wasteful second 4 MiB.
    reset(8 * MIB);
    assert(vita_codeman_alloc(NULL, 4 * MIB));
    assert(vita_codeman_alloc(NULL, CODE_PAGE_SIZE));
    stats(5 * MIB, 4 * MIB + CODE_PAGE_SIZE, 2);

    reset(5 * MIB);
    unsigned char *large = vita_codeman_alloc(NULL, 4 * MIB);
    unsigned char *small = vita_codeman_alloc(NULL, CODE_PAGE_SIZE);
    assert(large && small && block_count == 2);
    stats(5 * MIB, 4 * MIB + CODE_PAGE_SIZE, 2);
    assert(vita_codeman_owns(small + MIB - 1));
    assert(!vita_codeman_owns(small + MIB));
    assert(vita_codeman_alloc(small + CODE_PAGE_SIZE, MIB - CODE_PAGE_SIZE) ==
           small + CODE_PAGE_SIZE);
    assert(!vita_codeman_alloc(small + MIB, CODE_PAGE_SIZE));
    stats(5 * MIB, 5 * MIB, 2);

    // A range crossing a small slab must not mark or flush nonexistent pages.
    vita_codeman_free(small + MIB - CODE_PAGE_SIZE, 2 * CODE_PAGE_SIZE);
    stats(5 * MIB, 5 * MIB, 2);
    vita_codeman_flush_icache(small + MIB - CODE_PAGE_SIZE, 2 * CODE_PAGE_SIZE);
    assert(last_sync == CODE_PAGE_SIZE);
    for (int i = 0; i < 1000; i++) {
        unsigned char *page = small + (i % 256) * CODE_PAGE_SIZE;
        vita_codeman_free(page, CODE_PAGE_SIZE);
        assert(vita_codeman_alloc(page, CODE_PAGE_SIZE) == page);
    }
    stats(5 * MIB, 5 * MIB, 2);

    reset(3 * MIB);
    assert(vita_codeman_alloc(NULL, MIB + CODE_PAGE_SIZE));
    stats(2 * MIB, MIB + CODE_PAGE_SIZE, 1);
    assert(!vita_codeman_alloc(NULL, 2 * MIB));
    stats(2 * MIB, MIB + CODE_PAGE_SIZE, 1);

    reset(48 * MIB);
    for (int i = 0; i < VITA_CODE_MAX_SLABS; i++)
        assert(vita_codeman_alloc(NULL, VITA_CODE_SLAB_SIZE));
    assert(!vita_codeman_alloc(NULL, CODE_PAGE_SIZE));
    stats(48 * MIB, 48 * MIB, 12);
    reset(0);
    assert(!vita_codeman_alloc(NULL, CODE_PAGE_SIZE));
    stats(0, 0, 0);
    puts("Slab fallback, request sizing, 1000 reuses, bounds, flush ranges and cap passed.");
    return 0;
}
