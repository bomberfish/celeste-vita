/* One resident kernel thread owns the engine. Syscalls only copy bounded
 * buffers and update queue state; no media operation runs on an app thread. */
#include "worker.h"
#include "worker_api.h"
#include "worker_queue.h"
#include <psp2kern/kernel/cpu.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/proc_event.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdarg.h>

static SceUID gate = -1, wake = -1, thread = -1, handler = -1;
static VnzWorkerQueue queue;
static uint32_t owner, watched_owner, exit_ready, exit_kind;
static uint64_t nonce, exit_us;
static unsigned completed, reclaimed;
static int quiescent = 1, active, stopping, fatal;
static unsigned closing, callers;
static const void *decoder_image;
static size_t decoder_bytes;
static vv_vita_engine_log logger;
static unsigned char candidate[VV_JOB_INPUT_LIMIT] __attribute__((aligned(16)));
static unsigned char input[VV_JOB_INPUT_LIMIT] __attribute__((aligned(16)));
static unsigned char output[VV_JOB_OUTPUT_LIMIT] __attribute__((aligned(16)));
static uint32_t input_bytes, output_bytes;
static int engine_result;
static vv_job_reply codec_reply;

static void note(const char *format, ...)
{
    if (!logger)
        return;
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    int count = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (count > 0 && (unsigned) count < sizeof(line))
        logger(line);
}

