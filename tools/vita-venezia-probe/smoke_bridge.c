/* Synchronous hardware experiment. Restore every patch before returning to
 * the caller. The optional syscall path releases the module loader first. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#ifdef VV_PROBE_LIVEAREA_URI
#include <psp2kern/kernel/suspend.h>
#endif
#if defined(VV_PROBE_LIFECYCLE_TRACE) || defined(VV_PROBE_LOCK_CONTROL)
#include <psp2kern/kernel/processmgr.h>
#endif
#include <taihen.h>
#include <stdarg.h>
#include <stdint.h>
#include "session.h"
#if defined(VV_PROBE_JOB_SERVICE) || defined(VV_PROBE_MAILBOX)
#include "job_control.h"
#endif
#ifdef VV_PROBE_MAILBOX
#include "mailbox.h"
#endif

extern int module_get_offset(SceUID, SceUID, int, size_t, uintptr_t *);
extern int module_get_export_func(SceUID, const char *, uint32_t, uint32_t,
                                  uintptr_t *);

static SceUID log_fd;
static int (*event_handler)(int, int, void *, void *);
static int (*map_memory)(void **, const void *, unsigned, int, int, int);
static int (*rpc)(unsigned, void *, void *, void *);
static void *(*resource)(unsigned);
static int (*lock_suspend)(void);
static int (*unlock_suspend)(void);

#ifdef VV_PROBE_SYSCALL
static SceUID session_gate = -1;
static SceUID owner_pid = -1;
#endif

#ifdef VV_PROBE_LOCK_REENTRY
/* This control owns no decoder memory. Retain its phase across syscall replay
 * so resuming a cancelled mutex wait cannot repeat the media-lock window. */
static struct {
    unsigned token;
    unsigned entries;
    int waiting;
    int complete;
    int result;
} lock_control;
#endif

#ifdef VV_PROBE_RETURN_WATCH
#ifdef VV_PROBE_CAPTURE_DISPLAY
void vnz_capture_display(SceUID log);
#endif
static SceUID return_watcher = -1, watched_thread = -1;
static int return_watch_stop, return_watch_done;

