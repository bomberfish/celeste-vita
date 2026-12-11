/* Real user-process client for the resident worker. Fixture files stay private
 * to the probe; only bounded packet requests cross the syscall boundary. */
#include "worker_api.h"
#ifdef VV_WORKER_AUTOLOAD
#include "modules.h"
#endif
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

static FILE *log_file;
static vv_vita_worker_call worker_call;
static vv_vita_worker_request request = {
    .magic = VV_VITA_WORKER_MAGIC, .version = VV_VITA_WORKER_VERSION
};
static vv_vita_worker_reply reply;
static unsigned char job[VV_JOB_INPUT_LIMIT];
static unsigned char pcm[VV_JOB_OUTPUT_LIMIT], saved_pcm[VV_JOB_OUTPUT_LIMIT];
static unsigned submitted, initial_completed;
static unsigned undelivered, next_call_id;
static SceUInt64 maximum_call_us;
#ifdef VV_WORKER_EXIT_RUNNING
static int exit_while_running;
#endif

static int exchange(void)
{
    if (next_call_id == UINT32_MAX)
        return -1;
    request.call_id = ++next_call_id;
    for (unsigned retry = 0; retry < 5000; ++retry) {
        reply.magic = 0;
        SceUInt64 start = sceKernelGetSystemTimeWide();
        int result = worker_call(&request, &reply);
        SceUInt64 elapsed = sceKernelGetSystemTimeWide() - start;
        if (elapsed > maximum_call_us)
            maximum_call_us = elapsed;
        if (result == VV_VITA_CALL_BUSY || (!result &&
            (reply.magic != VV_VITA_WORKER_MAGIC || reply.call_id != request.call_id))) {
            if (!result)
                ++undelivered;
            sceKernelDelayThread(1000);
            continue;
        }
        if (result)
            fprintf(log_file, "worker syscall error=%08x command=%u sequence=%u call_id=%u echo=%u magic=%08x\n",
                    result, request.command, request.sequence, request.call_id, reply.call_id, reply.magic);
        return result || reply.magic != VV_VITA_WORKER_MAGIC ? -1 : 0;
    }
    return -1;
}

static int expect(int status)
{
    if (exchange() || reply.status != status) {
        fprintf(log_file, "worker unexpected command=%u sequence=%u status=%d expected=%d call_id=%u echo=%u\n",
                request.command, request.sequence, reply.status, status, request.call_id, reply.call_id);
        return -1;
    }
    return 0;
}

static int wait_result(void)
{
    request.command = VV_VITA_POLL;
    for (unsigned retry = 0; retry < 10000; ++retry) {
        if (exchange())
            return -1;
        if (reply.status == VV_VITA_CACHED) {
            if (reply.result || reply.sequence != request.sequence ||
                reply.generation != request.generation ||
                reply.completed != initial_completed + submitted)
                return -1;
            return 0;
        }
        if (reply.status != VV_VITA_PENDING)
            return -1;
#ifdef VV_WORKER_EXIT_RUNNING
        if (exit_while_running && reply.phase == VV_VITA_RUNNING) {
            /* The kernel owns the request. Avoid FTP/log latency at the exit
             * boundary; the host verifies overlap from kernel timestamps. */
            sceKernelDelayThread(1000);
            sceKernelExitProcess(0);
            return -1;
        }
#endif
        sceKernelDelayThread(1000);
    }
    return -1;
}

static int submit(unsigned operation, unsigned bytes)
{
    ++request.sequence;
    request.command = VV_VITA_SUBMIT;
    request.operation = operation;
    request.input_address = (uint32_t) (uintptr_t) job;
    request.input_bytes = bytes;
    request.output_address = (uint32_t) (uintptr_t) pcm;
    request.output_capacity = sizeof(pcm);
    if (exchange() || reply.status < VV_VITA_OK || reply.status > VV_VITA_CACHED)
        return -1;
    ++submitted;
    // A lost submit reply must not execute another decode.
    if (exchange() || (reply.status != VV_VITA_PENDING && reply.status != VV_VITA_CACHED))
        return -1;
    if (bytes) {
        job[4] ^= 1;
        int rejected = expect(VV_VITA_INVALID);
        job[4] ^= 1;
        if (rejected)
            return -1;
    } else {
        request.operation = operation == VV_VITA_OPEN ? VV_VITA_CLOSE : VV_VITA_OPEN;
        int rejected = expect(VV_VITA_INVALID);
        request.operation = operation;
        if (rejected)
            return -1;
    }
    return wait_result();
}