static int record_exit(SceUID pid, unsigned kind)
{
    uint32_t expected = (uint32_t) pid;
    if (expected && expected != UINT32_MAX &&
        __atomic_compare_exchange_n(&watched_owner, &expected, UINT32_MAX,
                                    0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        // Invalidate immediately. Publishing the timestamp happens before the
        // wake; neither this callback nor its caller waits for the decoder.
        exit_us = ksceKernelGetSystemTimeWide();
        exit_kind = kind;
        __atomic_store_n(&exit_ready, 1, __ATOMIC_RELEASE);
        ksceKernelSetEventFlag(wake, 1);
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

static const SceProcEventHandler callbacks = {
    .size = sizeof(callbacks), .exit = on_exit, .kill = on_kill
};

static int owner_matches(uint32_t pid, uint64_t generation)
{
    return queue.phase != VNZ_WORK_UNBOUND && !queue.owner_lost &&
           queue.generation == generation && owner == pid &&
           __atomic_load_n(&watched_owner, __ATOMIC_ACQUIRE) == pid;
}

static void observe_exit(void)
{
    if (__atomic_load_n(&exit_ready, __ATOMIC_ACQUIRE) && !queue.owner_lost &&
        queue.phase != VNZ_WORK_UNBOUND) {
        vnz_work_owner_exit(&queue);
    }
}

static int attach(const vv_vita_worker_request *request, uint32_t pid)
{
    if (!request->nonce || !pid || pid == UINT32_MAX)
        return VV_VITA_INVALID;
    if (request->observed_generation != UINT64_MAX &&
        queue.generation == request->observed_generation + 1 &&
        owner == pid && nonce == request->nonce) {
        return owner_matches(pid, queue.generation) ? VV_VITA_CACHED : VV_VITA_STALE;
    }
    if (queue.phase != VNZ_WORK_UNBOUND || !quiescent || active)
        return VV_VITA_BUSY;
    if (request->observed_generation != queue.generation)
        return VV_VITA_STALE;
    if (queue.generation == UINT64_MAX)
        return VV_VITA_EXHAUSTED;
    int result = vnz_work_bind(&queue, queue.generation + 1, quiescent);
    if (result)
        return result;
    owner = pid;
    nonce = request->nonce;
    input_bytes = output_bytes = 0;
    engine_result = 0;
    memset(&codec_reply, 0, sizeof(codec_reply));
    __atomic_store_n(&exit_ready, 0, __ATOMIC_RELEASE);
    __atomic_store_n(&watched_owner, pid, __ATOMIC_RELEASE);
    return VV_VITA_OK;
}

static int detach(const vv_vita_worker_request *request, uint32_t pid)
{
    if (owner != pid || request->generation != queue.generation)
        return VV_VITA_STALE;
    if (queue.phase == VNZ_WORK_UNBOUND)
        return queue.owner_lost ? VV_VITA_STALE : VV_VITA_CACHED;
    if (!owner_matches(pid, request->generation))
        return VV_VITA_STALE;
    if (!quiescent || active || queue.phase == VNZ_WORK_QUEUED || queue.phase == VNZ_WORK_RUNNING)
        return VV_VITA_BUSY;
    uint32_t expected = pid;
    if (!__atomic_compare_exchange_n(&watched_owner, &expected, 0,
                                     0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        return VV_VITA_STALE;
    return vnz_work_release(&queue, quiescent);
}

static int submit(const vv_vita_worker_request *request, uint32_t pid)
{
    if (request->operation < VV_VITA_OPEN || request->operation > VV_VITA_CLOSE ||
        (request->operation == VV_VITA_JOB ?
         request->input_bytes < sizeof(vv_job_request) || request->input_bytes > sizeof(input) :
         request->input_bytes != 0))
        return VV_VITA_INVALID;
    if (request->input_bytes) {
        int copied = ksceKernelCopyFromUser(candidate,
            (const void *) (uintptr_t) request->input_address, request->input_bytes);
        if (copied < 0)
            return copied;
    }
    if (!owner_matches(pid, request->generation))
        return VV_VITA_STALE;
    int equal = input_bytes == request->input_bytes &&
                !memcmp(input, candidate, input_bytes);
    int result = vnz_work_submit(&queue, request->generation, request->sequence,
                                 request->operation, equal);
    if (result == VV_VITA_OK) {
        input_bytes = request->input_bytes;
        memcpy(input, candidate, input_bytes);
        output_bytes = 0;
        memset(&codec_reply, 0, sizeof(codec_reply));
        engine_result = 0;
        if (ksceKernelSetEventFlag(wake, 1) < 0) {
            fatal = 1;
            return VV_VITA_RECOVERY;
        }
    }
    return result;
}

static int call_locked(const vv_vita_worker_request *user_request, vv_vita_worker_reply *user_reply)
{
    if (gate < 0 || ksceKernelPollSema(gate, 1))
        return VV_VITA_BUSY;
    vv_vita_worker_request request;
    int result = ksceKernelCopyFromUser(&request, user_request, sizeof(request));
    if (result < 0)
        goto finished;
    if (request.magic != VV_VITA_WORKER_MAGIC || request.version != VV_VITA_WORKER_VERSION ||
        !request.call_id || request.command < VV_VITA_QUERY || request.command > VV_VITA_DETACH) {
        result = VV_VITA_INVALID;
        goto finished;
    }
    observe_exit();
    uint32_t pid = (uint32_t) ksceKernelGetProcessId();
    int status = VV_VITA_OK;
    if (fatal || stopping) {
        status = VV_VITA_RECOVERY;
    } else if (request.command == VV_VITA_ATTACH) {
        status = attach(&request, pid);
    } else if (request.command == VV_VITA_DETACH) {
        status = detach(&request, pid);
    } else if (request.command != VV_VITA_QUERY) {
        if (!owner_matches(pid, request.generation)) {
            status = VV_VITA_STALE;
        } else if (request.command == VV_VITA_SUBMIT) {
            status = submit(&request, pid);
        } else {
            status = vnz_work_poll(&queue, request.generation, request.sequence);
        }
    }
    vv_vita_worker_reply reply = {
        .magic = VV_VITA_WORKER_MAGIC, .status = status,
        .phase = queue.phase, .owner = owner, .generation = queue.generation,
        .sequence = queue.sequence, .operation = queue.operation,
        .quiescent = quiescent && !active, .completed = completed, .reclaimed = reclaimed,
        .call_id = request.call_id
    };
    if (status < VV_VITA_EXHAUSTED) {
        result = status;
        goto finished;
    }
    if (request.command == VV_VITA_POLL && status == VV_VITA_CACHED) {
        reply.result = engine_result;
        reply.codec = codec_reply;
        reply.pcm_bytes = output_bytes;
        if (request.output_capacity < output_bytes) {
            reply.status = VV_VITA_INVALID;
        } else if (output_bytes) {
            result = ksceKernelCopyToUser((void *) (uintptr_t) request.output_address,
                                          output, output_bytes);
            if (result < 0)
                goto finished;
        }
    }
    result = ksceKernelCopyToUser(user_reply, &reply, sizeof(reply));
finished:
    if (ksceKernelSignalSema(gate, 1) < 0)
        return VV_VITA_RECOVERY;
    return result;
}

int vvVitaWorkerV1(const vv_vita_worker_request *request, vv_vita_worker_reply *reply)
{
    unsigned state;
    ENTER_SYSCALL(state);
    int result = VV_VITA_BUSY;
    if (!__atomic_load_n(&closing, __ATOMIC_ACQUIRE)) {
        __atomic_fetch_add(&callers, 1, __ATOMIC_ACQ_REL);
        // Stop can begin between the first check and reference acquisition.
        result = __atomic_load_n(&closing, __ATOMIC_ACQUIRE) ?
                 VV_VITA_BUSY : call_locked(request, reply);
        __atomic_fetch_sub(&callers, 1, __ATOMIC_RELEASE);
    }
    EXIT_SYSCALL(state);
    if (result == VV_VITA_BUSY)
        return VV_VITA_CALL_BUSY;
    if (result == VV_VITA_INVALID)
        return VV_VITA_CALL_INVALID;
    if (result == VV_VITA_RECOVERY)
        return VV_VITA_CALL_RECOVERY;
    return result;
}

static int run(SceSize size, void *arguments)
{
    (void) size;
    (void) arguments;
    note("WORKER START process=%08x thread=%08x", ksceKernelGetProcessId(), ksceKernelGetThreadId());
    if (ksceKernelGetProcessId() != KERNEL_PID)
        goto failed;
    for (;;) {
        if (ksceKernelWaitEventFlag(wake, 1, SCE_EVENT_WAITCLEAR, NULL, NULL) < 0 ||
            ksceKernelWaitSema(gate, 1, NULL) < 0)
            goto failed;
        observe_exit();
        if (stopping) {
            ksceKernelSignalSema(gate, 1);
            note("WORKER STOPPED quiescent=1 completed=%u reclaimed=%u", completed, reclaimed);
            return 0;
        }
        if (fatal) {
            ksceKernelSignalSema(gate, 1);
            goto failed;
        }
        if (queue.owner_lost && queue.phase != VNZ_WORK_UNBOUND) {
            active = 1;
            note("WORKER OWNER LOST generation=%llu owner=%08x kind=%u exit_us=%llu phase=%u",
                 (unsigned long long) queue.generation, owner, exit_kind,
                 (unsigned long long) exit_us, queue.phase);
            ksceKernelSignalSema(gate, 1);
            int closed = vv_vita_engine_close();
            if (ksceKernelWaitSema(gate, 1, NULL) < 0)
                goto failed;
            quiescent = vv_vita_engine_quiescent();
            active = 0;
            if (closed || !quiescent || vnz_work_release(&queue, quiescent)) {
                fatal = 1;
            } else {
                ++reclaimed;
                __atomic_store_n(&watched_owner, 0, __ATOMIC_RELEASE);
                __atomic_store_n(&exit_ready, 0, __ATOMIC_RELEASE);
                note("WORKER RECLAIMED generation=%llu quiescent=1 completed=%u reclaimed=%u",
                     (unsigned long long) queue.generation, completed, reclaimed);
            }
            int failed = fatal;
            ksceKernelSignalSema(gate, 1);
            if (failed)
                goto failed;
            continue;
        }
        if (__atomic_load_n(&watched_owner, __ATOMIC_ACQUIRE) != owner) {
            // The exit callback may still be publishing its timestamp.
            ksceKernelSignalSema(gate, 1);
            continue;
        }
        if (vnz_work_take(&queue)) {
            ksceKernelSignalSema(gate, 1);
            continue;
        }
        uint64_t generation = queue.generation;
        uint32_t sequence = queue.sequence, operation = queue.operation;
        active = 1;
        ksceKernelSignalSema(gate, 1);

        int transport;
        vv_job_reply reply = {0};
        const int16_t *pcm = NULL;
        size_t bytes = 0;
        if (operation == VV_VITA_OPEN)
            transport = vv_vita_engine_open(decoder_image, decoder_bytes, logger);
        else if (operation == VV_VITA_CLOSE)
            transport = vv_vita_engine_close();
        else
            transport = vv_vita_engine_job(input, input_bytes, &reply, &pcm, &bytes);
        int idle = vv_vita_engine_quiescent();
        if (bytes > sizeof(output) || (bytes && !pcm))
            transport = VV_VITA_ENGINE_RECOVERY;
        if (ksceKernelWaitSema(gate, 1, NULL) < 0)
            goto failed;
        observe_exit();
        active = 0;
        quiescent = idle;
        engine_result = transport;
        codec_reply = reply;
        if (transport != VV_VITA_ENGINE_RECOVERY && !queue.owner_lost) {
            if (bytes)
                memcpy(output, pcm, bytes);
            output_bytes = (uint32_t) bytes;
        }
        ++completed;
        if (vnz_work_finish(&queue, generation, sequence,
                            transport != VV_VITA_ENGINE_RECOVERY))
            fatal = 1;
        int lost = queue.owner_lost;
        int failed = fatal;
        ksceKernelSignalSema(gate, 1);
        if (failed)
            goto failed;
        if (lost && ksceKernelSetEventFlag(wake, 1) < 0)
            goto failed;
    }

failed:
    // An ambiguous transport/teardown failure retains the module and arena.
    if (gate >= 0 && ksceKernelWaitSema(gate, 1, NULL) >= 0) {
        fatal = 1;
        ksceKernelSignalSema(gate, 1);
    }
    note("WORKER RECOVERY REQUIRED");
    for (;;)
        ksceKernelDelayThread(1000000);
}

int vv_vita_worker_start(const void *image, size_t bytes, vv_vita_engine_log log)
{
    if (!image || bytes < 52 || gate >= 0)
        return -1;
    decoder_image = image;
    decoder_bytes = bytes;
    logger = log;
    gate = ksceKernelCreateSema("VvWorkerGate", 0, 1, 1, NULL);
    wake = ksceKernelCreateEventFlag("VvWorkerWake", 0, 0, NULL);
    if (gate < 0 || wake < 0)
        goto failed;
    handler = ksceKernelRegisterProcEventHandler("VvWorkerOwner", &callbacks, 0);
    if (handler < 0)
        goto failed;
    thread = ksceKernelCreateThread("VvWorker", run, 0x10000100, 0x10000, 0, 0, NULL);
    if (thread < 0 || ksceKernelStartThread(thread, 0, NULL) < 0)
        goto failed;
    return 0;

failed:
    // Keep the module resident if a registered callback or thread could still
    // reference its code, even though no decoder resources exist yet.
    fatal = 1;
    __atomic_store_n(&closing, 1, __ATOMIC_RELEASE);
    if (handler >= 0 && ksceKernelUnregisterProcEventHandler(handler) < 0)
        return 1;
    if (thread >= 0 && ksceKernelDeleteThread(thread) < 0)
        return 1;
    if (wake >= 0 && ksceKernelDeleteEventFlag(wake) < 0)
        return 1;
    if (gate >= 0 && ksceKernelDeleteSema(gate) < 0)
        return 1;
    thread = handler = wake = gate = -1;
    return -1;
}

int vv_vita_worker_stop(void)
{
    if (gate < 0 || ksceKernelPollSema(gate, 1))
        return -1;
    if (fatal || queue.phase != VNZ_WORK_UNBOUND || !quiescent || active || stopping) {
        ksceKernelSignalSema(gate, 1);
        return -1;
    }
    stopping = 1;
    __atomic_store_n(&closing, 1, __ATOMIC_RELEASE);
    ksceKernelSignalSema(gate, 1);
    while (__atomic_load_n(&callers, __ATOMIC_ACQUIRE)) {
        if (ksceKernelDelayThread(1000) < 0)
            return -1;
    }
    if (ksceKernelSetEventFlag(wake, 1) < 0 ||
        ksceKernelWaitThreadEnd(thread, NULL, NULL) < 0 ||
        ksceKernelUnregisterProcEventHandler(handler) < 0 ||
        ksceKernelDeleteThread(thread) < 0 ||
        ksceKernelDeleteEventFlag(wake) < 0 || ksceKernelDeleteSema(gate) < 0)
        return -1;
    thread = handler = wake = gate = -1;
    return 0;
}
