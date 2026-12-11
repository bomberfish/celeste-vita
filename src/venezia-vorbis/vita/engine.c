/* Firmware-specific ownership backend, isolated from packet parsing and clients.
 * The tested firmware has a fixed public CDRAM window; relocation is not assumed. */
#include "engine.h"
#include "../mep/service_layout.h"
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/processmgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdarg.h>

extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);
extern int module_get_export_func(SceUID, const char *, uint32_t, uint32_t, uintptr_t *);

#define ARENA_BYTES VV_LAYOUT_ARENA_BYTES
#define IMAGE_LIMIT 0x30000u

static SceUID block = -1;
static int opened, failed, range_locked, patched, media_locked;
static unsigned char *arena;
static unsigned entry;
static unsigned char *const firmware = (void *) 0x28200000;
static unsigned char saved_code[24];
static uint32_t saved_thunk;
static volatile uint32_t *codec_storage;
static volatile int *execution_clock;
static int prior_clock;
static int (*event_handler)(int, int, void *, void *);
static int (*rpc)(unsigned, void *, void *, void *);
static void *(*resource)(unsigned);
static int (*lock_suspend)(void);
static int (*unlock_suspend)(void);
static vv_vita_engine_log logger;
static vv_vita_engine_stats statistics;

static void note(const char *format, ...)
{
    if (!logger)
        return;
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (length > 0 && (unsigned) length < sizeof(line))
        logger(line);
}

static int exported(uint32_t nid, void *target)
{
    return module_get_export_func(KERNEL_PID, "SceCodecEngineWrapper", 0x51593f20, nid, target);
}

static int validate_firmware(void)
{
    tai_module_info_t wrapper = {.size = sizeof(wrapper)};
    tai_module_info_t avcodec = {.size = sizeof(avcodec)};
    uintptr_t physical = 0, key_address = 0;
    void *storage = NULL;
    if (taiGetModuleInfoForKernel(KERNEL_PID, "SceCodecEngineWrapper", &wrapper) < 0 ||
        taiGetModuleInfoForKernel(KERNEL_PID, "SceAvcodec", &avcodec) < 0 ||
        wrapper.module_nid != 0xc79aa393 || avcodec.module_nid != 0xf180f731 ||
        ksceKernelVAtoPA(firmware, &physical) < 0 || physical != 0x40800000 ||
        module_get_offset(KERNEL_PID, wrapper.modid, 1, 0, &key_address) < 0 ||
        module_get_offset(KERNEL_PID, wrapper.modid, 1, 0xbc, (uintptr_t *) &execution_clock) < 0 ||
        module_get_offset(KERNEL_PID, wrapper.modid, 0, 0x8d, (uintptr_t *) &event_handler) < 0 ||
        exported(0x391bd4fd, &rpc) < 0 || exported(0x6a1184ea, &resource) < 0 ||
        exported(0xcb8703d8, &lock_suspend) < 0 || exported(0x091b0231, &unlock_suspend) < 0)
        return -1;
    int queried = ksceKernelGetProcessLocalStorageAddrForPid(
        KERNEL_PID, *(const int *) key_address, &storage, 0);
    if (queried < 0 || !storage)
        return -1;
    codec_storage = storage;
    if (codec_storage[0x44 / 4] || codec_storage[0x4c / 4])
        return -1;
    static const unsigned offsets[] = {0x5fc22, 0x5fc52, 0x5fc82, 0x5fcbc};
    if (memcmp(firmware + 0x5fc14, "\x1a\xc3\x04\x00\x1a\x02\x00\x5c", 8))
        return -1;
    for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        if (memcmp(firmware + offsets[i], "\xd0\x6f\x1a\x70\x0a\x4d\x06\x48", 8))
            return -1;
    }
    saved_thunk = *(uint32_t *) (firmware + 0xeadf0);
    memcpy(saved_code, firmware + 0xeae70, sizeof(saved_code));
    if (saved_thunk)
        return -1;
    for (unsigned i = 0; i < sizeof(saved_code); ++i) {
        if (saved_code[i])
            return -1;
    }
    return 0;
}

