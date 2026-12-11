/* Experimental per-job syscalls. Never use this provider with the old mailbox
 * client: decoder/opcode and repeats/sequence deliberately form a new protocol. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdarg.h>
#include <stdint.h>
#include "mailbox.h"
#include "session.h"
#include "short_state.h"
#ifdef VV_RESIDENT_DECODER
#include "resident_decoder.h"
static VnzResidentLease lease;
#endif

extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);
extern int module_get_export_func(SceUID, const char *, uint32_t, uint32_t, uintptr_t *);

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define THREAD_SUSPENDED 0x8002802du

static SceUID owner = -1, gate = -1, log_fd = -1, mapping = -1;
static SceUID pending_thread = -1;
static VnzShortState state;
static VnzProbeImage descriptor;
static void *allocation;
static unsigned entry;
static unsigned char *kernel_image;
static VnzProbeMailbox response;
static unsigned char saved_code[24];
static uint32_t saved_thunk;
static int memory_locked, patched, media_locked;
static unsigned requests, replays, rpc_calls, rpc_max_us, stack_peak;
static uint64_t rpc_total_us;
static unsigned char *const firmware = (void *) 0x28200000;
#if VV_PROBE_MEP_CLOCK
static volatile int *execution_clock;
static int saved_job_clock;
#endif

static int (*event_handler)(int, int, void *, void *);
static int (*map_memory)(void **, const void *, unsigned, int, int, int);
static int (*rpc)(unsigned, void *, void *, void *);
static void *(*resource)(unsigned);
static int (*lock_suspend)(void);
static int (*unlock_suspend)(void);

static void note(const char *format, ...)
{
    if (log_fd < 0)
        log_fd = ksceIoOpen(ROOT "smoke.log", SCE_O_WRONLY | SCE_O_APPEND, 0666);
    char line[256];
    va_list args;
    va_start(args, format);
    int bytes = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (bytes <= 0)
        return;
    if ((unsigned) bytes >= sizeof(line))
        bytes = sizeof(line) - 1;
    ksceIoWrite(log_fd, line, bytes);
    ksceIoWrite(log_fd, "\n", 1);
}

static void retain_until_reboot(int result)
{
    note("RECOVERY REQUIRED: short phase=%u result=%08x; retaining allocation",
         state.phase, result);
    int synced = 0;
    ksceIoSyncByFd(log_fd, &synced);
    for (;;)
        ksceKernelDelayThread(1000000);
}

static int exported(uint32_t nid, void *target)
{
    return module_get_export_func(KERNEL_PID, "SceCodecEngineWrapper",
                                  0x51593f20, nid, target);
}

static int validate_firmware(void)
{
    tai_module_info_t wrapper = {.size = sizeof(wrapper)};
    tai_module_info_t avcodec = {.size = sizeof(avcodec)};
    uintptr_t physical = 0;
    if (taiGetModuleInfoForKernel(KERNEL_PID, "SceCodecEngineWrapper", &wrapper) < 0 ||
        taiGetModuleInfoForKernel(KERNEL_PID, "SceAvcodec", &avcodec) < 0 ||
        wrapper.module_nid != 0xc79aa393 || avcodec.module_nid != 0xf180f731 ||
        ksceKernelVAtoPA(firmware, &physical) < 0 || physical != 0x40800000)
        return -1;
    if (module_get_offset(KERNEL_PID, wrapper.modid, 0, 0x8d,
                          (uintptr_t *) &event_handler) < 0 ||
        module_get_offset(KERNEL_PID, avcodec.modid, 0, 0x89c1,
                          (uintptr_t *) &map_memory) < 0 ||
        exported(0x391bd4fd, &rpc) < 0 || exported(0x6a1184ea, &resource) < 0 ||
        exported(0xcb8703d8, &lock_suspend) < 0 || exported(0x091b0231, &unlock_suspend) < 0)
        return -1;
#if VV_PROBE_MEP_CLOCK
    if (module_get_offset(KERNEL_PID, wrapper.modid, 1, 0xbc,
                          (uintptr_t *) &execution_clock) < 0)
        return -1;
    note("short execution clock=%d per_job_override=%d", *execution_clock, VV_PROBE_MEP_CLOCK);
#endif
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

static int reset_event(int resume, unsigned event)
{
    unsigned caller;
    __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(caller));
    unsigned kernel = caller << 16;
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(kernel) : "memory");
    int result = event_handler(resume, event, NULL, NULL);
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(caller) : "memory");
    note("short reset phase=%u event=%08x result=%08x", state.phase, event, result);
    /* In the fingerprinted 0x200 handler, this error precedes acquisition of
     * the PLS mutex. Later reset failures have ambiguous hardware ownership. */
    if (event == 0x200 && (unsigned) result == THREAD_SUSPENDED)
        return VNZ_SHORT_RETRY;
    return result > 0 ? -1 : result;
}