static int replay(unsigned mode)
{
    FILE *input = fopen(ROOT "jobs.vjr", "rb");
    FILE *output = fopen(ROOT "worker-decoded.pcm", "wb");
    uint32_t header[4], total = 0, hash = 2166136261u;
    int result = -1, copy_failure_tested = 0;
    if (!input || !output || fread(header, sizeof(header), 1, input) != 1 ||
        header[0] != 0x31524a56 || !header[1] || header[1] > 16384)
        goto finished;
    for (unsigned index = 0; index < header[1]; ++index) {
        uint32_t expected[8];
        if (fread(expected, sizeof(expected), 1, input) != 1 ||
            expected[0] < 16 || expected[0] > sizeof(job) || expected[1] > sizeof(pcm) ||
            total > header[2] || expected[1] > header[2] - total ||
            fread(job, expected[0], 1, input) != 1)
            goto finished;
#ifdef VV_WORKER_EXIT_RUNNING
        uint32_t job_operation;
        memcpy(&job_operation, job, sizeof(job_operation));
        if (mode == 2 && index >= 3 && expected[1] >= 16384 &&
            job_operation == VV_JOB_DECODE) {
            fprintf(log_file, "WORKER CLIENT EXIT ARMED generation=%llu sequence=%u\n",
                    (unsigned long long) request.generation, request.sequence + 1);
            exit_while_running = 1;
        }
#endif
        if (submit(VV_VITA_JOB, expected[0]) ||
            memcmp(&reply.codec, expected + 2, sizeof(reply.codec)) || reply.pcm_bytes != expected[1])
            goto finished;
        if (mode == 2 && index == 2) {
            fprintf(log_file, "WORKER CLIENT ACTIVE generation=%llu sequence=%u\n",
                    (unsigned long long) request.generation, request.sequence);
        }
        if (reply.pcm_bytes) {
            memcpy(saved_pcm, pcm, reply.pcm_bytes);
            if (!copy_failure_tested) {
                request.output_capacity = 0;
                if (expect(VV_VITA_INVALID))
                    goto finished;
                request.output_capacity = sizeof(pcm);
                request.output_address = 1;
                int copied = worker_call(&request, &reply);
                fprintf(log_file, "worker invalid output copy=%08x\n", copied);
                if (copied >= 0 || copied == VV_VITA_CALL_BUSY)
                    goto finished;
                request.output_address = (uint32_t) (uintptr_t) pcm;
                copied = worker_call(&request, (vv_vita_worker_reply *) (uintptr_t) 1);
                fprintf(log_file, "worker invalid reply copy=%08x\n", copied);
                if (copied >= 0 || copied == VV_VITA_CALL_BUSY)
                    goto finished;
                copy_failure_tested = 1;
            }
            memset(pcm, 0, expected[1]);
            if (wait_result() || memcmp(pcm, saved_pcm, expected[1]) ||
                fwrite(pcm, expected[1], 1, output) != 1)
                goto finished;
            for (unsigned byte = 0; byte < expected[1]; ++byte)
                hash = (hash ^ pcm[byte]) * 16777619u;
            total += expected[1];
        }
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    }
    if (fgetc(input) != EOF || ferror(input) || total != header[2] || hash != header[3] ||
        !copy_failure_tested)
        goto finished;
    fprintf(log_file, "WORKER REPLAY PASSED requests=%u bytes=%u pcm_fnv=%08x\n",
            header[1], total, hash);
    result = 0;

finished:
    if (input && fclose(input))
        result = -1;
    if (output && fclose(output))
        result = -1;
    return result;
}