static int observe_return(SceSize size, void *argument)
{
    (void) size;
    (void) argument;
    SceUID file = ksceIoOpen("ux0:data/Celeste/venezia-probe/return-watch.log",
                            SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    for (unsigned i = 0; file >= 0 && i < 60; ++i) {
#ifdef VV_PROBE_CAPTURE_DISPLAY
        if (i == 28)
            vnz_capture_display(file);
#endif
#ifdef VV_PROBE_LIVEAREA_URI
        // Keep display locking out of the explicit LiveArea suspension test.
        int tick = ksceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        char tick_message[64];
        int tick_bytes = snprintf(tick_message, sizeof(tick_message),
                                  "control wake tick=%08x\n", tick);
        if (tick_bytes > 0 && (unsigned) tick_bytes < sizeof(tick_message))
            ksceIoWrite(file, tick_message, tick_bytes);
#endif
        SceUID target = __atomic_load_n(&watched_thread, __ATOMIC_ACQUIRE);
        SceKernelThreadInfo info = {.size = sizeof(info)};
        int process_status = 0;
        int process_result = ksceKernelGetProcessStatus(owner_pid, &process_status);
        int thread_result = target < 0 ? -1 : ksceKernelGetThreadInfo(target, &info);
        char message[256];
        int length = snprintf(message, sizeof(message),
                              "time_us=%llu observer_pid=%08x owner=%08x process=%08x/%08x "
                              "thread=%08x query=%08x status=%08x wait=%08x/%08x\n",
                              (unsigned long long) ksceKernelGetSystemTimeWide(),
                              ksceKernelGetProcessId(), owner_pid, process_result, process_status,
                              target, thread_result, info.status, info.waitType, info.waitId);
        if (length > 0 && (unsigned) length < sizeof(message))
            ksceIoWrite(file, message, length);
        if (__atomic_load_n(&return_watch_stop, __ATOMIC_ACQUIRE))
            break;
        ksceKernelDelayThread(2000000);
    }
    if (file >= 0) {
        static const char ended[] = "RETURN WATCH FINISHED\n";
        ksceIoWrite(file, ended, sizeof(ended) - 1);
        ksceIoClose(file);
    }
    __atomic_store_n(&return_watch_done, 1, __ATOMIC_RELEASE);
    return 0;
}
#endif

#ifdef VV_PROBE_TRACE
static volatile int trace_stop;
static volatile uint32_t *trace_word = (void *) 0x28101404;
#ifdef VV_PROBE_PROFILE
static unsigned stage_samples[256];
#endif
#endif

static void note(const char *format, ...)
{
    char line[256];
    va_list args;
    va_start(args, format);
    int length = vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    if (length > 0) {
        if ((unsigned) length >= sizeof(line))
            length = sizeof(line) - 1;
        ksceIoWrite(log_fd, line, length);
        ksceIoWrite(log_fd, "\n", 1);
    }
}

static void flush_notes(void)
{
    /* The kernel API takes a result pointer, unlike the user API's flags. */
    int status = 0;
    int result = ksceIoSyncByFd(log_fd, &status);
    if (result < 0 || status < 0)
        note("log sync=%08x status=%08x", result, status);
}

static int exported(uint32_t nid, void *target)
{
    int result = module_get_export_func(KERNEL_PID, "SceCodecEngineWrapper",
                                       0x51593f20, nid, target);
    note("export %08x=%08x", nid, result);
#ifdef VV_PROBE_LIFECYCLE_TRACE
    if (result >= 0)
        note("export address=%08x wrapper_offset=%08x", *(unsigned *) target,
             *(unsigned *) target - ((unsigned) event_handler - 0x8d));
#endif
    return result;
}

static void note_lifecycle(const char *phase)
{
#ifdef VV_PROBE_LIFECYCLE_TRACE
    SceUID pid = ksceKernelGetProcessId();
    SceUID thread = ksceKernelGetThreadId();
    SceKernelThreadInfo info = { .size = sizeof(info) };
    int process_status = 0;
    int process_result = ksceKernelGetProcessStatus(pid, &process_status);
    int thread_result = ksceKernelGetThreadInfo(thread, &info);
    note("lifecycle %s time_us=%llu pid=%08x query=%08x status=%08x",
         phase, (unsigned long long) ksceKernelGetSystemTimeWide(),
         pid, process_result, process_status);
    note("thread=%08x query=%08x status=%08x wait=%08x/%08x",
         thread, thread_result, info.status, info.waitType, info.waitId);
#else
    (void) phase;
#endif
}

#ifdef VV_PROBE_TRACE
static int trace_monitor(SceSize size, void *argument)
{
    (void) size;
    (void) argument;
#ifndef VV_PROBE_PROFILE
    uint32_t previous = ~0u;
    unsigned ticks = 0;
#endif
    while (!trace_stop) {
        uint32_t progress = *trace_word;
#ifdef VV_PROBE_PROFILE
        ++stage_samples[progress >> 24];
        ksceKernelDelayThread(250);
#else
        if (progress != previous || ++ticks >= 500) {
            note("mep progress=%08x", progress);
            previous = progress;
            ticks = 0;
        }
        ksceKernelDelayThread(20000);
#endif
    }
    return 0;
}
#endif

static int reset(void)
{
    note_lifecycle("before reset");
    unsigned state;
    __asm__ volatile("mrc p15, 0, %0, c13, c0, 3" : "=r"(state));
    unsigned kernel_state = state << 16;
#ifdef VV_PROBE_PREPARE_RESET
    /* Resume releases the process-local fast mutex. The normal 0x200 phase
     * acquires it before global suspend; test that pairing explicitly. */
    note("reset prepare begin");
    flush_notes();
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(kernel_state) : "memory");
    int prepared = event_handler(0, 0x200, NULL, NULL);
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(state) : "memory");
    note("reset prepare returned=%08x", prepared);
    note_lifecycle("after prepare");
    flush_notes();
    if (prepared < 0)
        return prepared;
#endif
    note("reset suspend begin");
    flush_notes();
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(kernel_state) : "memory");
    int suspend = event_handler(0, 0x400e, NULL, NULL);
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(state) : "memory");
    note("reset suspend returned=%08x", suspend);
    flush_notes();
    if (suspend < 0)
        return suspend;

    note("reset resume begin");
    flush_notes();
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(kernel_state) : "memory");
    int resume = event_handler(1, 0x1000e, NULL, NULL);
    __asm__ volatile("mcr p15, 0, %0, c13, c0, 3" :: "r"(state) : "memory");
    note("reset suspend=%08x resume=%08x", suspend, resume);
    /* The resume callback restarts Venezia, then releases the process-local
     * framework mutex. This standalone caller does not own that mutex. */
#ifndef VV_PROBE_PREPARE_RESET
    if ((unsigned) resume == 0x80028165 && suspend == 0)
        return 0;
#endif
    return resume;
}

static void retain_until_reboot(const char *operation, int result)
{
    /* A failed reset does not prove that MeP stopped using the allocation.
     * Keep the call pending so the user harness cannot free its buffers. */
    note("RECOVERY REQUIRED: %s=%08x; retaining allocation", operation, result);
    flush_notes();
    for (;;)
        ksceKernelDelayThread(1000000);
}

#if defined(VV_PROBE_JOB_SERVICE) || defined(VV_PROBE_MAILBOX)
typedef struct {
    unsigned char *image;
    uint32_t *comm;
    void **arguments;
    unsigned calls, total_us, maximum_us, stack_peak, original_sp;
} JobTransport;

