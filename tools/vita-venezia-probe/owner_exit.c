/* Observe exit ordering and caller context. No codec operations or exit veto. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/proc_event.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#include <stdint.h>
#ifdef VV_EXIT_KERNEL_ARENA
#include <psp2kern/kernel/cpu.h>
#include <taihen.h>
#endif
#ifdef VV_EXIT_PLS
#include <psp2kern/kernel/processmgr.h>
#include <taihen.h>
extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);

typedef struct {
    int result;
    uintptr_t address;
    uint32_t media_44, references_48, preparing_4c;
} PlsSnapshot;

static int codec_key;

static void snapshot_pls(SceUID pid, PlsSnapshot *snapshot)
{
    void *storage = NULL;
    // The final argument is zero: observe existing storage; never create it.
    snapshot->result = ksceKernelGetProcessLocalStorageAddrForPid(pid, codec_key, &storage, 0);
    snapshot->address = (uintptr_t) storage;
    if (!snapshot->result && storage) {
        const volatile uint32_t *words = storage;
        snapshot->media_44 = words[0x44 / 4];
        snapshot->references_48 = words[0x48 / 4];
        snapshot->preparing_4c = words[0x4c / 4];
    }
}
#endif

#define EVENT_CAPACITY 128
#define SENTINEL 0x564e5a45u

typedef struct {
    unsigned ready;
    unsigned kind;
    int type;
    SceUID process;
    SceUID thread;
    SceInt64 time;
    unsigned context;
    int copied;
    uint32_t value;
#ifdef VV_EXIT_PLS
    PlsSnapshot owner_pls, kernel_pls;
#endif
} Event;

static Event events[EVENT_CAPACITY];
static unsigned count;
static SceUID owner = -1, handler = -1;
static uintptr_t user_address;
#ifdef VV_EXIT_KERNEL_ARENA
#define KERNEL_ARENA_BYTES 0x400000u
static SceUID arena_block = -1;
static uint32_t *arena;
static uintptr_t arena_physical;

static uint32_t arena_pattern(unsigned index)
{
    return (index * 0x9e3779b9u) ^ 0x564e5a41u;
}

static unsigned arena_page_mismatches(void)
{
    unsigned mismatches = 0;
    // Check both ends of every page; a matching base alone is insufficient.
    for (unsigned offset = 0; offset < KERNEL_ARENA_BYTES; offset += 0x1000) {
        const unsigned ends[] = {offset, offset + 0xfff};
        for (unsigned i = 0; i < 2; ++i) {
            uintptr_t physical = 0;
            int result = ksceKernelVAtoPA((const char *) arena + ends[i], &physical);
            mismatches += result < 0 || physical != arena_physical + ends[i];
        }
    }
    return mismatches;
}

static int allocate_kernel_arena(void)
{
    SceKernelAllocMemBlockKernelOpt options = {
        .size = sizeof(options),
        .attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_PID,
        .pid = KERNEL_PID
    };
    arena_block = ksceKernelAllocMemBlock("VnzOwnerKernelArena",
        SCE_KERNEL_MEMBLOCK_TYPE_KERNEL_CDRAM_RW, KERNEL_ARENA_BYTES, &options);
    if (arena_block < 0)
        return -1;
    if (ksceKernelGetMemBlockBase(arena_block, (void **) &arena) < 0 ||
        ksceKernelVAtoPA(arena, &arena_physical) < 0)
        return -1;
    if (arena_physical < 0x20000000 || arena_physical > 0x28000000 - KERNEL_ARENA_BYTES ||
        arena_page_mismatches())
        return -1;
    for (unsigned i = 0; i < KERNEL_ARENA_BYTES / sizeof(*arena); ++i)
        arena[i] = arena_pattern(i);
    return 0;
}
#endif
#ifdef VV_EXIT_MAP
static SceUID mapping = -1;
static int range_locked;
static int exit_release = 1, exit_unmap = 1;
static unsigned cleanup_count;

static void release_owner_mapping(void)
{
    if (!range_locked && mapping < 0)
        return;
    ++cleanup_count;
    // Exit callbacks run in the kernel process. Release the owner's range
    // explicitly; the current-process variant would address the wrong space.
    if (range_locked) {
        exit_release = ksceKernelUnlockRangeProc(owner, (void *) user_address, 0x40000);
        if (!exit_release)
            range_locked = 0;
    }
    if (mapping >= 0) {
        exit_unmap = ksceKernelUserUnmap(mapping);
        if (!exit_unmap)
            mapping = -1;
    }
}

static int failed_start(void)
{
    release_owner_mapping();
    // Never let the loader discard callback code or retained mappings.
    if (range_locked || mapping >= 0 || ksceKernelUnregisterProcEventHandler(handler) < 0)
        return SCE_KERNEL_START_SUCCESS;
    handler = -1;
    return SCE_KERNEL_START_FAILED;
}
#endif

static int record(SceUID pid, unsigned kind, int type)
{
    if (pid != owner)
        return 0;
    unsigned index = __atomic_fetch_add(&count, 1, __ATOMIC_RELAXED);
    if (index < EVENT_CAPACITY) {
        Event *event = &events[index];
        event->kind = kind;
        event->type = type;
        event->process = ksceKernelGetProcessId();
        event->thread = ksceKernelGetThreadId();
        event->time = ksceKernelGetSystemTimeWide();
        __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(event->context));
        event->copied = 1;
#ifdef VV_EXIT_PLS
        snapshot_pls(owner, &event->owner_pls);
        snapshot_pls(KERNEL_PID, &event->kernel_pls);
#endif
        // Only exit/kill callbacks inspect the owner's still-live sentinel.
        if (kind == 2 || kind == 3) {
            event->copied = ksceKernelCopyFromUserProc(
                owner, &event->value, (const void *) user_address, sizeof(event->value));
        }
        __atomic_store_n(&event->ready, 1, __ATOMIC_RELEASE);
    }
#ifdef VV_EXIT_MAP
    // Bounded trace overflow must not suppress release of an owned mapping.
    if (kind == 2 || kind == 3)
        release_owner_mapping();
#endif
    return 0;
}

static int on_exit(SceUID pid, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 2, 0);
}

static int on_kill(SceUID pid, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 3, 0);
}

static int on_stop(SceUID pid, int type, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 4, type);
}

static int on_start(SceUID pid, int type, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 5, type);
}

static const SceProcEventHandler callbacks = {
    .size = sizeof(callbacks),
    .exit = on_exit,
    .kill = on_kill,
    .stop = on_stop,
    .start = on_start
};

int module_start(SceSize size, const void *arguments)
{
    if (size != sizeof(user_address) || !arguments)
        return SCE_KERNEL_START_FAILED;
    owner = ksceKernelGetProcessId();
#ifdef VV_EXIT_PLS
    tai_module_info_t wrapper = {.size = sizeof(wrapper)};
    uintptr_t key_address = 0;
    if (taiGetModuleInfoForKernel(KERNEL_PID, "SceCodecEngineWrapper", &wrapper) < 0 ||
        wrapper.module_nid != 0xc79aa393 ||
        module_get_offset(KERNEL_PID, wrapper.modid, 1, 0, &key_address) < 0)
        return SCE_KERNEL_START_FAILED;
    codec_key = *(const int *) key_address;
#endif
    memcpy(&user_address, arguments, sizeof(user_address));
    uint32_t value = 0;
    if (ksceKernelCopyFromUserProc(owner, &value, (const void *) user_address, sizeof(value)) < 0 ||
        value != SENTINEL)
        return SCE_KERNEL_START_FAILED;
#ifdef VV_EXIT_KERNEL_ARENA
    if (allocate_kernel_arena()) {
        if (arena_block >= 0 && ksceKernelFreeMemBlock(arena_block) < 0)
            return SCE_KERNEL_START_SUCCESS;
        arena_block = -1;
        return SCE_KERNEL_START_FAILED;
    }
#endif
    handler = ksceKernelRegisterProcEventHandler("VnzOwnerExit", &callbacks, 0);
    if (handler < 0) {
#ifdef VV_EXIT_KERNEL_ARENA
        if (ksceKernelFreeMemBlock(arena_block) < 0)
            return SCE_KERNEL_START_SUCCESS;
        arena_block = -1;
#endif
        return SCE_KERNEL_START_FAILED;
    }
#ifdef VV_EXIT_PLS
    record(owner, 0, 0);
#endif
#ifdef VV_EXIT_MAP
    void *page = NULL;
    SceSize bytes = 0;
    unsigned offset = 0;
    mapping = ksceKernelUserMap("VnzOwnerMap", 3, (const void *) user_address, 0x40000,
                                &page, &bytes, &offset);
    if (mapping < 0)
        return failed_start();
    int locked = ksceKernelLockRangeWithMode(SCE_KERNEL_MEMORY_REF_PERM_KERN_W,
                                             (void *) user_address, 0x40000);
    if (locked < 0)
        return failed_start();
    range_locked = 1;
#endif
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    SceUID file = ksceIoOpen("ux0:data/Celeste/venezia-probe/owner-exit.log",
                             SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (file < 0)
        return SCE_KERNEL_STOP_CANCEL;
    int removed = ksceKernelUnregisterProcEventHandler(handler);
    char line[256];
    int bytes = snprintf(line, sizeof(line), "OWNER EXIT owner=%08x unregister=%08x events=%u overflow=%u\n",
                         owner, removed, count, count > EVENT_CAPACITY ? count - EVENT_CAPACITY : 0);
    ksceIoWrite(file, line, bytes);
    if (removed < 0) {
        ksceIoClose(file);
        return SCE_KERNEL_STOP_CANCEL;
    }
    handler = -1;
#ifdef VV_EXIT_KERNEL_ARENA
    void *base = NULL;
    uintptr_t physical = 0;
    int queried = ksceKernelGetMemBlockBase(arena_block, &base);
    int translated = queried < 0 ? queried : ksceKernelVAtoPA(base, &physical);
    unsigned mismatches = 0;
    unsigned page_mismatches = KERNEL_ARENA_BYTES / 0x1000 * 2;
    if (queried >= 0 && translated >= 0 && base == arena && physical == arena_physical) {
        page_mismatches = arena_page_mismatches();
        for (unsigned i = 0; i < KERNEL_ARENA_BYTES / sizeof(*arena); ++i)
            mismatches += arena[i] != arena_pattern(i);
    } else {
        mismatches = KERNEL_ARENA_BYTES / sizeof(*arena);
    }
    int released = mismatches || page_mismatches ? -1 : ksceKernelFreeMemBlock(arena_block);
    bytes = snprintf(line, sizeof(line),
        "KERNEL ARENA query=%08x translate=%08x physical=%08x bytes=%u mismatches=%u release=%08x\n",
        queried, translated, (unsigned) physical, KERNEL_ARENA_BYTES, mismatches, released);
    ksceIoWrite(file, line, bytes);
    bytes = snprintf(line, sizeof(line), "KERNEL ARENA pages=%u endpoint_mismatches=%u\n",
        KERNEL_ARENA_BYTES / 0x1000, page_mismatches);
    ksceIoWrite(file, line, bytes);
    if (released < 0) {
        ksceIoClose(file);
        return SCE_KERNEL_STOP_CANCEL;
    }
    arena_block = -1;
    arena = NULL;
#endif
#ifdef VV_EXIT_MAP
    bytes = snprintf(line, sizeof(line),
                     "OWNER MAPPING cleanup=%u release=%08x unmap=%08x locked=%d mapping=%08x\n",
                     cleanup_count, exit_release, exit_unmap, range_locked, mapping);
    ksceIoWrite(file, line, bytes);
    // A failed release is diagnostic evidence, never permission to discard
    // ownership silently. Keep the module for the established reboot recovery.
    if (range_locked || mapping >= 0) {
        ksceIoClose(file);
        return SCE_KERNEL_STOP_CANCEL;
    }
#endif
    for (unsigned i = 0; i < count && i < EVENT_CAPACITY; ++i) {
        const Event *event = &events[i];
        bytes = snprintf(line, sizeof(line),
            "event=%u type=%08x ready=%u process=%08x thread=%08x context=%08x "
            "time_us=%llu copy=%08x value=%08x\n",
            event->kind, event->type, __atomic_load_n(&event->ready, __ATOMIC_ACQUIRE),
            event->process, event->thread, event->context,
            (unsigned long long) event->time, event->copied, event->value);
        if (bytes > 0 && (unsigned) bytes < sizeof(line))
            ksceIoWrite(file, line, bytes);
#ifdef VV_EXIT_PLS
        const PlsSnapshot *snapshots[] = {&event->owner_pls, &event->kernel_pls};
        for (unsigned target = 0; target < 2; ++target) {
            const PlsSnapshot *snapshot = snapshots[target];
            bytes = snprintf(line, sizeof(line),
                "pls event=%u type=%08x target=%s result=%08x address=%08x "
                "media44=%u refs48=%u preparing4c=%u; read only\n",
                event->kind, event->type, target ? "kernel" : "owner", snapshot->result,
                (unsigned) snapshot->address, snapshot->media_44,
                snapshot->references_48, snapshot->preparing_4c);
            if (bytes > 0 && (unsigned) bytes < sizeof(line))
                ksceIoWrite(file, line, bytes);
        }
#endif
    }
    static const char finished[] = "OWNER EXIT OBSERVER FINISHED; no media access\n";
    ksceIoWrite(file, finished, sizeof(finished) - 1);
    ksceIoClose(file);
    return SCE_KERNEL_STOP_SUCCESS;
}