int main(void)
{
    unsigned existing = 0, mode = 0;
    FILE *config = fopen(ROOT "worker-config.txt", "r");
    if (!config)
        return 1;
    int parsed = fscanf(config, "%u %u", &existing, &mode);
    fclose(config);
    if (parsed != 2 || existing > 1 || mode > 3)
        return 1;
    log_file = fopen(ROOT "worker-user.log", "w");
    if (!log_file)
        return 1;
    setvbuf(log_file, NULL, _IONBF, 0);
    fprintf(log_file, "WORKER CLIENT existing=%u mode=%u pid=%08x\n",
            existing, mode, sceKernelGetProcessId());
#ifdef VV_WORKER_AUTOLOAD
    vv_vita_modules modules = {0};
    int loaded = vv_vita_modules_open(&modules, ROOT "worker-provider.skprx",
        ROOT "worker-client.suprx");
    fprintf(log_file, "WORKER AUTOLOAD result=%08x discovery=%08x loaded=%u "
            "provider=%08x shim=%08x status=%08x\n", loaded, modules.discovery,
            modules.provider_loaded, modules.provider, modules.shim, modules.start_status);
    if (loaded || modules.provider_loaded != !existing)
        goto failed;
    worker_call = modules.call;
#else
    if (!existing) {
        SceUID provider = taiLoadStartKernelModule(ROOT "worker-provider.skprx", 0, NULL, 0);
        fprintf(log_file, "worker provider load=%08x\n", provider);
        if (provider < 0)
            goto failed;
    }
    void *target = &worker_call;
    int status = 0;
    SceUID shim = sceKernelLoadStartModule(ROOT "worker-client.suprx",
        sizeof(target), &target, 0, NULL, &status);
    fprintf(log_file, "worker shim load=%08x status=%08x\n", shim, status);
    if (shim < 0 || status || !worker_call)
        goto failed;
#endif
    request.command = VV_VITA_QUERY;
    if (expect(VV_VITA_OK) || reply.phase != VV_VITA_UNBOUND || !reply.quiescent)
        goto failed;
    initial_completed = reply.completed;
    request.command = VV_VITA_ATTACH;
    request.observed_generation = reply.generation;
    request.nonce = sceKernelGetSystemTimeWide() + 1;
    if (exchange() || (reply.status != VV_VITA_OK && reply.status != VV_VITA_CACHED))
        goto failed;
    request.generation = reply.generation;
    if (!request.generation || expect(VV_VITA_CACHED))
        goto failed;
    fprintf(log_file, "WORKER CLIENT BOUND generation=%llu completed=%u reclaimed=%u\n",
            (unsigned long long) request.generation, initial_completed, reply.reclaimed);
    request.command = VV_VITA_SUBMIT;
    ++request.generation;
    request.input_address = 1;
    if (expect(VV_VITA_STALE))
        goto failed;
    --request.generation;
    if (mode == 3) {
        request.operation = VV_VITA_OPEN;
        request.sequence = 1;
        if (exchange() || reply.status < VV_VITA_OK || reply.status > VV_VITA_CACHED)
            goto failed;
        fprintf(log_file, "WORKER CLIENT EXIT AFTER SUBMIT generation=%llu\n",
                (unsigned long long) request.generation);
        fclose(log_file);
        sceKernelExitProcess(0);
        return 0;
    }
    if (submit(VV_VITA_OPEN, 0) || reply.quiescent)
        goto failed;
    if (mode == 1) {
        fprintf(log_file, "WORKER CLIENT EXIT OPEN generation=%llu\n",
                (unsigned long long) request.generation);
        fclose(log_file);
        sceKernelExitProcess(0);
        return 0;
    }
    request.command = VV_VITA_DETACH;
    if (expect(VV_VITA_BUSY))
        goto failed;
    vv_job_request invalid = {.operation = VV_JOB_DECODE, .handle = UINT32_MAX};
    memcpy(job, &invalid, sizeof(invalid));
    if (submit(VV_VITA_JOB, sizeof(invalid)) || reply.codec.status != VV_INVALID || reply.pcm_bytes)
        goto failed;
    fprintf(log_file, "WORKER CODEC ERROR PASSED status=%d\n", reply.codec.status);
    if (replay(mode) || submit(VV_VITA_CLOSE, 0) || !reply.quiescent ||
        submit(VV_VITA_OPEN, 0) || reply.quiescent ||
        submit(VV_VITA_CLOSE, 0) || !reply.quiescent)
        goto failed;
    request.command = VV_VITA_DETACH;
    if (exchange() || (reply.status != VV_VITA_OK && reply.status != VV_VITA_CACHED) ||
        expect(VV_VITA_CACHED) || reply.phase != VV_VITA_UNBOUND)
        goto failed;
    request.command = VV_VITA_SUBMIT;
    if (expect(VV_VITA_STALE))
        goto failed;
    request.command = VV_VITA_ATTACH;
    if (expect(VV_VITA_STALE))
        goto failed;
#ifdef VV_WORKER_AUTOLOAD
    int unloaded = vv_vita_modules_close(&modules);
    int status = 0;
#else
    int unloaded = sceKernelStopUnloadModule(shim, 0, NULL, 0, NULL, &status);
#endif
    fprintf(log_file, "worker shim unload=%08x stop=%08x\n", unloaded, status);
    if (unloaded < 0 || status < 0)
        goto failed;
    fprintf(log_file, "WORKER CLIENT PASSED generation=%llu submitted=%u completed=%u "
            "reclaimed=%u max_call_us=%llu quiescent=1 undelivered=%u\n",
            (unsigned long long) request.generation, submitted, reply.completed,
            reply.reclaimed, (unsigned long long) maximum_call_us, undelivered);
    fclose(log_file);
    return 0;

failed:
    fprintf(log_file, "WORKER CLIENT RECOVERY REQUIRED sequence=%u\n", request.sequence);
    fclose(log_file);
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
    }
}