static int job_request(void *opaque, unsigned bytes, vv_job_reply *reply)
{
    JobTransport *transport = opaque;
    uint32_t *comm = transport->comm;
    comm[3] = 0;
    comm[4] = 0;
    comm[5] = bytes;
    ksceKernelDcacheCleanRange(transport->image + 0x200000, bytes);
    ksceKernelDcacheCleanRange(comm, 512);
    SceInt64 started = ksceKernelGetSystemTimeWide();
    int result = rpc(8, transport->arguments, NULL, NULL);
    unsigned elapsed = (unsigned) (ksceKernelGetSystemTimeWide() - started);
    ++transport->calls;
    transport->total_us += elapsed;
    if (elapsed > transport->maximum_us)
        transport->maximum_us = elapsed;
    /* The client accumulates PCM at 0x310000. Do not invalidate its dirty
     * ARM cache lines while fetching the next MeP output window. */
    ksceKernelDcacheInvalidateRange(comm, 512);
    ksceKernelDcacheInvalidateRange(transport->image + 0x300000, VV_JOB_OUTPUT_LIMIT);
    if (result < 0 || comm[3] != 0x56564a31 || !comm[11] ||
        comm[12] < 16 || comm[12] >= 0x10000)
        return -1;
    transport->original_sp = comm[11];
    if (comm[12] > transport->stack_peak)
        transport->stack_peak = comm[12];
    reply->status = (int32_t) comm[4];
    reply->handle = comm[5];
    reply->packets_consumed = comm[6];
    reply->frames = comm[7];
    reply->channels = comm[8];
    reply->rate = comm[9];
    return reply->status;
}
#endif

#ifdef VV_PROBE_MAILBOX
static int mailbox_service(JobTransport *transport)
{
    VnzProbeMailbox *mailbox = (void *) (transport->image + VNZ_MAILBOX_OFFSET);
    unsigned char *request = transport->image + 0x200000;
    ksceKernelDcacheInvalidateRange(mailbox, sizeof(*mailbox));
    if (mailbox->magic != VNZ_MAILBOX_MAGIC || mailbox->sequence)
        return -1;

    vv_job_reply reply = {0};
    memset(request, 0, 16);
    int result = job_request(transport, 16, &reply);
    if (result)
        return result;
    mailbox->response.status = 0;
    vnz_mailbox_barrier();
    mailbox->response.ready = 1;
    ksceKernelDcacheCleanRange(&mailbox->response, sizeof(mailbox->response));
    note("MAILBOX READY");
    flush_notes();

    unsigned sequence = 0, requests = 0;
    for (;;) {
        ksceKernelDcacheInvalidateRange(mailbox, 256);
        unsigned next = mailbox->sequence;
        if (next == sequence) {
            ksceKernelDelayThread(100);
            continue;
        }
        vnz_mailbox_barrier();
        if (next != sequence + 1 || mailbox->magic != VNZ_MAILBOX_MAGIC) {
            result = -1;
            break;
        }
        sequence = next;
        unsigned bytes = mailbox->bytes;
        if (mailbox->stop) {
            result = mailbox->stop == 1 && bytes == 0 ? 0 : -1;
            break;
        }
        memset(&reply, 0, sizeof(reply));
        int status = VV_INVALID;
        if (bytes >= 16 && bytes <= VV_JOB_INPUT_LIMIT) {
            ksceKernelDcacheInvalidateRange(request, bytes);
            unsigned operation = *(uint32_t *) request;
            if (operation >= VV_JOB_OPEN && operation <= VV_JOB_CLOSE)
                status = job_request(transport, bytes, &reply);
        }
        ++requests;
        mailbox->response.reply = reply;
        mailbox->response.status = status;
        ksceKernelDcacheCleanRange(&mailbox->response, sizeof(mailbox->response));
        vnz_mailbox_barrier();
        mailbox->response.sequence = sequence;
        ksceKernelDcacheCleanRange(&mailbox->response, 32);
    }

    /* Clear retained decoders before restoring firmware and releasing mappings. */
    memset(request, 0, 16);
    *(uint32_t *) request = UINT32_MAX;
    int cleared = job_request(transport, 16, &reply);
    if (cleared)
        result = cleared;
    note("MAILBOX %s requests=%u calls=%u rpc_total_us=%u rpc_max_us=%u arena_peak=%u stack_peak=%u",
         result ? "FAILED" : "PASSED", requests, transport->calls,
         transport->total_us, transport->maximum_us, transport->comm[10],
         transport->stack_peak);
    return result;
}
#endif

