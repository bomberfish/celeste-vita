/* Diagnostic wrapper only. The reusable worker has no game paths or file I/O. */
#include "worker.h"
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysclib.h>
#ifdef VV_WORKER_PACK_LOG
#include "trace_pack.h"
#endif
#ifdef VV_WORKER_TEST_START_DELAY_US
#include <psp2kern/kernel/threadmgr.h>
#endif

extern const unsigned char vv_worker_image[];
extern const size_t vv_worker_image_bytes;
static SceUID log_fd = -1;

#ifdef VV_WORKER_BUFFER_LOG
#ifndef VV_WORKER_LOG_BYTES
#define VV_WORKER_LOG_BYTES (1024 * 1024)
#endif
static char log_buffer[VV_WORKER_LOG_BYTES];
static unsigned log_bytes;
#ifdef VV_WORKER_PACK_LOG
static int log_failed;

static int write_all(const char *data, unsigned bytes)
{
    while (bytes) {
        int count = ksceIoWrite(log_fd, data, bytes);
        if (count <= 0)
            return -1;
        data += count;
        bytes -= count;
    }
    return 0;
}
#endif

static void flush_log(void)
{
#ifdef VV_WORKER_PACK_LOG
    unsigned offset = 0;
    char expanded[4096];
    unsigned pending = 0;
    while (offset < log_bytes) {
        const char *end = memchr(log_buffer + offset, 0, log_bytes - offset);
        char line[256];
        unsigned bytes = end ? (unsigned) (end - log_buffer - offset) + 1 : 0;
        size_t length = vnz_trace_unpack((const unsigned char *) log_buffer + offset,
                                         bytes, line, sizeof(line));
        if (!length)
            goto failed;
        if (length > sizeof(expanded) - pending) {
            if (write_all(expanded, pending))
                goto failed;
            pending = 0;
        }
        memcpy(expanded + pending, line, length);
        pending += length;
        offset += bytes;
    }
    if (write_all(expanded, pending))
        goto failed;
    log_bytes = 0;
    return;
failed:
    // Preserve the partial trace for diagnosis. Missing records fail the host
    // validator; never reopen/truncate the file or duplicate a partial line.
    log_failed = 1;
    ksceIoClose(log_fd);
    log_fd = -1;
#else
    unsigned offset = 0;
    while (offset < log_bytes) {
        int written = ksceIoWrite(log_fd, log_buffer + offset, log_bytes - offset);
        if (written <= 0)
            break;
        offset += written;
    }
    if (offset < log_bytes)
        memmove(log_buffer, log_buffer + offset, log_bytes - offset);
    log_bytes -= offset;
#endif
}
#endif

static void log_line(const char *line)
{
#ifdef VV_WORKER_PACK_LOG
    if (log_failed)
        return;
#endif
    // The first call is made by the kernel worker, which owns this descriptor.
    if (log_fd < 0)
        log_fd = ksceIoOpen("ux0:data/Celeste/venezia-probe/worker-kernel.log",
            SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd >= 0) {
#ifdef VV_WORKER_BUFFER_LOG
#ifdef VV_WORKER_PACK_LOG
        unsigned char packed[512];
        unsigned length = vnz_trace_pack(line, packed, sizeof(packed));
        if (!length) {
            log_failed = 1;
            ksceIoClose(log_fd);
            log_fd = -1;
            return;
        }
        if (length > sizeof(log_buffer) - log_bytes)
            flush_log();
        if (log_failed)
            return;
        memcpy(log_buffer + log_bytes, packed, length);
        log_bytes += length;
#else
        unsigned length = strlen(line);
        if (length + 1 > sizeof(log_buffer) - log_bytes)
            flush_log();
        if (length + 1 <= sizeof(log_buffer) - log_bytes) {
            memcpy(log_buffer + log_bytes, line, length);
            log_bytes += length;
            log_buffer[log_bytes++] = '\n';
        }
#endif
        // Per-RPC SD writes can delay the audio thread beyond its deadline.
        // Retain the full trace in memory and publish it at lifecycle boundaries.
        if (!strncmp(line, "WORKER ", 7) || strstr(line, "RECOVERY REQUIRED") ||
            !strncmp(line, "kernel decoder free=", 20))
            flush_log();
#else
        ksceIoWrite(log_fd, line, strlen(line));
        ksceIoWrite(log_fd, "\n", 1);
#endif
        if (!strncmp(line, "WORKER STOPPED ", 15)) {
            ksceIoClose(log_fd);
            log_fd = -1;
        }
#ifdef VV_WORKER_TEST_START_DELAY_US
        // Cancellation control: pause before the worker can take any request.
        // No arena, firmware patch, media lock or RPC exists at this point.
        if (!strncmp(line, "WORKER START ", 13))
            ksceKernelDelayThread(VV_WORKER_TEST_START_DELAY_US);
#endif
    }
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return vv_vita_worker_start(vv_worker_image, vv_worker_image_bytes, log_line) < 0 ?
           SCE_KERNEL_START_FAILED : SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return vv_vita_worker_stop() ? SCE_KERNEL_STOP_CANCEL : SCE_KERNEL_STOP_SUCCESS;
}
