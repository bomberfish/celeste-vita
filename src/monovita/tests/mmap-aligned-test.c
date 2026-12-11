// Model the kernel's indivisible memblocks; returning a subrange cannot free RAM.
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "vita_mmap.h"
#include "vita_span.h"

typedef int SceUID;
typedef size_t SceSize;
typedef struct {
    SceSize size;
    unsigned attr;
    SceSize alignment;
} SceKernelAllocMemBlockOpt;
typedef struct {
    SceSize size, size_user, size_cdram, size_phycont;
} SceKernelFreeMemorySizeInfo;
#define SCE_KERNEL_MEMBLOCK_TYPE_USER_RW 1
#define MIB (1024u * 1024u)

static struct { void *base; size_t size; } blocks[64];
static size_t committed, budget = 32 * MIB;
static int control, fail_base, allocations;
static int interleave_allocation;
static void *interleaved;
static void monovita_logf(const char *format, ...) { (void) format; }
static int sceKernelCreateMutex(const char *name, int attr, int count, void *opt) { return 1; }
static int sceKernelUnlockMutex(SceUID uid, int count) { return 0; }
void vita_thread_gc_safe_mutex_lock(SceUID uid) { }
static int marker_access(const char *path, int mode) { return control ? 0 : -1; }
static int sceKernelGetFreeMemorySize(SceKernelFreeMemorySizeInfo *info)
{
    info->size_user = budget - committed;
    info->size_cdram = info->size_phycont = 0;
    return 0;
}

static SceUID sceKernelAllocMemBlock(const char *name, int type, SceSize size,
                                   SceKernelAllocMemBlockOpt *opt)
{
    allocations++;
    assert(size % 4096 == 0);
    if (size > budget - committed)
        return -1;
    size_t alignment = opt ? opt->alignment : 4096;
    if (opt)
        assert(opt->attr == 4 && opt->size == sizeof(*opt));
    for (int i = 0; i < 64; i++) {
        if (blocks[i].base)
            continue;
        assert(posix_memalign(&blocks[i].base, alignment, size) == 0);
        memset(blocks[i].base, 0xa5, size);
        blocks[i].size = size;
        committed += size;
        return i + 1;
    }
    abort();
}

static int sceKernelGetMemBlockBase(SceUID uid, void **base)
{
    /* A second caller can allocate while the first is outside the table lock. */
    if (interleave_allocation) {
        int fail_outer = interleave_allocation == 2;
        interleave_allocation = 0;
        interleaved = vita_mmap_aligned(4096, 4096, VITA_PROT_READ | VITA_PROT_WRITE);
        assert(interleaved != VITA_MAP_FAILED);
        if (fail_outer)
            return -1;
    }
    if (fail_base == 1)
        return -1;
    *base = blocks[uid - 1].base;
    if (fail_base == 2)
        *base = (unsigned char *) *base + 4096;
    return 0;
}

static int sceKernelFreeMemBlock(SceUID uid)
{
    assert(blocks[uid - 1].base);
    committed -= blocks[uid - 1].size;
    free(blocks[uid - 1].base);
    blocks[uid - 1].base = NULL;
    return 0;
}

static void *vita_codeman_alloc(void *addr, size_t size) { abort(); }
static int vita_codeman_owns(const void *addr) { return 0; }
static void vita_codeman_free(void *addr, size_t size) { abort(); }
#define access marker_access
#include "mmap-under-test.inc"

static void check_stats(size_t expected, size_t slack)
{
    size_t actual, waste;
    vita_mmap_stats(&actual, &waste, NULL);
    assert(actual == expected && waste == slack && committed == expected);
}

int main(int argc, char **argv)
{
    control = argc > 1;
    unsigned char *sections[32];
    int count = control ? 16 : 32;
    for (int i = 0; i < count; i++) {
        sections[i] = vita_mmap_aligned(MIB, MIB, VITA_PROT_READ | VITA_PROT_WRITE);
        assert(sections[i] != VITA_MAP_FAILED);
        assert(((uintptr_t) sections[i] & (MIB - 1)) == 0);
        for (int j = 0; j < MIB; j++)
            assert(sections[i][j] == 0);
        memset(sections[i], i + 1, MIB);
    }
    check_stats(32 * MIB, control ? 16 * MIB : 0);
    assert(vita_mmap_aligned(MIB, MIB, VITA_PROT_READ) == VITA_MAP_FAILED);
    check_stats(32 * MIB, control ? 16 * MIB : 0);

    // An aligned block still follows the existing partial-unmap lifetime rules.
    for (int i = 0; i < count; i++) {
        for (int j = 0; j < 64; j++) {
            assert(sections[i][j * 16384] == i + 1);
            assert(vita_munmap(sections[i] + j * 16384, 16384) == 0);
        }
    }
    check_stats(0, 0);

    // Cover nursery and major-block alignment as well as one-MiB LOS sections.
    const size_t alignments[] = {4096, 16384, 65536, MIB, 4 * MIB};
    for (int i = 0; i < 5; i++) {
        size_t size = 2 * alignments[i];
        unsigned char *block = vita_mmap_aligned(size, alignments[i], VITA_PROT_READ);
        assert(block != VITA_MAP_FAILED);
        assert(((uintptr_t) block & (alignments[i] - 1)) == 0);
        check_stats(size + (control ? alignments[i] : 0), control ? alignments[i] : 0);
        assert(vita_munmap(block, size) == 0);
        check_stats(0, 0);
    }

    fail_base = 1;
    assert(vita_mmap_aligned(MIB, MIB, VITA_PROT_READ) == VITA_MAP_FAILED);
    check_stats(0, 0);
    fail_base = 0;
    if (!control) {
        fail_base = 2;
        assert(vita_mmap_aligned(MIB, MIB, VITA_PROT_READ) == VITA_MAP_FAILED);
        check_stats(0, 0);
        fail_base = 0;
    }
    int before = allocations;
    assert(vita_mmap_aligned(0, MIB, VITA_PROT_READ) == VITA_MAP_FAILED);
    assert(vita_mmap_aligned(MIB, 12345, VITA_PROT_READ) == VITA_MAP_FAILED);
    assert(vita_mmap_aligned(MIB, MIB, VITA_PROT_EXEC) == VITA_MAP_FAILED);
    assert(vita_mmap_aligned(SIZE_MAX, MIB, VITA_PROT_READ) == VITA_MAP_FAILED);
    assert(allocations == before);
    for (int fail_outer = 0; fail_outer < 2; fail_outer++) {
        interleave_allocation = fail_outer + 1;
        void *outer = vita_mmap_aligned(MIB, MIB, VITA_PROT_READ | VITA_PROT_WRITE);
        assert(vita_mmap_owns(interleaved));
        if (fail_outer) {
            assert(outer == VITA_MAP_FAILED);
        } else {
            assert(outer != VITA_MAP_FAILED && vita_mmap_owns(outer));
            assert(vita_munmap(outer, MIB) == 0);
        }
        assert(vita_munmap(interleaved, 4096) == 0);
        check_stats(0, 0);
    }
    printf("PASS: %s alignment, zeroing, bounded allocation, partial unmaps and failures\n",
           control ? "old padded" : "direct kernel");
    return 0;
}