static int map_image(void)
{
    void *page = NULL, *mep = NULL;
    SceSize bytes = 0;
    unsigned offset = 0;
    mapping = ksceKernelUserMap("VnzShortImage", 3, allocation, 0x400000,
                                &page, &bytes, &offset);
    note("short user map=%08x", mapping);
    if (mapping < 0)
        return mapping;
    kernel_image = (unsigned char *) page + offset;
    ksceKernelDcacheCleanRange(kernel_image, 0x400000);
    int result = map_memory(&mep, allocation, 0x400000,
                            SCE_KERNEL_MEMORY_REF_PERM_KERN_W, 2, 1);
    note("short mep map=%08x address=%08x", result, (unsigned) mep);
    if (result < 0)
        return result;
    memory_locked = 1;
    if ((unsigned) mep != 0x20000000)
        return -1;
    uint32_t *comm = (void *) (kernel_image + 256);
    memset(comm, 0, 512);
    comm[0] = (unsigned) mep;
    comm[1] = entry;
    comm[2] = 0x400000;
    ksceKernelDcacheCleanRange(comm, 512);
    return 0;
}

static int execute_job(void)
{
    unsigned char *request = kernel_image + 0x200000;
    unsigned bytes = descriptor.fixture_bytes;
    if (state.operation != VNZ_SHORT_JOB) {
        bytes = 16;
        memset(request, 0, bytes);
        *(uint32_t *) request = state.operation == VNZ_SHORT_OPEN ? 0 : UINT32_MAX;
    } else {
        ksceKernelDcacheInvalidateRange(request, bytes);
        unsigned operation = *(uint32_t *) request;
        if (operation < VV_JOB_OPEN || operation > VV_JOB_CLOSE)
            return -1;
    }
    uint32_t *comm = (void *) (kernel_image + 256);
    comm[3] = comm[4] = 0;
    comm[5] = bytes;
    ksceKernelDcacheCleanRange(request, bytes);
    ksceKernelDcacheCleanRange(comm, 512);
    void *arguments[4] = {resource(0), (void *) 0x2000010c,
                          (void *) 32, (void *) 0x20000100};
    if (!arguments[0])
        return -1;
    SceInt64 started = ksceKernelGetSystemTimeWide();
    int result = rpc(8, arguments, NULL, NULL);
    unsigned elapsed = (unsigned) (ksceKernelGetSystemTimeWide() - started);
    ++rpc_calls;
    rpc_total_us += elapsed;
    if (elapsed > rpc_max_us)
        rpc_max_us = elapsed;
    ksceKernelDcacheInvalidateRange(comm, 512);
    ksceKernelDcacheInvalidateRange(kernel_image + 0x300000, VV_JOB_OUTPUT_LIMIT);
    if (result < 0 || comm[3] != 0x56564a31 || !comm[11] ||
        comm[12] < 16 || comm[12] >= 0x10000)
        return -1;
    if (comm[12] > stack_peak)
        stack_peak = comm[12];
    response.response.reply = (vv_job_reply) {
        .status = (int32_t) comm[4], .handle = comm[5],
        .packets_consumed = comm[6], .frames = comm[7],
        .channels = comm[8], .rate = comm[9]
    };
    response.response.status = (int32_t) comm[4];
    if (state.operation != VNZ_SHORT_JOB && comm[4])
        return -1;
#ifdef VV_SHORT_HOLD_SEQUENCE
    if (state.operation == VNZ_SHORT_JOB && state.sequence == VV_SHORT_HOLD_SEQUENCE) {
        // A timer-thread LiveArea request arrives while this completed RPC
        // still owns media. The production-duration path has no delay.
        note("SHORT HOLD begin sequence=%u", state.sequence);
        int delayed = ksceKernelDelayThread(5000000);
        note("SHORT HOLD end sequence=%u result=%08x", state.sequence, delayed);
        if (delayed)
            return -1;
    }
#endif
    // Commit this phase before unlocking media: replay must not decode twice.
    return 0;
}