static int run_session(SceSize size, const void *arguments)
{
#ifdef VV_PROBE_SYSCALL
    int log_mode = SCE_O_APPEND;
#else
    int log_mode = SCE_O_TRUNC;
#endif
    log_fd = ksceIoOpen("ux0:data/Celeste/venezia-probe/smoke.log",
                       SCE_O_WRONLY | SCE_O_CREAT | log_mode, 0666);
    if (log_fd < 0)
        return -1;
    note("BRIDGE STARTED");
    flush_notes();
#ifdef VV_PROBE_IO_ONLY
    note("IO PROBE PASSED; no MeP access");
    ksceIoClose(log_fd);
    return 0;
#endif
    int result = -1;
    SceUID mapping = -1;
    int locked = 0, patched = 0, memory_locked = 0;
    int *execution_clock = NULL, saved_clock = 0, clock_changed = 0;
    unsigned char *firmware = (void *) 0x28200000;
    unsigned char saved_code[24];
    uint32_t saved_thunk = 0;
    VnzProbeImage image = {0};
    uintptr_t physical = 0;
    void *kernel_page = NULL, *mep_base = NULL;
    SceSize kernel_size = 0;
    unsigned kernel_offset = 0;
    int reference_mode = SCE_KERNEL_MEMORY_REF_PERM_KERN_R;
#ifdef VV_PROBE_TRACE
    SceUID monitor = -1;
    uint32_t saved_progress = 0;
    int trace_saved = 0;
#endif
    tai_module_info_t wrapper = { .size = sizeof(wrapper) };
    tai_module_info_t avcodec = { .size = sizeof(avcodec) };

    if (size != sizeof(image))
        goto finished;
    memcpy(&image, arguments, sizeof(image));
    if (!image.image || image.entry >= 0x40000 || image.decoder > 3 ||
        image.size != (image.decoder ? 0x400000u : 0x40000u) ||
        image.repeats < 1 || image.repeats > 8 ||
        (image.decoder && (!image.fixture_bytes || image.fixture_bytes > 0x100000)))
        goto finished;
#ifdef VV_PROBE_MAILBOX
    if (image.decoder != 3 || image.fixture_bytes != 16 || image.repeats != 1)
        goto finished;
#elif defined(VV_PROBE_JOB_SERVICE)
    if (image.decoder != 2 || image.fixture_bytes > 0xf0000 || image.repeats != 1)
        goto finished;
#else
    if (image.decoder >= 2)
        goto finished;
#endif
    if (taiGetModuleInfoForKernel(KERNEL_PID, "SceCodecEngineWrapper", &wrapper) < 0 ||
        taiGetModuleInfoForKernel(KERNEL_PID, "SceAvcodec", &avcodec) < 0)
        goto finished;
    note("modules=%08x/%08x", wrapper.module_nid, avcodec.module_nid);
    if (wrapper.module_nid != 0xc79aa393 || avcodec.module_nid != 0xf180f731)
        goto finished;
    if (module_get_offset(KERNEL_PID, wrapper.modid, 1, 0xbc,
                          (uintptr_t *) &execution_clock) < 0)
        goto finished;
    saved_clock = *execution_clock;
    note("execution clock=%d override=%d", saved_clock, VV_PROBE_MEP_CLOCK);
#if VV_PROBE_MEP_CLOCK
    /* VVNZRunner's supported clock field is fingerprinted with the module.
     * Restore the owner's value on every completed exit, including errors. */
    if (saved_clock != 41 && saved_clock != 55 && saved_clock != 83 &&
        saved_clock != 111 && saved_clock != 166 && saved_clock != 222 && saved_clock != 333)
        goto finished;
    *execution_clock = VV_PROBE_MEP_CLOCK;
    clock_changed = 1;
#endif
    if (module_get_offset(KERNEL_PID, wrapper.modid, 0, 0x8d,
                          (uintptr_t *) &event_handler) < 0 ||
        module_get_offset(KERNEL_PID, avcodec.modid, 0, 0x89c1,
                          (uintptr_t *) &map_memory) < 0)
        goto finished;
    if (exported(0x391bd4fd, &rpc) < 0 ||
        exported(0x6a1184ea, &resource) < 0 ||
        exported(0xcb8703d8, &lock_suspend) < 0 ||
        exported(0x091b0231, &unlock_suspend) < 0)
        goto finished;
#ifdef VV_PROBE_LOCK_CONTROL
    /* Isolate the kernel wait, media counter, and PLS mutex in stages.
     * These controls never reset firmware, change its flags, or execute MeP. */
    static const char *const phases[] = { "wait", "counter", "both" };
    note("control phase=%s", phases[VV_PROBE_LOCK_PHASE]);
#if VV_PROBE_LOCK_PHASE == 2
    uintptr_t key_address = 0;
    if (module_get_offset(KERNEL_PID, wrapper.modid, 1, 0, &key_address) < 0)
        goto finished;
#endif
#ifdef VV_PROBE_LOCK_REENTRY
    /* repeats is an opaque token in this control, never a decoder pass count. */
    unsigned token = image.repeats;
    if (token != lock_control.token) {
        if (lock_control.waiting || token != lock_control.token + 1)
            goto finished;
        memset(&lock_control, 0, sizeof(lock_control));
        lock_control.token = token;
    }
    ++lock_control.entries;
    note("control entry token=%u entries=%u waiting=%d complete=%d",
         token, lock_control.entries, lock_control.waiting, lock_control.complete);
    if (lock_control.complete) {
        result = lock_control.result;
        note("control cached token=%u result=%08x", token, result);
        goto finished;
    }
#if VV_PROBE_LOCK_PHASE == 2
    void *storage = ksceKernelGetProcessLocalStorageAddr(*(int *) key_address);
    if (lock_control.waiting) {
        note("control resume token=%u; media window not repeated", token);
        goto acquire_control_mutex;
    }
#endif
#if VV_PROBE_LOCK_PHASE == 0 && defined(VV_PROBE_PROPAGATE_SUSPEND)
    if (lock_control.waiting) {
        note("control resume token=%u; cancelled wait not repeated", token);
        goto complete_control;
    }
#endif
#endif
#if VV_PROBE_LOCK_PHASE >= 1
    result = lock_suspend();
    note("control media lock=%08x", result);
    if (result < 0)
        goto finished;
#if VV_PROBE_LOCK_PHASE == 2 && !defined(VV_PROBE_LOCK_REENTRY)
    void *storage = ksceKernelGetProcessLocalStorageAddr(*(int *) key_address);
#endif
#if VV_PROBE_LOCK_PHASE == 2
    note("control PLS=%08x key=%d; no MeP or firmware reset", (unsigned) storage, *(int *) key_address);
#endif
#endif
    note_lifecycle("control waiting");
    flush_notes();
    int delayed = 0;
#ifndef VV_PROBE_USER_WAIT
    SceInt64 deadline = ksceKernelGetSystemTimeWide() + 30000000;
    while (ksceKernelGetSystemTimeWide() < deadline) {
        delayed = ksceKernelDelayThread(100000);
        if (delayed < 0)
            break;
    }
#endif
    note("control delay=%08x", delayed);
#if VV_PROBE_LOCK_PHASE == 0 && defined(VV_PROBE_PROPAGATE_SUSPEND)
    if ((unsigned) delayed == 0x8002802d) {
        // Keep the cancellation result for the syscall dispatcher. Complete
        // the token on reentry so an interrupted wait is never run twice.
        lock_control.waiting = 1;
        result = delayed;
        note("control deferred token=%u; propagating wait cancellation", token);
        goto finished;
    }
    if (delayed < 0) {
        result = delayed;
        goto finished;
    }
#endif
#if VV_PROBE_LOCK_PHASE >= 1
    note_lifecycle("control before unlock");
    int unlocked = unlock_suspend();
    note("control media unlock=%08x", unlocked);
    if (unlocked < 0)
        retain_until_reboot("control media unlock", unlocked);
#endif
#if VV_PROBE_LOCK_PHASE == 2
#ifdef VV_PROBE_LOCK_REENTRY
    lock_control.waiting = 1;
acquire_control_mutex:
#endif
    if (!storage) {
        result = -1;
        goto finished;
    }
    note_lifecycle("control before fast mutex");
    int acquired = ksceKernelLockFastMutex(storage);
    note("control fast mutex=%08x", acquired);
    note_lifecycle("control after fast mutex");
    if (acquired >= 0) {
        int released = ksceKernelUnlockFastMutex(storage);
        note("control fast mutex unlock=%08x", released);
        if (released < 0)
            retain_until_reboot("control fast mutex unlock", released);
    } else if ((unsigned) acquired != 0x8002802d) {
        result = acquired;
        goto finished;
    }
#ifdef VV_PROBE_LOCK_REENTRY
    if ((unsigned) acquired == 0x8002802d) {
        note("control deferred token=%u; return through syscall boundary", token);
#ifdef VV_PROBE_PROPAGATE_SUSPEND
        result = acquired;
#else
        /* Keep the original control's return value. The user checks a separate
         * completion word, so syscall replay and explicit retry are distinct. */
        result = 0;
#endif
        goto finished;
    }
#endif
#endif
#ifdef VV_PROBE_LOCK_REENTRY
#if VV_PROBE_LOCK_PHASE == 0 && defined(VV_PROBE_PROPAGATE_SUSPEND)
complete_control:
#endif
    result = ksceKernelCopyToUser((char *) image.image + 0x3fff0, &token, sizeof(token));
    if (result < 0)
        goto finished;
    lock_control.waiting = 0;
    lock_control.complete = 1;
    lock_control.result = 0;
#ifdef VV_PROBE_RETURN_WATCH
    if (token == 2)
        __atomic_store_n(&return_watch_stop, 1, __ATOMIC_RELEASE);
#endif
    note("control complete token=%u entries=%u", token, lock_control.entries);
#endif
    note("LOCK CONTROL PASSED; no custom MeP code, firmware patch or reset");
    result = 0;
    goto finished;
#endif
    if (ksceKernelVAtoPA(firmware, &physical) < 0 || physical != 0x40800000)
        goto finished;
    /* Public RPC data and the optional private workspace use these helpers. */
    if (memcmp(firmware + 0x5fc14, "\x1a\xc3\x04\x00\x1a\x02\x00\x5c", 8) ||
        memcmp(firmware + 0x5fc22, "\xd0\x6f\x1a\x70\x0a\x4d\x06\x48", 8) ||
        memcmp(firmware + 0x5fc52, "\xd0\x6f\x1a\x70\x0a\x4d\x06\x48", 8) ||
        memcmp(firmware + 0x5fc82, "\xd0\x6f\x1a\x70\x0a\x4d\x06\x48", 8) ||
        memcmp(firmware + 0x5fcbc, "\xd0\x6f\x1a\x70\x0a\x4d\x06\x48", 8))
        goto finished;
#ifdef VV_PROBE_RESET_ONLY
    result = reset();
    if (result < 0)
        retain_until_reboot("reset lifecycle control", result);
    note("RESET PROBE PASSED; no custom MeP code or firmware patch");
    goto finished;
#endif
    saved_thunk = *(uint32_t *) (firmware + 0xeadf0);
    memcpy(saved_code, firmware + 0xeae70, sizeof(saved_code));
    if (saved_thunk != 0)
        goto finished;
    for (unsigned i = 0; i < sizeof(saved_code); ++i) {
        if (saved_code[i] != 0)
            goto finished;
    }

    mapping = ksceKernelUserMap("VnzProbeImage", 3, image.image, image.size,
                                &kernel_page, &kernel_size, &kernel_offset);
    note("user map=%08x", mapping);
    if (mapping < 0)
        goto finished;
    void *kernel_image = (unsigned char *) kernel_page + kernel_offset;
    /* The decoder writes its arena and PCM across the shared allocation.
     * Use the runner's writable mapping protocol and publish all input first. */
    if (image.decoder) {
        reference_mode = SCE_KERNEL_MEMORY_REF_PERM_KERN_W;
        ksceKernelDcacheCleanRange(kernel_image, image.size);
    }
    result = map_memory(&mep_base, image.image, image.size,
                        reference_mode, image.decoder ? 2 : 1, 1);
    note("mep map=%08x address=%08x", result, (unsigned) mep_base);
    if (result < 0)
        goto finished;
    memory_locked = 1;
    if ((unsigned) mep_base != 0x20000000)
        goto finished;

    uint32_t *comm = (void *) ((unsigned char *) kernel_page + kernel_offset + 256);
    comm[0] = (unsigned) mep_base;
    comm[1] = image.entry;
    comm[2] = image.size;
    comm[3] = 0;
    comm[4] = 0;
    comm[5] = image.decoder ? image.fixture_bytes : 2;
    comm[6] = image.decoder ? 0 : 7;
    comm[10] = image.repeats;
    comm[11] = 0;
    comm[12] = 0;
    ksceKernelDcacheCleanRange(comm, 512);

    /* The public VVNZRunner thunk calls base+entry with the RPC arguments. */
    const unsigned char loader[24] = {
        0xc0, 0x6f, 0x1a, 0x7b, 0x4e, 0xc9, 0x04, 0x00,
        0x4e, 0x00, 0x06, 0x4b, 0x00, 0x99, 0x0f, 0x10,
        0x07, 0x4b, 0x40, 0x6f, 0xbe, 0x10, 0x00, 0x00
    };
    memcpy(firmware + 0xeae70, loader, sizeof(loader));
    *(uint32_t *) (firmware + 0xeadf0) = 0x8eae70;
    ksceKernelDcacheCleanRange(firmware + 0xead00, 0x200);
    patched = 1;
    result = reset();
    note("reset=%08x", result);
    if (result < 0)
        retain_until_reboot("install reset", result);
    result = lock_suspend();
    note("lock=%08x", result);
    if (result < 0)
        goto finished;
    locked = 1;
    void *call[4] = {resource(0), (void *) 0x2000010c,
                     (void *) 32, (void *) 0x20000100};
#ifdef VV_PROBE_TRACE
    if (image.decoder) {
        uintptr_t scratch_physical = 0;
        if (ksceKernelVAtoPA((void *) trace_word, &scratch_physical) < 0 ||
            scratch_physical != 0x1f841404)
            goto finished;
        saved_progress = *trace_word;
        trace_saved = 1;
        *trace_word = 0;
        trace_stop = 0;
        monitor = ksceKernelCreateThread("VnzTrace", trace_monitor, 0x10000100,
                                         0x4000, 0, 0, NULL);
        if (monitor < 0)
            goto finished;
        result = ksceKernelStartThread(monitor, 0, NULL);
        if (result < 0) {
            ksceKernelDeleteThread(monitor);
            monitor = -1;
            goto finished;
        }
    }
#endif
    note("executing entry=%08x resource=%08x", image.entry, (unsigned) call[0]);
    flush_notes();
    SceInt64 started = ksceKernelGetSystemTimeWide();
#if defined(VV_PROBE_JOB_SERVICE) || defined(VV_PROBE_MAILBOX)
    JobTransport job_transport = {(unsigned char *) kernel_image, comm, call, 0, 0, 0, 0, 0};
#ifdef VV_PROBE_MAILBOX
    result = mailbox_service(&job_transport);
#else
    VnzProbeTransport transport = {
        &job_transport, job_transport.image + 0x200000,
        (void *) (job_transport.image + 0x300000), job_request
    };
    VnzProbeSummary summary;
    result = vnz_probe_job_control(&transport, job_transport.image + 0x210000,
                                   image.fixture_bytes, job_transport.image + 0x310000,
                                   0xf0000, &summary);
    unsigned arena_peak = comm[10];
    comm[3] = result ? 0 : 0x56565031;
    comm[4] = result;
    comm[5] = image.fixture_bytes;
    comm[6] = summary.frames;
    comm[7] = summary.channels;
    comm[8] = arena_peak;
    comm[9] = summary.hash;
    comm[10] = 1;
    comm[11] = job_transport.original_sp;
    comm[12] = job_transport.stack_peak;
    ksceKernelDcacheCleanRange(comm, 512);
    ksceKernelDcacheCleanRange(job_transport.image + 0x310000, 0xf0000);
    note("job service calls=%u decode_jobs=%u rpc_total_us=%u rpc_max_us=%u",
         job_transport.calls, summary.jobs, job_transport.total_us, job_transport.maximum_us);
#endif
#else
    result = rpc(8, call, NULL, NULL);
#endif
    SceInt64 elapsed = ksceKernelGetSystemTimeWide() - started;
#ifdef VV_PROBE_TRACE
    if (monitor >= 0) {
        trace_stop = 1;
        int joined = ksceKernelWaitThreadEnd(monitor, NULL, NULL);
        note("monitor join=%08x", joined);
        if (joined < 0)
            retain_until_reboot("monitor join", joined);
        int deleted = ksceKernelDeleteThread(monitor);
        note("monitor delete=%08x", deleted);
        if (deleted < 0)
            retain_until_reboot("monitor delete", deleted);
        monitor = -1;
        note("mep final progress=%08x", *trace_word);
#ifdef VV_PROBE_PROFILE
        for (unsigned stage = 0; stage < 256; ++stage) {
            if (stage_samples[stage])
                note("profile stage=%02x samples=%u", stage, stage_samples[stage]);
        }
#endif
    }
#endif
    if (image.decoder)
        ksceKernelDcacheInvalidateRange(kernel_image, image.size);
    else
        ksceKernelDcacheInvalidateRange(comm, 512);
    note("exec=%08x words=%08x/%08x/%08x/%08x", result,
         comm[3], comm[4], comm[5], comm[6]);
    note("rpc_us=%u", (unsigned) elapsed);
    note("ivc2=%08x/%08x/%08x/%08x", comm[5], comm[6], comm[7], comm[8]);
    if (comm[11] && (comm[12] < 16 || comm[12] >= 0x10000)) {
        note("STACK CHECK FAILED: original_sp=%08x peak=%u", comm[11], comm[12]);
        result = -1;
    }
    if (!image.decoder && result >= 0 && comm[3] == 0x565a4e31 && comm[4] == 0xaabbcce4)
        note("SMOKE PASSED");
    if (image.decoder && result >= 0 && comm[3] == 0x56565031) {
        note("decoder original_sp=%08x owned_stack_peak=%u", comm[11], comm[12]);
        note("DECODE PASSED frames=%u channels=%u arena_peak=%u pcm_fnv=%08x repeats=%u",
             comm[6], comm[7], comm[8], comm[9], comm[10]);
    }

finished:
#ifdef VV_PROBE_TRACE
    if (trace_saved)
        *trace_word = saved_progress;
#endif
    if (clock_changed) {
        *execution_clock = saved_clock;
        note("execution clock restored=%d value=%d", *execution_clock == saved_clock, saved_clock);
    }
    if (locked) {
        note_lifecycle("before unlock");
        int unlocked = unlock_suspend();
        note("unlock=%08x", unlocked);
        note_lifecycle("after unlock");
        if (unlocked < 0)
            retain_until_reboot("process unlock", unlocked);
    }
    if (patched) {
        memcpy(firmware + 0xeae70, saved_code, sizeof(saved_code));
        *(uint32_t *) (firmware + 0xeadf0) = saved_thunk;
        ksceKernelDcacheCleanRange(firmware + 0xead00, 0x200);
        int restored = reset();
        note("restore reset=%08x", restored);
        if (restored < 0)
            retain_until_reboot("restore reset", restored);
        note("patch restored=%d", !memcmp(firmware + 0xeae70, saved_code, 24) &&
             *(uint32_t *) (firmware + 0xeadf0) == saved_thunk);
    }
    if (memory_locked) {
        int released = ksceKernelUnlockRangeWithMode(reference_mode, image.image, image.size);
        note("release=%08x", released);
        if (released < 0)
            retain_until_reboot("range release", released);
    }
    if (mapping >= 0) {
        int unmapped = ksceKernelUserUnmap(mapping);
        note("unmap=%08x", unmapped);
        if (unmapped < 0)
            retain_until_reboot("user unmap", unmapped);
    }
    note("BRIDGE FINISHED result=%08x", result);
    ksceIoClose(log_fd);
    return result;
}