static int prepare_image(const void *image, unsigned bytes)
{
    SceKernelAllocMemBlockKernelOpt options = {
        .size = sizeof(options),
        .attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_PID,
        .pid = KERNEL_PID
    };
    block = ksceKernelAllocMemBlock("VnzKernelDecoder",
        SCE_KERNEL_MEMBLOCK_TYPE_KERNEL_CDRAM_RW, ARENA_BYTES, &options);
    uintptr_t physical = 0;
    if (block < 0 || ksceKernelGetMemBlockBase(block, (void **) &arena) < 0 ||
        ksceKernelVAtoPA(arena, &physical) < 0 || physical != 0x20000000)
        return -1;
    for (unsigned offset = 0; offset < ARENA_BYTES; offset += 0x1000) {
        const unsigned ends[] = {offset, offset + 0xfff};
        for (unsigned i = 0; i < 2; ++i) {
            uintptr_t address = 0;
            if (ksceKernelVAtoPA(arena + ends[i], &address) < 0 || address != physical + ends[i])
                return -1;
        }
    }
    memset(arena, 0, ARENA_BYTES);
    memcpy(arena, image, bytes);
    entry = ((const uint32_t *) arena)[6] - 0x20000000;
    if (entry < 0x1000 || entry >= IMAGE_LIMIT)
        return -1;
    ksceKernelDcacheCleanRange(arena, ARENA_BYTES);
    // This block belongs to the kernel. Its PID-specific retain works where
    // the user mapper's permission-based retain rejects kernel CDRAM.
    int retained = ksceKernelLockRangeProc(KERNEL_PID, arena, ARENA_BYTES);
    if (retained < 0)
        return -1;
    range_locked = 1;
    SceKernelVARange input = {.addr = (uintptr_t) arena, .size = ARENA_BYTES};
    SceKernelPARange output = {0};
    SceKernelPAVector vector = {
        .size = sizeof(vector), .ranges_size = 1, .ranges = &output
    };
    int translated = ksceKernelVARangeToPAVector(&input, &vector);
    note("kernel decoder memory retain=%08x translate=%08x count=%u physical=%08x bytes=%u entry=%08x",
         retained, translated, vector.count, output.addr, output.size, entry);
    return translated >= 0 && vector.count == 1 && output.addr == physical &&
           output.size == ARENA_BYTES ? 0 : -1;
}

static int reset(unsigned pass)
{
    const unsigned events[] = {0x200, 0x400e, 0x1000e};
    for (unsigned phase = 0; phase < 3; ++phase) {
        int result = event_handler(phase == 2, events[phase], NULL, NULL);
        if (!result && phase == 0) {
            unsigned polls = 0;
            int ready;
            do {
                ready = event_handler(0, 0x402, NULL, NULL);
                if (ready != -1)
                    break;
                if (ksceKernelDelayThread(1000) < 0)
                    return -1;
            } while (++polls < 5000);
            note("kernel decoder quiescence pass=%u polls=%u ready=%08x", pass, polls, ready);
            if (ready)
                return -1;
        }
        note("kernel decoder reset pass=%u phase=%u result=%08x media44=%u preparing4c=%u",
             pass, phase, result, codec_storage[0x44 / 4], codec_storage[0x4c / 4]);
        if (result || codec_storage[0x44 / 4] || codec_storage[0x4c / 4] != (phase != 2))
            return -1;
    }
    return 0;
}