static int perform(void *context, VnzShortPhase phase)
{
    (void) context;
    int result;
    switch (phase) {
    case VNZ_SHORT_VALIDATE:
        return validate_firmware();
    case VNZ_SHORT_MAP:
        return map_image();
    case VNZ_SHORT_PATCH: {
        static const unsigned char loader[24] = {
            0xc0, 0x6f, 0x1a, 0x7b, 0x4e, 0xc9, 0x04, 0x00,
            0x4e, 0x00, 0x06, 0x4b, 0x00, 0x99, 0x0f, 0x10,
            0x07, 0x4b, 0x40, 0x6f, 0xbe, 0x10, 0x00, 0x00
        };
        memcpy(firmware + 0xeae70, loader, sizeof(loader));
        *(uint32_t *) (firmware + 0xeadf0) = 0x8eae70;
        ksceKernelDcacheCleanRange(firmware + 0xead00, 0x200);
        patched = 1;
        return 0;
    }
    case VNZ_SHORT_PREPARE:
    case VNZ_SHORT_RESTORE_PREPARE:
        return reset_event(0, 0x200);
    case VNZ_SHORT_SUSPEND:
    case VNZ_SHORT_RESTORE_SUSPEND:
        return reset_event(0, 0x400e);
    case VNZ_SHORT_RESUME:
    case VNZ_SHORT_RESTORE_RESUME:
        return reset_event(1, 0x1000e);
    case VNZ_SHORT_LOCK:
        result = lock_suspend();
        if ((unsigned) result == THREAD_SUSPENDED)
            return VNZ_SHORT_RETRY;
        if (result < 0)
            return result;
        media_locked = 1;
#if VV_PROBE_MEP_CLOCK
        saved_job_clock = *execution_clock;
        if (saved_job_clock != 41 && saved_job_clock != 55 && saved_job_clock != 83 &&
            saved_job_clock != 111 && saved_job_clock != 166 &&
            saved_job_clock != 222 && saved_job_clock != 333)
            return -1;
        // The RPC scheduler reads this field when it wakes Venezia. Restore
        // the preceding value before allowing this process to suspend.
        *execution_clock = VV_PROBE_MEP_CLOCK;
#endif
        return 0;
    case VNZ_SHORT_EXECUTE:
        return execute_job();
    case VNZ_SHORT_UNLOCK:
#if VV_PROBE_MEP_CLOCK
        *execution_clock = saved_job_clock;
#endif
        result = unlock_suspend();
        if (result < 0)
            return result;
        media_locked = 0;
        return 0;
    case VNZ_SHORT_RESTORE:
        memcpy(firmware + 0xeae70, saved_code, sizeof(saved_code));
        *(uint32_t *) (firmware + 0xeadf0) = saved_thunk;
        ksceKernelDcacheCleanRange(firmware + 0xead00, 0x200);
        return 0;
    case VNZ_SHORT_UNMAP:
        // The successful restore reset has stopped all access to this arena.
        if (memcmp(firmware + 0xeae70, saved_code, sizeof(saved_code)) ||
            *(uint32_t *) (firmware + 0xeadf0) != saved_thunk)
            return -1;
        note("short patch restored=1");
        patched = 0;
        result = ksceKernelUnlockRangeWithMode(SCE_KERNEL_MEMORY_REF_PERM_KERN_W,
                                               allocation, 0x400000);
        note("short release=%08x", result);
        if (result < 0)
            return result;
        memory_locked = 0;
        result = ksceKernelUserUnmap(mapping);
        note("short unmap=%08x", result);
        if (result < 0)
            return result;
        mapping = -1;
        kernel_image = NULL;
        return 0;
    default:
        return -1;
    }
}

static int transport_idle(void)
{
    return !state.open && !state.failed &&
           (!state.sequence || state.phase == VNZ_SHORT_DONE) &&
           mapping < 0 && !memory_locked && !patched && !media_locked;
}

