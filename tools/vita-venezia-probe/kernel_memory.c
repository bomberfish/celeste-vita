/* Validate kernel-owned CDRAM with the MeP address mapper, without running MeP. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdarg.h>
#include <stdint.h>

extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);

#define ARENA_BYTES 0x400000u

static SceUID worker = -1, log_fd = -1;
static int completed;
#ifndef VV_KERNEL_DIRECT
static int (*map_memory)(void **, const void *, unsigned, int, int, int);
#endif

static void note(const char *format, ...)
{
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (length > 0 && (unsigned) length < sizeof(line)) {
        ksceIoWrite(log_fd, line, length);
        ksceIoWrite(log_fd, "\n", 1);
    }
}

static int run(SceSize size, void *arguments)
{
    (void) size;
    (void) arguments;
    SceUID process = ksceKernelGetProcessId();
    note("KERNEL MEMORY process=%08x thread=%08x; no decoder or reset",
         process, ksceKernelGetThreadId());
    if (process != KERNEL_PID)
        goto failed;

    for (unsigned pass = 0; pass < 2; ++pass) {
        SceKernelAllocMemBlockKernelOpt options = {
            .size = sizeof(options),
            .attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_PID,
            .pid = KERNEL_PID
        };
        SceUID block = ksceKernelAllocMemBlock("VnzKernelMemory",
            SCE_KERNEL_MEMBLOCK_TYPE_KERNEL_CDRAM_RW, ARENA_BYTES, &options);
        uint32_t *arena = NULL;
        uintptr_t physical = 0;
        if (block < 0 || ksceKernelGetMemBlockBase(block, (void **) &arena) < 0 ||
            ksceKernelVAtoPA(arena, &physical) < 0) {
            note("kernel allocation failed block=%08x", block);
            goto failed;
        }
        if (physical < 0x20000000 || physical > 0x28000000 - ARENA_BYTES)
            goto failed;

        unsigned page_mismatches = 0;
        for (unsigned offset = 0; offset < ARENA_BYTES; offset += 0x1000) {
            const unsigned ends[] = {offset, offset + 0xfff};
            for (unsigned i = 0; i < 2; ++i) {
                uintptr_t address = 0;
                int result = ksceKernelVAtoPA((char *) arena + ends[i], &address);
                page_mismatches += result < 0 || address != physical + ends[i];
            }
        }
        if (page_mismatches)
            goto failed;
        for (unsigned i = 0; i < ARENA_BYTES / sizeof(*arena); ++i)
            arena[i] = (i * 0x9e3779b9u) ^ pass;
        ksceKernelDcacheCleanRange(arena, ARENA_BYTES);

#ifdef VV_KERNEL_DIRECT
        // User range references can be unavailable for a kernel allocation.
        // Inspect each API independently; balance any reference it accepts.
        int retained = ksceKernelLockRangeWithMode(SCE_KERNEL_MEMORY_REF_PERM_KERN_W,
                                                   arena, ARENA_BYTES);
        int release_mode = retained < 0 ? 0 : ksceKernelUnlockRangeWithMode(
            SCE_KERNEL_MEMORY_REF_PERM_KERN_W, arena, ARENA_BYTES);
        note("kernel reference pass=%u mode=permission retain=%08x release=%08x",
             pass, retained, release_mode);
        if (release_mode < 0)
            goto failed;
        retained = ksceKernelLockRangeProc(KERNEL_PID, arena, ARENA_BYTES);
        int release_pid = retained < 0 ? 0 : ksceKernelUnlockRangeProc(KERNEL_PID, arena, ARENA_BYTES);
        note("kernel reference pass=%u mode=pid retain=%08x release=%08x",
             pass, retained, release_pid);
        if (release_pid < 0)
            goto failed;

        SceKernelVARange input = {.addr = (uintptr_t) arena, .size = ARENA_BYTES};
        SceKernelPARange output = {0};
        SceKernelPAVector vector = {
            .size = sizeof(vector), .ranges_size = 1, .ranges = &output
        };
        int translated = ksceKernelVARangeToPAVector(&input, &vector);
        note("kernel direct pass=%u translate=%08x count=%u physical=%08x bytes=%u pages=1024",
             pass, translated, vector.count, output.addr, output.size);
        if (translated < 0 || vector.count != 1 || output.addr != physical || output.size != ARENA_BYTES)
            goto failed;
        int released = 0;
#else
        void *mep = NULL;
        int mapped = map_memory(&mep, arena, ARENA_BYTES,
                                SCE_KERNEL_MEMORY_REF_PERM_KERN_W, 2, 1);
        note("kernel map pass=%u result=%08x virtual=%08x physical=%08x mep=%08x pages=1024",
             pass, mapped, (unsigned) arena, (unsigned) physical, (unsigned) mep);
        if (mapped || (uintptr_t) mep != physical)
            goto failed;

        // The mapper retains a range in the calling process. Release the kernel
        // range explicitly; there is no temporary user mapping to remove.
        int released = ksceKernelUnlockRangeProc(KERNEL_PID, arena, ARENA_BYTES);
#endif
        ksceKernelDcacheInvalidateRange(arena, ARENA_BYTES);
        unsigned mismatches = 0;
        for (unsigned i = 0; i < ARENA_BYTES / sizeof(*arena); ++i)
            mismatches += arena[i] != ((i * 0x9e3779b9u) ^ pass);
        if (released || mismatches) {
            note("kernel range failed release=%08x mismatches=%u", released, mismatches);
            goto failed;
        }
        int freed = ksceKernelFreeMemBlock(block);
        note("kernel memory pass=%u release=%08x mismatches=%u free=%08x",
             pass, released, mismatches, freed);
        if (freed)
            goto failed;
    }
    note("KERNEL MEMORY FINISHED result=0; no RPC or firmware patch");
    ksceIoClose(log_fd);
    log_fd = -1;
    __atomic_store_n(&completed, 1, __ATOMIC_RELEASE);
    return 0;

failed:
    note("RECOVERY REQUIRED: kernel memory control; retaining worker/module");
    ksceIoClose(log_fd);
    log_fd = -1;
    for (;;)
        ksceKernelDelayThread(1000000);
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
#ifndef VV_KERNEL_DIRECT
    tai_module_info_t avcodec = {.size = sizeof(avcodec)};
    if (taiGetModuleInfoForKernel(KERNEL_PID, "SceAvcodec", &avcodec) < 0 ||
        avcodec.module_nid != 0xf180f731 ||
        module_get_offset(KERNEL_PID, avcodec.modid, 0, 0x89c1,
                          (uintptr_t *) &map_memory) < 0)
        return SCE_KERNEL_START_FAILED;
#endif
    log_fd = ksceIoOpen("ux0:data/Celeste/venezia-probe/kernel-memory.log",
                        SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd < 0)
        return SCE_KERNEL_START_FAILED;
    worker = ksceKernelCreateThread("VnzKernelMemory", run, 0x10000100, 0x8000, 0, 0, NULL);
    if (worker < 0 || ksceKernelStartThread(worker, 0, NULL) < 0) {
        if (worker >= 0)
            ksceKernelDeleteThread(worker);
        ksceIoClose(log_fd);
        worker = log_fd = -1;
        return SCE_KERNEL_START_FAILED;
    }
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    if (!__atomic_load_n(&completed, __ATOMIC_ACQUIRE) || worker < 0)
        return SCE_KERNEL_STOP_CANCEL;
    if (ksceKernelWaitThreadEnd(worker, NULL, NULL) < 0 || ksceKernelDeleteThread(worker) < 0)
        return SCE_KERNEL_STOP_CANCEL;
    worker = -1;
    return SCE_KERNEL_STOP_SUCCESS;
}