static int service_call(uint32_t operation, unsigned bytes)
{
    if (bytes < 16 || bytes > 65536)
        return -1;
    int locked = lock_suspend();
    if (locked < 0)
        return -1;
    media_locked = 1;
    prior_clock = *execution_clock;
    if (prior_clock != 41 && prior_clock != 55 && prior_clock != 83 &&
        prior_clock != 111 && prior_clock != 166 && prior_clock != 222 && prior_clock != 333)
        return -1;
    // Concurrent decode is being validated at the lower media clock.
    *execution_clock = 222;

    uint32_t *comm = (void *) (arena + 256);
    memset(comm, 0, 512);
    comm[0] = 0x20000000;
    comm[1] = entry;
    comm[2] = ARENA_BYTES;
    comm[5] = bytes;
    if (operation == 0 || operation == UINT32_MAX) {
        if (bytes != 16)
            return -1;
        memset(arena + VV_LAYOUT_REQUEST_OFFSET, 0, 16);
        *(uint32_t *) (arena + VV_LAYOUT_REQUEST_OFFSET) = operation;
    }
    ksceKernelDcacheCleanRange(arena + VV_LAYOUT_REQUEST_OFFSET, bytes);
    ksceKernelDcacheCleanRange(comm, 512);
    void *arguments[4] = {resource(0), (void *) 0x2000010c, (void *) 32, (void *) 0x20000100};
    if (!arguments[0])
        return -1;
    note("kernel decoder rpc begin operation=%08x clock=%d prior_clock=%d",
         operation, *execution_clock, prior_clock);
    SceInt64 started = ksceKernelGetSystemTimeWide();
    int result = rpc(8, arguments, NULL, NULL);
    unsigned elapsed = (unsigned) (ksceKernelGetSystemTimeWide() - started);
    ++statistics.rpc_calls;
    statistics.rpc_us += elapsed;
    if (elapsed > statistics.rpc_max_us)
        statistics.rpc_max_us = elapsed;
    ksceKernelDcacheInvalidateRange(comm, 512);
#ifdef VV_ENABLE_PACKET_BATCH
    note("kernel packet batches groups=%u packets=%u max_active=%u fatal=%u guards=%u cores=%02x delete=%08x",
         comm[13], comm[14], comm[15], comm[16], comm[17], comm[18], comm[19]);
    if (comm[16] || comm[17])
        return -1;
#endif
    note("kernel decoder rpc end operation=%08x result=%08x magic=%08x status=%08x "
         "firmware_sp=%08x stack_peak=%u elapsed_us=%u start_us=%llu",
         operation, result, comm[3], comm[4], comm[11], comm[12], elapsed,
         (unsigned long long) started);
    if (result < 0 || comm[3] != 0x56564a31 || ((operation == 0 || operation == UINT32_MAX) && comm[4]) || !comm[11] ||
        comm[12] < 16 || comm[12] >= 0x10000)
        return -1;
    if (comm[12] > statistics.stack_peak)
        statistics.stack_peak = comm[12];
    *execution_clock = prior_clock;
    int unlocked = unlock_suspend();
    note("kernel decoder unlock=%08x restored_clock=%d", unlocked, *execution_clock);
    if (unlocked < 0 || *execution_clock != prior_clock)
        return -1;
    media_locked = 0;
    return 0;
}

int vv_vita_engine_quiescent(void)
{
    return !opened && !failed && block < 0 && !range_locked && !patched && !media_locked;
}

void vv_vita_engine_get_stats(vv_vita_engine_stats *stats)
{
    if (stats)
        *stats = statistics;
}

static int failure(void)
{
    failed = 1;
    note("ENGINE RECOVERY REQUIRED block=%08x range=%d patch=%d media=%d",
         block, range_locked, patched, media_locked);
    return VV_VITA_ENGINE_RECOVERY;
}

static int release_before_media(void)
{
    // This path is used only before firmware changes or any RPC/reset.
    if (patched || media_locked || opened)
        return failure();
    if (range_locked) {
        if (ksceKernelUnlockRangeProc(KERNEL_PID, arena, ARENA_BYTES) < 0)
            return failure();
        range_locked = 0;
    }
    if (block >= 0) {
        if (ksceKernelFreeMemBlock(block) < 0)
            return failure();
        block = -1;
    }
    arena = NULL;
    return VV_VITA_ENGINE_UNAVAILABLE;
}

int vv_vita_engine_open(const void *image, size_t bytes, vv_vita_engine_log log)
{
    if (ksceKernelGetProcessId() != KERNEL_PID || !image || bytes < 52 || bytes > IMAGE_LIMIT)
        return VV_VITA_ENGINE_INVALID;
    if (!vv_vita_engine_quiescent())
        return failed ? VV_VITA_ENGINE_RECOVERY : VV_VITA_ENGINE_BUSY;
    const unsigned char *header = image;
    if (memcmp(header, "\177ELF\x01\x01\x01", 7) ||
        header[16] != 2 || header[17] || header[18] != 0x0d || header[19] != 0xf0 ||
        !vv_service_layout_matches(image, bytes))
        return VV_VITA_ENGINE_INVALID;
    logger = log;
    memset(&statistics, 0, sizeof(statistics));
    note("kernel decoder layout arena=%u request=%u pcm=%u heap=%u",
         ARENA_BYTES, VV_LAYOUT_REQUEST_OFFSET, VV_LAYOUT_PCM_OFFSET, VV_LAYOUT_HEAP_BYTES);
    if (validate_firmware())
        return VV_VITA_ENGINE_UNSUPPORTED;
    if (prepare_image(image, (unsigned) bytes))
        return release_before_media();
    static const unsigned char loader[24] = {
        0xc0, 0x6f, 0x1a, 0x7b, 0x4e, 0xc9, 0x04, 0x00,
        0x4e, 0x00, 0x06, 0x4b, 0x00, 0x99, 0x0f, 0x10,
        0x07, 0x4b, 0x40, 0x6f, 0xbe, 0x10, 0x00, 0x00
    };
    memcpy(firmware + 0xeae70, loader, sizeof(loader));
    *(uint32_t *) (firmware + 0xeadf0) = 0x8eae70;
    ksceKernelDcacheCleanRange(firmware + 0xead00, 0x200);
    patched = 1;
    if (reset(0) || service_call(0, 16))
        return failure();
    opened = 1;
    return VV_VITA_ENGINE_OK;
}