#ifdef VV_PROBE_SYSCALL
#ifdef VV_PROBE_LOCK_REENTRY
static void trace_session_return(const char *phase, int result)
{
    char message[160];
    int length = snprintf(message, sizeof(message),
                          "session phase=%s result=%08x thread=%08x time_us=%llu\n",
                          phase, result, ksceKernelGetThreadId(),
                          (unsigned long long) ksceKernelGetSystemTimeWide());
    SceUID file = ksceIoOpen("ux0:data/Celeste/venezia-probe/smoke.log",
                            SCE_O_WRONLY | SCE_O_APPEND, 0666);
    if (file >= 0) {
        if (length > 0 && (unsigned) length < sizeof(message))
            ksceIoWrite(file, message, length);
        ksceIoClose(file);
    }
}
#endif

int vnzProbeRunSession(const VnzProbeImage *user_image)
{
#ifndef VV_PROBE_PRESERVE_CALL_CONTEXT
    unsigned state;
    ENTER_SYSCALL(state);
#endif
#ifdef VV_PROBE_RETURN_WATCH
    __atomic_store_n(&watched_thread, ksceKernelGetThreadId(), __ATOMIC_RELEASE);
#endif
    int result = -1;
    int gated = -1;
    if (ksceKernelGetProcessId() == owner_pid && session_gate >= 0)
        gated = ksceKernelPollSema(session_gate, 1);
#ifdef VV_PROBE_LOCK_REENTRY
    trace_session_return("gate", gated);
#endif
    if (gated == 0) {
        VnzProbeImage image;
        result = ksceKernelCopyFromUser(&image, user_image, sizeof(image));
        if (result == 0)
            result = run_session(sizeof(image), &image);
#ifdef VV_PROBE_LOCK_REENTRY
        trace_session_return("body returned", result);
        int signalled = ksceKernelSignalSema(session_gate, 1);
        trace_session_return("gate released", signalled);
#else
        ksceKernelSignalSema(session_gate, 1);
#endif
    }
#ifndef VV_PROBE_PRESERVE_CALL_CONTEXT
    EXIT_SYSCALL(state);
#endif
    return result;
}
#endif