#ifdef VV_RESIDENT_DECODER
static int control(const VnzResidentRequest *request)
{
    uint32_t caller = (uint32_t) ksceKernelGetProcessId();
    uint64_t generation = 0;
    int status;
    switch (request->operation) {
    case VNZ_RESIDENT_QUERY:
        return VNZ_LEASE_OK;
    case VNZ_RESIDENT_ATTACH:
        status = vnz_lease_attach(&lease, caller, request->observed_generation,
                                  request->nonce, transport_idle(), &generation);
        if (status == VNZ_LEASE_OK) {
            // Reset replay state only when the preceding arena is fully gone.
            // The lease generation rejects old requests before they reach it.
            owner = (SceUID) caller;
            pending_thread = -1;
            allocation = NULL;
            entry = 0;
            memset(&state, 0, sizeof(state));
            memset(&descriptor, 0, sizeof(descriptor));
            memset(&response, 0, sizeof(response));
            requests = replays = rpc_calls = rpc_max_us = stack_peak = 0;
            rpc_total_us = 0;
            note("RESIDENT DECODER ATTACHED generation=%llu owner=%08x",
                 (unsigned long long) generation, owner);
        }
        return status;
    case VNZ_RESIDENT_CHECK:
    case VNZ_RESIDENT_EXECUTE:
        return vnz_lease_check(&lease, caller, request->generation);
    case VNZ_RESIDENT_DETACH:
        status = vnz_lease_detach(&lease, caller, request->generation, transport_idle());
        if (status == VNZ_LEASE_OK)
            note("RESIDENT DECODER DETACHED generation=%llu idle=1",
                 (unsigned long long) lease.generation);
        return status;
    default:
        return VNZ_LEASE_INVALID;
    }
}

int vnzResidentDecoder(const VnzResidentDecoderRequest *user_request,
                       VnzResidentReply *user_reply)
