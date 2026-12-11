/* A dedicated user thread owns the synchronous kernel session. FMOD callbacks
 * exchange bounded jobs through uncached CDRAM while that thread stays alive. */
#include <vitasdk.h>
#include <taihen.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "mailbox.h"
#include "mailbox_client.h"
#include "session.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"

static VnzProbeImage arguments;
static VnzProbeMailbox *mailbox;
static FILE *probe_log;
static SceUID block = -1, worker = -1, lock = -1, module = -1;
static SceUID worker_log = -1;
static atomic_int finished;
static int session_result;
static unsigned sequence, calls, total_us, maximum_us;

static void retain_until_reboot(const char *operation, int result)
{
    fprintf(probe_log, "RECOVERY REQUIRED: %s=%08x; retaining allocation\n", operation, result);
    fflush(probe_log);
    fsync(fileno(probe_log));
    for (;;)
        sceKernelDelayThread(1000000);
}

static int serve(SceSize size, void *data)
{
    (void) size;
    (void) data;
#ifdef VV_PROBE_SYSCALL
    session_result = vnz_probe_session_call(&arguments);
    static const char returned[] = "Session syscall returned\n";
#else
    module = taiLoadStartKernelModule(ROOT "smoke.skprx", sizeof(arguments), &arguments, 0);
    session_result = module < 0 ? -1 : 0;
    static const char returned[] = "Kernel module start returned\n";
#endif
    sceIoWrite(worker_log, returned, sizeof(returned) - 1);
    atomic_store(&finished, 1);
    return 0;
}

static void publish(unsigned bytes, unsigned stop)
{
    mailbox->bytes = bytes;
    mailbox->stop = stop;
    vnz_mailbox_barrier();
    mailbox->sequence = ++sequence;
}

int vnz_probe_mailbox_stop(void)
{
    int result = 0;
    if (worker >= 0) {
        fprintf(probe_log, "mailbox stop begin sequence=%u worker_finished=%d\n",
                sequence, atomic_load(&finished));
        fflush(probe_log);
        fsync(fileno(probe_log));
        if (!atomic_load(&finished))
            publish(0, 1);
        SceUInt timeout = 15000000;
        int joined = sceKernelWaitThreadEnd(worker, NULL, &timeout);
        fprintf(probe_log, "mailbox joined=%08x worker_finished=%d\n", joined, atomic_load(&finished));
        if (joined < 0)
            retain_until_reboot("mailbox join", joined);
        int deleted = sceKernelDeleteThread(worker);
        if (deleted < 0)
            retain_until_reboot("mailbox thread delete", deleted);
        worker = -1;
        fprintf(probe_log, "mailbox session returned=%08x\n", session_result);
        if (session_result < 0)
            result = -1;
    }
    if (module >= 0) {
#ifdef VV_PROBE_SYSCALL
        int unbound = vnz_probe_session_unbind();
        fprintf(probe_log, "session shim unloaded=%08x\n", unbound);
        if (unbound < 0)
            retain_until_reboot("session shim unload", unbound);
        /* Keep the registered provider for the next session in this process.
         * All per-session mappings and firmware changes are already gone. */
        fprintf(probe_log, "MeP provider idle; retained until reboot\n");
#else
        fprintf(probe_log, "mailbox bridge=%08x\n", module);
        int status = 0;
        int unloaded = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
        fprintf(probe_log, "MeP unload=%08x stop=%08x\n", unloaded, status);
        if (unloaded < 0 || status < 0)
            retain_until_reboot("mailbox unload", unloaded < 0 ? unloaded : status);
        module = -1;
#endif
    }
    if (worker_log >= 0) {
        sceIoClose(worker_log);
        worker_log = -1;
    }
    if (block >= 0) {
        sceKernelFreeMemBlock(block);
        block = -1;
    }
    if (lock >= 0) {
        sceKernelDeleteSema(lock);
        lock = -1;
    }
    mailbox = NULL;
    arguments.image = NULL;
    fprintf(probe_log, "mailbox client calls=%u total_us=%u max_us=%u\n",
            calls, total_us, maximum_us);
    return result;
}