int module_start(SceSize size, const void *arguments)
{
#ifdef VV_PROBE_SYSCALL
    (void) size;
    (void) arguments;
    owner_pid = ksceKernelGetProcessId();
    session_gate = ksceKernelCreateSema("VnzSession", 0, 1, 1, NULL);
    log_fd = ksceIoOpen("ux0:data/Celeste/venezia-probe/smoke.log",
                       SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd >= 0) {
        note("MODULE READY owner=%08x gate=%08x; no MeP access", owner_pid, session_gate);
#ifdef VV_PROBE_PRESERVE_CALL_CONTEXT
#if VV_PROBE_LOCK_PHASE == 0
        note("CONTROL CONTEXT preserved; wait-only, no media access");
#else
        note("CONTROL CONTEXT preserved; media-lock control, no reset");
#endif
#endif
#ifdef VV_PROBE_PROPAGATE_SUSPEND
        note("CONTROL CANCELLATION propagated");
#endif
#ifdef VV_PROBE_USER_WAIT
        note("CONTROL WAIT in user space; no blocking kernel wait");
#endif
        ksceIoClose(log_fd);
    }
#ifdef VV_PROBE_RETURN_WATCH
    return_watcher = ksceKernelCreateThread("VnzReturnWatch", observe_return,
                                            0x10000100, 0x4000, 0, 0, NULL);
    if (return_watcher < 0)
        return SCE_KERNEL_START_FAILED;
    if (ksceKernelStartThread(return_watcher, 0, NULL) < 0) {
        ksceKernelDeleteThread(return_watcher);
        return_watcher = -1;
        return SCE_KERNEL_START_FAILED;
    }
#endif
    return session_gate < 0 ? SCE_KERNEL_START_FAILED : SCE_KERNEL_START_SUCCESS;
#else
    run_session(size, arguments);
    return SCE_KERNEL_START_SUCCESS;
#endif
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
#ifdef VV_PROBE_SYSCALL
    /* An unresolved caller still owns mappings and executable module code. */
#ifdef VV_PROBE_RETURN_WATCH
    if (return_watcher >= 0) {
        if (!__atomic_load_n(&return_watch_done, __ATOMIC_ACQUIRE))
            return SCE_KERNEL_STOP_CANCEL;
        if (ksceKernelWaitThreadEnd(return_watcher, NULL, NULL) < 0 ||
            ksceKernelDeleteThread(return_watcher) < 0)
            return SCE_KERNEL_STOP_CANCEL;
        return_watcher = -1;
    }
#endif
    if (session_gate >= 0) {
        if (ksceKernelPollSema(session_gate, 1) < 0)
            return SCE_KERNEL_STOP_CANCEL;
        if (ksceKernelDeleteSema(session_gate) < 0)
            return SCE_KERNEL_STOP_CANCEL;
        session_gate = -1;
    }
    owner_pid = -1;
#endif
    return SCE_KERNEL_STOP_SUCCESS;
}
