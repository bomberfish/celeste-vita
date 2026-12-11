/* Kernel-owned decoder controls: bootstrap, packet replay and app exit.
 * No user pointers or asynchronous writes to the launching app are retained. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/processmgr.h>
#ifdef VV_KERNEL_OWNER_EXIT
#include <psp2kern/kernel/proc_event.h>
#endif
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdarg.h>
#include <stdint.h>

extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);
extern int module_get_export_func(SceUID, const char *, uint32_t, uint32_t, uintptr_t *);

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define ARENA_BYTES 0x400000u
#define IMAGE_LIMIT 0x30000u

static SceUID worker = -1, log_fd = -1, block = -1;
static int completed, range_locked, patched, media_locked;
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
#ifdef VV_KERNEL_OWNER_EXIT
static SceUID owner = -1, handler = -1;
static unsigned owner_exited, owner_events;
static SceUID exit_process;
static SceInt64 exit_time;
#define OWNER_EVENT_CAPACITY 64u
typedef struct {
    unsigned ready, kind;
    int type;
    SceInt64 time;
} OwnerEvent;
static OwnerEvent owner_trace[OWNER_EVENT_CAPACITY];
static unsigned owner_trace_count;

static void record_transition(SceUID pid, unsigned kind, int type)
{
    if (pid != owner)
        return;
    unsigned index = __atomic_fetch_add(&owner_trace_count, 1, __ATOMIC_RELAXED);
    if (index < OWNER_EVENT_CAPACITY) {
        OwnerEvent *event = &owner_trace[index];
        event->kind = kind;
        event->type = type;
        event->time = ksceKernelGetSystemTimeWide();
        __atomic_store_n(&event->ready, 1, __ATOMIC_RELEASE);
    }
}

static int record_exit(SceUID pid, unsigned kind)
{
    if (pid == owner) {
        record_transition(pid, kind, 0);
        exit_process = ksceKernelGetProcessId();
        exit_time = ksceKernelGetSystemTimeWide();
        __atomic_fetch_add(&owner_events, 1, __ATOMIC_RELAXED);
        // The callback never waits for hardware or touches app memory.
        __atomic_store_n(&owner_exited, kind, __ATOMIC_RELEASE);
    }
    return 0;
}

static int on_exit(SceUID pid, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record_exit(pid, 2);
}

static int on_kill(SceUID pid, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record_exit(pid, 3);
}

static int on_stop(SceUID pid, int type, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    record_transition(pid, 4, type);
    return 0;
}

static const SceProcEventHandler callbacks = {
    .size = sizeof(callbacks), .exit = on_exit, .kill = on_kill, .stop = on_stop
};

static int await_owner_exit(void);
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

static int prepare_image(void)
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
    SceUID file = ksceIoOpen(ROOT "decoder.elf", SCE_O_RDONLY, 0);
    if (file < 0)
        return -1;
    unsigned bytes = 0;
    int read_result = 0;
    while (bytes < IMAGE_LIMIT) {
        read_result = ksceIoRead(file, arena + bytes, IMAGE_LIMIT - bytes);
        if (read_result <= 0)
            break;
        bytes += (unsigned) read_result;
    }
    unsigned char extra;
    int trailing = ksceIoRead(file, &extra, 1);
    int closed = ksceIoClose(file);
    if (read_result < 0 || trailing || closed < 0 || bytes < 52 ||
        memcmp(arena, "\177ELF\x01\x01\x01", 7))
        return -1;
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
    *execution_clock = 333;

    uint32_t *comm = (void *) (arena + 256);
    memset(comm, 0, 512);
    comm[0] = 0x20000000;
    comm[1] = entry;
    comm[2] = ARENA_BYTES;
    comm[5] = bytes;
    if (operation == 0 || operation == UINT32_MAX) {
        if (bytes != 16)
            return -1;
        memset(arena + 0x200000, 0, 16);
        *(uint32_t *) (arena + 0x200000) = operation;
    }
    ksceKernelDcacheCleanRange(arena + 0x200000, bytes);
    ksceKernelDcacheCleanRange(comm, 512);
    void *arguments[4] = {resource(0), (void *) 0x2000010c, (void *) 32, (void *) 0x20000100};
    if (!arguments[0])
        return -1;
    note("kernel decoder rpc begin operation=%08x clock=%d prior_clock=%d",
         operation, *execution_clock, prior_clock);
    SceInt64 started = ksceKernelGetSystemTimeWide();
    int result = rpc(8, arguments, NULL, NULL);
    unsigned elapsed = (unsigned) (ksceKernelGetSystemTimeWide() - started);
    ksceKernelDcacheInvalidateRange(comm, 512);
    note("kernel decoder rpc end operation=%08x result=%08x magic=%08x status=%08x "
         "firmware_sp=%08x stack_peak=%u elapsed_us=%u start_us=%llu",
         operation, result, comm[3], comm[4], comm[11], comm[12], elapsed,
         (unsigned long long) started);
    if (result < 0 || comm[3] != 0x56564a31 || comm[4] || !comm[11] ||
        comm[12] < 16 || comm[12] >= 0x10000)
        return -1;
    *execution_clock = prior_clock;
    int unlocked = unlock_suspend();
    note("kernel decoder unlock=%08x restored_clock=%d", unlocked, *execution_clock);
    if (unlocked < 0 || *execution_clock != prior_clock)
        return -1;
    media_locked = 0;
    return 0;
}

#ifdef VV_KERNEL_REPLAY
static int read_full(SceUID file, void *data, unsigned bytes)
{
    unsigned char *cursor = data;
    while (bytes) {
        int count = ksceIoRead(file, cursor, bytes);
        if (count <= 0 || (unsigned) count > bytes)
            return -1;
        cursor += count;
        bytes -= (unsigned) count;
    }
    return 0;
}

static int write_full(SceUID file, const void *data, unsigned bytes)
{
    const unsigned char *cursor = data;
    while (bytes) {
        int count = ksceIoWrite(file, cursor, bytes);
        if (count <= 0 || (unsigned) count > bytes)
            return -1;
        cursor += count;
        bytes -= (unsigned) count;
    }
    return 0;
}

static int replay_jobs(void)
{
    SceUID input = ksceIoOpen(ROOT "jobs.vjr", SCE_O_RDONLY, 0);
    SceUID output = ksceIoOpen(ROOT "kernel-decoded.pcm", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    int result = -1;
    uint32_t header[4], total = 0, hash = 2166136261u;
    if (input < 0 || output < 0 || read_full(input, header, sizeof(header)) ||
        header[0] != 0x31524a56 || !header[1] || header[1] > 16384 ||
        !header[2] || header[2] > 48000 * 4 * 300)
        goto finished;

    for (unsigned sequence = 0; sequence < header[1]; ++sequence) {
        uint32_t expected[8];
        if (read_full(input, expected, sizeof(expected)) ||
            expected[0] < 16 || expected[0] > 65536 || expected[1] > 65536 ||
            expected[1] > header[2] - total ||
            read_full(input, arena + 0x200000, expected[0]))
            goto finished;
        unsigned operation = *(const uint32_t *) (arena + 0x200000);
        if (operation < 1 || operation > 4 || service_call(operation, expected[0]))
            goto finished;
        const uint32_t *reply = (const void *) (arena + 256 + 16);
        if (memcmp(reply, expected + 2, 24)) {
            note("kernel replay reply mismatch sequence=%u", sequence);
            goto finished;
        }
        unsigned frames = reply[3], channels = reply[4];
        if ((frames && (channels < 1 || channels > 2 || frames > 65536 / (channels * 2))) ||
            frames * channels * 2 != expected[1])
            goto finished;
        unsigned char *pcm = arena + 0x300000;
        if (expected[1])
            ksceKernelDcacheInvalidateRange(pcm, expected[1]);
        if (write_full(output, pcm, expected[1]))
            goto finished;
        for (unsigned i = 0; i < expected[1]; ++i)
            hash = (hash ^ pcm[i]) * 16777619u;
        total += expected[1];
    }
    unsigned char extra;
    if (ksceIoRead(input, &extra, 1) || total != header[2] || hash != header[3])
        goto finished;
    note("KERNEL REPLAY PASSED requests=%u bytes=%u pcm_fnv=%08x", header[1], total, hash);
    result = 0;

finished:
    if (input >= 0 && ksceIoClose(input) < 0)
        result = -1;
    if (output >= 0 && ksceIoClose(output) < 0)
        result = -1;
    return result;
}
#endif

#ifdef VV_KERNEL_OWNER_EXIT
static int await_owner_exit(void)
{
    unsigned polls = 0;
    while (!__atomic_load_n(&owner_exited, __ATOMIC_ACQUIRE) && polls++ < 1200)
        ksceKernelDelayThread(100000);
    unsigned kind = __atomic_load_n(&owner_exited, __ATOMIC_ACQUIRE);
    note("KERNEL OWNER EXIT OBSERVED owner=%08x kind=%u callback_process=%08x events=%u time_us=%llu",
         owner, kind, exit_process, __atomic_load_n(&owner_events, __ATOMIC_RELAXED),
         (unsigned long long) exit_time);
    return !kind || media_locked ? -1 : 0;
}
#endif

static int run(SceSize size, void *arguments)
{
    (void) size;
    (void) arguments;
    // Open worker resources in its own process context, independent of callers.
    log_fd = ksceIoOpen(ROOT "kernel-decode.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd < 0)
        goto failed;
    note("KERNEL DECODE process=%08x thread=%08x", ksceKernelGetProcessId(), ksceKernelGetThreadId());
    if (ksceKernelGetProcessId() != KERNEL_PID || validate_firmware() || prepare_image())
        goto failed;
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
        goto failed;
#ifdef VV_KERNEL_OWNER_EXIT
#ifdef VV_KERNEL_ACTIVE_EXIT
    note("KERNEL OWNER ACTIVE READY owner=%08x worker=%08x media=%d", owner,
         ksceKernelGetProcessId(), media_locked);
#else
    // All allocations and descriptors belong to this worker. Wait with media
    // unlocked so the first exit control isolates lifetime from in-flight RPCs.
    note("KERNEL OWNER EXIT READY owner=%08x worker=%08x media=%d", owner,
         ksceKernelGetProcessId(), media_locked);
    if (await_owner_exit())
        goto failed;
#endif
#endif
#ifdef VV_KERNEL_REPLAY
    if (replay_jobs())
        goto failed;
#endif
#ifdef VV_KERNEL_ACTIVE_EXIT
    if (await_owner_exit())
        goto failed;
#endif
    if (service_call(UINT32_MAX, 16))
        goto failed;

    // Complete the restore reset before releasing any memory MeP could access.
    memcpy(firmware + 0xeae70, saved_code, sizeof(saved_code));
    *(uint32_t *) (firmware + 0xeadf0) = saved_thunk;
    ksceKernelDcacheCleanRange(firmware + 0xead00, 0x200);
    if (reset(1) || memcmp(firmware + 0xeae70, saved_code, sizeof(saved_code)) ||
        *(uint32_t *) (firmware + 0xeadf0) != saved_thunk)
        goto failed;
    patched = 0;
    int released = ksceKernelUnlockRangeProc(KERNEL_PID, arena, ARENA_BYTES);
    note("kernel decoder range release=%08x", released);
    if (released < 0)
        goto failed;
    range_locked = 0;
    int freed = ksceKernelFreeMemBlock(block);
    note("kernel decoder free=%08x patch_restored=1 clock=%d", freed, *execution_clock);
    if (freed < 0)
        goto failed;
    block = -1;
    arena = NULL;
#ifdef VV_KERNEL_OWNER_EXIT
    int unregistered = ksceKernelUnregisterProcEventHandler(handler);
    note("kernel decoder owner callback unregister=%08x", unregistered);
    if (unregistered < 0)
        goto failed;
    handler = -1;
    unsigned count = __atomic_load_n(&owner_trace_count, __ATOMIC_ACQUIRE);
    note("kernel owner trace count=%u overflow=%u", count,
         count > OWNER_EVENT_CAPACITY ? count - OWNER_EVENT_CAPACITY : 0);
    for (unsigned i = 0; i < count && i < OWNER_EVENT_CAPACITY; ++i) {
        const OwnerEvent *event = &owner_trace[i];
        note("kernel owner event kind=%u type=%08x ready=%u time_us=%llu",
             event->kind, event->type, __atomic_load_n(&event->ready, __ATOMIC_ACQUIRE),
             (unsigned long long) event->time);
    }
#endif
    note("KERNEL DECODE FINISHED result=0");
    ksceIoClose(log_fd);
    log_fd = -1;
    __atomic_store_n(&completed, 1, __ATOMIC_RELEASE);
    return 0;

failed:
    note("RECOVERY REQUIRED: kernel decoder block=%08x range=%d patch=%d media=%d",
         block, range_locked, patched, media_locked);
    ksceIoClose(log_fd);
    log_fd = -1;
    for (;;)
        ksceKernelDelayThread(1000000);
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
#ifdef VV_KERNEL_OWNER_EXIT
    owner = ksceKernelGetProcessId();
    handler = ksceKernelRegisterProcEventHandler("VnzKernelOwner", &callbacks, 0);
    if (handler < 0)
        return SCE_KERNEL_START_FAILED;
#endif
    worker = ksceKernelCreateThread("VnzKernelDecode", run, 0x10000100, 0x10000, 0, 0, NULL);
    if (worker < 0 || ksceKernelStartThread(worker, 0, NULL) < 0) {
        if (worker >= 0)
            ksceKernelDeleteThread(worker);
        worker = -1;
#ifdef VV_KERNEL_OWNER_EXIT
        if (ksceKernelUnregisterProcEventHandler(handler) < 0)
            return SCE_KERNEL_START_SUCCESS;
        handler = -1;
#endif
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