int vnz_probe_mailbox_start(FILE *log)
{
    if (!log || worker >= 0 || block >= 0)
        return -1;
    probe_log = log;
    worker_log = sceIoOpen(ROOT "mailbox-worker.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (worker_log < 0)
        return -1;
    atomic_store(&finished, 0);
    session_result = -1;
    sequence = calls = total_us = maximum_us = 0;
    arguments.size = 0x400000;
    arguments.decoder = 3;
    arguments.fixture_bytes = 16;
    arguments.repeats = 1;
    lock = sceKernelCreateSema("VnzMailbox", 0, 1, 1, NULL);
    if (lock < 0)
        goto failed;
    /* This memtype is uncached; do not substitute CDRAM_L1WBWA_RW. */
    block = sceKernelAllocMemBlock("VnzMailbox", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                    arguments.size, NULL);
    if (block < 0 || sceKernelGetMemBlockBase(block, &arguments.image) < 0)
        goto failed;
    memset(arguments.image, 0, arguments.size);
    FILE *file = fopen(ROOT "decoder.elf", "rb");
    if (!file)
        goto failed;
    unsigned length = fread(arguments.image, 1, 0x30000, file);
    int extra = fgetc(file);
    fclose(file);
    if (length < 52 || extra != EOF || memcmp(arguments.image, "\177ELF", 4))
        goto failed;
    arguments.entry = ((uint32_t *) arguments.image)[6] - 0x20000000;
    if (arguments.entry >= 0x30000)
        goto failed;
    mailbox = (void *) ((unsigned char *) arguments.image + VNZ_MAILBOX_OFFSET);
    mailbox->magic = VNZ_MAILBOX_MAGIC;
    vnz_mailbox_barrier();
#ifdef VV_PROBE_SYSCALL
    if (module < 0)
        module = taiLoadStartKernelModule(ROOT "smoke.skprx", 0, NULL, 0);
    fprintf(probe_log, "module startup returned=%08x before worker\n", module);
    fflush(probe_log);
    fsync(fileno(probe_log));
    if (module < 0)
        goto failed;
    int bound = vnz_probe_session_bind();
    fprintf(probe_log, "session shim loaded=%08x\n", bound);
    if (bound < 0)
        goto failed;
#endif
    worker = sceKernelCreateThread("VnzMailbox", serve, 0x10000100, 0x10000, 0, 0, NULL);
    if (worker < 0)
        goto failed;
    int started = sceKernelStartThread(worker, 0, NULL);
    if (started < 0) {
        sceKernelDeleteThread(worker);
        worker = -1;
        goto failed;
    }
    SceInt64 deadline = sceKernelGetSystemTimeWide() + 15000000;
    while (!mailbox->response.ready) {
        if (atomic_load(&finished))
            goto failed;
        if (sceKernelGetSystemTimeWide() >= deadline)
            retain_until_reboot("mailbox startup timeout", -1);
        sceKernelDelayThread(100);
    }
    vnz_mailbox_barrier();
    fprintf(probe_log, "mailbox client ready\n");
    return 0;
failed:
    vnz_probe_mailbox_stop();
    return -1;
}

int vnz_probe_mailbox_job(const void *request, size_t bytes, int16_t *pcm,
                          size_t pcm_bytes, vv_job_reply *reply)
{
    if (!request || bytes < 16 || bytes > VV_JOB_INPUT_LIMIT || !reply ||
        !mailbox || !mailbox->response.ready || atomic_load(&finished))
        return VV_INVALID;
    if (sceKernelWaitSema(lock, 1, NULL) < 0)
        return VV_INVALID;
    SceInt64 started = sceKernelGetSystemTimeWide();
    memcpy((unsigned char *) arguments.image + 0x200000, request, bytes);
    publish((unsigned) bytes, 0);
    while (mailbox->response.sequence != sequence) {
        if (atomic_load(&finished) || sceKernelGetSystemTimeWide() - started >= 15000000)
            retain_until_reboot("mailbox request incomplete", -1);
        sceKernelDelayThread(100);
    }
    vnz_mailbox_barrier();
    *reply = mailbox->response.reply;
    int result = mailbox->response.status;
    if (!result && reply->frames) {
        if (!pcm || reply->channels < 1 || reply->channels > 2 ||
            reply->frames > VV_JOB_OUTPUT_LIMIT / (reply->channels * 2) ||
            reply->frames > pcm_bytes / (reply->channels * 2)) {
            result = VV_INVALID;
        } else {
            memcpy(pcm, (unsigned char *) arguments.image + 0x300000,
                   reply->frames * reply->channels * 2);
        }
    }
    unsigned elapsed = (unsigned) (sceKernelGetSystemTimeWide() - started);
    ++calls;
    total_us += elapsed;
    if (elapsed > maximum_us)
        maximum_us = elapsed;
    sceKernelSignalSema(lock, 1);
    return result;
}