#else
int vnzProbeRunSession(const VnzProbeImage *user_descriptor)
#endif
{
    // Preserve the caller context so the OS can suspend at the syscall boundary.
    if (gate < 0 || ksceKernelPollSema(gate, 1))
        return -1;
    VnzProbeImage incoming;
#ifdef VV_RESIDENT_DECODER
    VnzResidentDecoderRequest request;
    int status = VNZ_LEASE_INVALID;
    int result = ksceKernelCopyFromUser(&request, user_request, sizeof(request));
    if (result)
        goto finished;
    if (request.lease.magic != VNZ_RESIDENT_DECODER_MAGIC ||
        request.lease.version != VNZ_RESIDENT_VERSION || request.lease.reserved) {
        result = -1;
        goto finished;
    }
    static const VnzProbeImage empty;
    if (request.lease.operation != VNZ_RESIDENT_EXECUTE &&
        memcmp(&request.image, &empty, sizeof(empty))) {
        result = -1;
        goto finished;
    }
    status = control(&request.lease);
    if (request.lease.operation != VNZ_RESIDENT_EXECUTE || status != VNZ_LEASE_OK)
        goto reply;
    incoming = request.image;
#else
    int result = -1;
    if (ksceKernelGetProcessId() != owner)
        goto finished;
    result = ksceKernelCopyFromUser(&incoming, user_descriptor, sizeof(incoming));
    if (result)
        goto finished;
#endif
    if (!incoming.image || ((uintptr_t) incoming.image & 0x3ffff) ||
        incoming.size != 0x400000 || incoming.entry >= 0x30000 ||
        (incoming.decoder == VNZ_SHORT_JOB &&
         (incoming.fixture_bytes < 16 || incoming.fixture_bytes > VV_JOB_INPUT_LIMIT)) ||
        (incoming.decoder != VNZ_SHORT_JOB && incoming.fixture_bytes != 16)) {
        result = -1;
        goto finished;
    }
    int duplicate = incoming.repeats == state.sequence;
    if (duplicate && memcmp(&descriptor, &incoming, sizeof(incoming))) {
        result = -1;
        goto finished;
    }
    if (!duplicate && incoming.decoder != VNZ_SHORT_OPEN &&
        (incoming.image != allocation || incoming.entry != entry)) {
        result = -1;
        goto finished;
    }
    if (duplicate && state.phase != VNZ_SHORT_DONE &&
        pending_thread != ksceKernelGetThreadId()) {
        result = -1;
        goto finished;
    }
    result = vnz_short_begin(&state, incoming.repeats, incoming.decoder);
    if (result < 0)
        goto finished;
    if (duplicate) {
        ++replays;
    } else {
        descriptor = incoming;
        pending_thread = ksceKernelGetThreadId();
        ++requests;
        memset(&response, 0, sizeof(response));
        if (incoming.decoder == VNZ_SHORT_OPEN) {
            allocation = incoming.image;
            entry = incoming.entry;
            note("SHORT OPEN sequence=%u thread=%08x", state.sequence, pending_thread);
        }
    }
    if (result != VNZ_SHORT_CACHED) {
        result = vnz_short_advance(&state, perform, NULL);
        if (result == VNZ_SHORT_RETRY) {
            note("SHORT DEFERRED sequence=%u phase=%u", state.sequence, state.phase);
            result = 0;
#ifdef VV_RESIDENT_DECODER
            goto reply;
#else
            goto finished;
#endif
        }
        if (result)
            retain_until_reboot(result);
        response.response.ready = 1;
        response.response.sequence = state.sequence;
        if (state.operation == VNZ_SHORT_CLOSE) {
#if VV_PROBE_MEP_CLOCK
            note("short execution clock restored=%d value=%d",
                 *execution_clock == saved_job_clock, *execution_clock);
#endif
            note("SHORT CLOSED requests=%u replays=%u calls=%u rpc_total_us=%llu "
                 "rpc_max_us=%u stack_peak=%u", requests, replays, rpc_calls,
                 (unsigned long long) rpc_total_us, rpc_max_us, stack_peak);
        }
    }
    // Copy after close too: the user allocation outlives the kernel mapping.
    void *target = (unsigned char *) incoming.image + VNZ_MAILBOX_OFFSET +
                   offsetof(VnzProbeMailbox, response);
    result = ksceKernelCopyToUser(target, &response.response, sizeof(response.response));
#ifdef VV_RESIDENT_DECODER
reply:
    if (!result) {
        VnzResidentReply reply = {
            .magic = VNZ_RESIDENT_DECODER_MAGIC,
            .status = status,
            .phase = lease.phase,
            .owner = lease.owner,
            .generation = lease.generation
        };
        result = ksceKernelCopyToUser(user_reply, &reply, sizeof(reply));
    }
#endif
finished:
    if (log_fd >= 0) {
        ksceIoClose(log_fd);
        log_fd = -1;
    }
    if (ksceKernelSignalSema(gate, 1) < 0)
        retain_until_reboot(-1);
    return result;
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
#ifndef VV_RESIDENT_DECODER
    owner = ksceKernelGetProcessId();
#endif
    gate = ksceKernelCreateSema("VnzShortGate", 0, 1, 1, NULL);
    log_fd = ksceIoOpen(ROOT "smoke.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (gate < 0 || log_fd < 0) {
        if (gate >= 0)
            ksceKernelDeleteSema(gate);
        if (log_fd >= 0)
            ksceIoClose(log_fd);
        gate = log_fd = -1;
        return SCE_KERNEL_START_FAILED;
    }
    note("SHORT PROVIDER READY owner=%08x; no MeP access", owner);
#ifdef VV_RESIDENT_DECODER
    note("RESIDENT DECODER READY version=%u; explicit close/detach required",
         VNZ_RESIDENT_VERSION);
#endif
#ifdef VV_SHORT_HOLD_SEQUENCE
    note("SHORT CONTROL HOLD sequence=%u ms=5000", VV_SHORT_HOLD_SEQUENCE);
#endif
    ksceIoClose(log_fd);
    log_fd = -1;
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    if (gate < 0 || ksceKernelPollSema(gate, 1))
        return SCE_KERNEL_STOP_CANCEL;
    if (!transport_idle()
#ifdef VV_RESIDENT_DECODER
        || lease.phase != VNZ_LEASE_FREE
#endif
    ) {
        ksceKernelSignalSema(gate, 1);
        return SCE_KERNEL_STOP_CANCEL;
    }
    if (ksceKernelDeleteSema(gate) < 0) {
        ksceKernelSignalSema(gate, 1);
        return SCE_KERNEL_STOP_CANCEL;
    }
    gate = -1;
    owner = -1;
    return SCE_KERNEL_STOP_SUCCESS;
}