int vv_vita_engine_job(const void *request, size_t bytes, vv_job_reply *reply,
                       const int16_t **pcm, size_t *pcm_bytes)
{
    if (ksceKernelGetProcessId() != KERNEL_PID || !request || !reply || !pcm || !pcm_bytes ||
        bytes < 16 || bytes > VV_JOB_INPUT_LIMIT)
        return VV_VITA_ENGINE_INVALID;
    *pcm = NULL;
    *pcm_bytes = 0;
    memset(reply, 0, sizeof(*reply));
    if (failed)
        return VV_VITA_ENGINE_RECOVERY;
    if (!opened)
        return VV_VITA_ENGINE_INVALID;
    // Read the wire operation without assuming the caller's pointer alignment.
    const unsigned char *data = request;
    unsigned operation = data[0] | (unsigned) data[1] << 8 |
                         (unsigned) data[2] << 16 | (unsigned) data[3] << 24;
    if (operation < VV_JOB_OPEN || operation > VV_JOB_CLOSE)
        return VV_VITA_ENGINE_INVALID;
    memcpy(arena + VV_LAYOUT_REQUEST_OFFSET, request, bytes);
    if (service_call(operation, (unsigned) bytes))
        return failure();
    const uint32_t *comm = (const void *) (arena + 256);
    memcpy(reply, comm + 4, sizeof(*reply));
    if (reply->frames) {
        if (reply->channels < 1 || reply->channels > 2 ||
            reply->frames > VV_JOB_OUTPUT_LIMIT / (reply->channels * 2))
            return failure();
        *pcm_bytes = reply->frames * reply->channels * 2;
        *pcm = (const void *) (arena + VV_LAYOUT_PCM_OFFSET);
        ksceKernelDcacheInvalidateRange((void *) *pcm, *pcm_bytes);
    }
    return VV_VITA_ENGINE_OK;
}

int vv_vita_engine_close(void)
{
    if (ksceKernelGetProcessId() != KERNEL_PID)
        return VV_VITA_ENGINE_INVALID;
    if (failed)
        return VV_VITA_ENGINE_RECOVERY;
    if (!opened)
        return vv_vita_engine_quiescent() ? VV_VITA_ENGINE_OK : VV_VITA_ENGINE_BUSY;
    if (service_call(UINT32_MAX, 16))
        return failure();

    // The restore reset must finish before MeP's retained memory is released.
    memcpy(firmware + 0xeae70, saved_code, sizeof(saved_code));
    *(uint32_t *) (firmware + 0xeadf0) = saved_thunk;
    ksceKernelDcacheCleanRange(firmware + 0xead00, 0x200);
    if (reset(1) || memcmp(firmware + 0xeae70, saved_code, sizeof(saved_code)) ||
        *(uint32_t *) (firmware + 0xeadf0) != saved_thunk)
        return failure();
    patched = 0;
    int released = ksceKernelUnlockRangeProc(KERNEL_PID, arena, ARENA_BYTES);
    note("kernel decoder range release=%08x", released);
    if (released < 0)
        return failure();
    range_locked = 0;
    int freed = ksceKernelFreeMemBlock(block);
    note("kernel decoder free=%08x patch_restored=1 clock=%d", freed, *execution_clock);
    if (freed < 0)
        return failure();
    block = -1;
    arena = NULL;
    opened = 0;
    return VV_VITA_ENGINE_OK;
}
