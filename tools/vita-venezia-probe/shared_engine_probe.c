/* Validate the reusable backend, including ordinary codec errors and reopen. */
#include "engine.h"
#include "../../src/venezia-vorbis/mep/service_layout.h"
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/threadmgr.h>
#include <taihen.h>
#include <stdarg.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"

static SceUID worker = -1, log_fd = -1;
static int completed;
static unsigned char image[0x30000] __attribute__((aligned(16)));
static unsigned char request[VV_JOB_INPUT_LIMIT] __attribute__((aligned(16)));

static void log_line(const char *line)
{
    ksceIoWrite(log_fd, line, strlen(line));
    ksceIoWrite(log_fd, "\n", 1);
}

static void note(const char *format, ...)
{
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    int bytes = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (bytes > 0 && (unsigned) bytes < sizeof(line))
        log_line(line);
}

static int read_full(SceUID file, void *buffer, unsigned bytes)
{
    unsigned char *cursor = buffer;
    while (bytes) {
        int count = ksceIoRead(file, cursor, bytes);
        if (count <= 0 || (unsigned) count > bytes)
            return -1;
        cursor += count;
        bytes -= (unsigned) count;
    }
    return 0;
}

static int load_image(void)
{
    SceUID file = ksceIoOpen(ROOT "decoder.elf", SCE_O_RDONLY, 0);
    if (file < 0)
        return -1;
    unsigned bytes = 0;
    int count = 0;
    while (bytes < sizeof(image)) {
        count = ksceIoRead(file, image + bytes, sizeof(image) - bytes);
        if (count <= 0)
            break;
        bytes += (unsigned) count;
    }
    unsigned char extra;
    int trailing = ksceIoRead(file, &extra, 1);
    int closed = ksceIoClose(file);
    return count < 0 || trailing || closed < 0 || bytes < 52 ? -1 : (int) bytes;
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
            expected[0] < 16 || expected[0] > sizeof(request) || expected[1] > VV_JOB_OUTPUT_LIMIT ||
            expected[1] > header[2] - total || read_full(input, request, expected[0]))
            goto finished;
        vv_job_reply reply;
        const int16_t *pcm = NULL;
        size_t bytes = 0;
        int transport = vv_vita_engine_job(request, expected[0], &reply, &pcm, &bytes);
        if (transport || memcmp(&reply, expected + 2, sizeof(reply)) || bytes != expected[1])
            goto finished;
        const unsigned char *data = (const void *) pcm;
        unsigned written = 0;
        while (written < bytes) {
            int count = ksceIoWrite(output, data + written, bytes - written);
            if (count <= 0 || (unsigned) count > bytes - written)
                goto finished;
            written += (unsigned) count;
        }
        for (unsigned i = 0; i < bytes; ++i)
            hash = (hash ^ data[i]) * 16777619u;
        total += (unsigned) bytes;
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

static int run(SceSize size, void *arguments)
{
    (void) size;
    (void) arguments;
    log_fd = ksceIoOpen(ROOT "kernel-decode.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd < 0)
        goto failed;
    note("KERNEL DECODE process=%08x thread=%08x", ksceKernelGetProcessId(), ksceKernelGetThreadId());
    if (ksceKernelGetProcessId() != KERNEL_PID)
        goto failed;
    int bytes = load_image();
    if (bytes < 0)
        goto failed;

    int rejected = vv_vita_engine_open(image, 16, log_line);
    note("shared engine short image=%d quiescent=%d", rejected, vv_vita_engine_quiescent());
    if (rejected != VV_VITA_ENGINE_INVALID || !vv_vita_engine_quiescent())
        goto failed;
    image[VV_LAYOUT_DESCRIPTOR_OFFSET + 8] ^= 1;
    rejected = vv_vita_engine_open(image, (unsigned) bytes, log_line);
    image[VV_LAYOUT_DESCRIPTOR_OFFSET + 8] ^= 1;
    note("shared engine mismatched layout=%d quiescent=%d", rejected, vv_vita_engine_quiescent());
    if (rejected != VV_VITA_ENGINE_INVALID || !vv_vita_engine_quiescent())
        goto failed;
    uint32_t entry;
    memcpy(&entry, image + 24, sizeof(entry));
    uint32_t invalid_entry = UINT32_MAX;
    memcpy(image + 24, &invalid_entry, sizeof(invalid_entry));
    rejected = vv_vita_engine_open(image, (unsigned) bytes, log_line);
    memcpy(image + 24, &entry, sizeof(entry));
    note("shared engine pre-media cleanup=%d quiescent=%d", rejected, vv_vita_engine_quiescent());
    if (rejected != VV_VITA_ENGINE_UNAVAILABLE || !vv_vita_engine_quiescent())
        goto failed;
    if (vv_vita_engine_open(image, (unsigned) bytes, log_line))
        goto failed;

    vv_job_request invalid_job = {.operation = VV_JOB_DECODE, .handle = UINT32_MAX};
    vv_job_reply reply;
    const int16_t *pcm = NULL;
    size_t pcm_bytes = 0;
    int transport = vv_vita_engine_job(&invalid_job, sizeof(invalid_job), &reply, &pcm, &pcm_bytes);
    note("shared engine invalid job transport=%d codec=%d bytes=%u",
         transport, reply.status, (unsigned) pcm_bytes);
    if (transport || reply.status != VV_INVALID || pcm_bytes || pcm)
        goto failed;
    if (replay_jobs() || vv_vita_engine_close() || !vv_vita_engine_quiescent())
        goto failed;
    vv_vita_engine_stats stats;
    vv_vita_engine_get_stats(&stats);
    note("SHARED ENGINE PASSED quiescent=1 calls=%u rpc_us=%llu stack_peak=%u",
         stats.rpc_calls, (unsigned long long) stats.rpc_us, stats.stack_peak);
    if (vv_vita_engine_open(image, (unsigned) bytes, log_line) ||
        vv_vita_engine_close() || !vv_vita_engine_quiescent())
        goto failed;
    vv_vita_engine_get_stats(&stats);
    note("SHARED ENGINE REOPEN PASSED quiescent=1 calls=%u", stats.rpc_calls);
    if (stats.rpc_calls != 2)
        goto failed;
    note("KERNEL DECODE FINISHED result=0");
    ksceIoClose(log_fd);
    log_fd = -1;
    __atomic_store_n(&completed, 1, __ATOMIC_RELEASE);
    return 0;

failed:
    note("RECOVERY REQUIRED: shared engine probe; quiescent=%d", vv_vita_engine_quiescent());
    if (log_fd >= 0)
        ksceIoClose(log_fd);
    log_fd = -1;
    for (;;)
        ksceKernelDelayThread(1000000);
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    worker = ksceKernelCreateThread("VnzSharedEngine", run, 0x10000100, 0x10000, 0, 0, NULL);
    if (worker < 0 || ksceKernelStartThread(worker, 0, NULL) < 0) {
        if (worker >= 0)
            ksceKernelDeleteThread(worker);
        worker = -1;
        return SCE_KERNEL_START_FAILED;
    }
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    if (!__atomic_load_n(&completed, __ATOMIC_ACQUIRE) || worker < 0 || !vv_vita_engine_quiescent())
        return SCE_KERNEL_STOP_CANCEL;
    if (ksceKernelWaitThreadEnd(worker, NULL, NULL) < 0 || ksceKernelDeleteThread(worker) < 0)
        return SCE_KERNEL_STOP_CANCEL;
    worker = -1;
    return SCE_KERNEL_STOP_SUCCESS;
}
