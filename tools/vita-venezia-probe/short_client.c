/* The fixture harness shares its decoder callback with the mailbox experiment,
 * but this client makes bounded syscalls directly. No kernel idle loop remains. */
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "mailbox.h"
#include "mailbox_client.h"
#include "session.h"
#include "short_state.h"
#ifdef VV_RESIDENT_DECODER
int vnz_probe_session_test_busy(void);
#endif

#define ROOT "ux0:data/Celeste/venezia-probe/"

static VnzProbeImage descriptor;
static VnzProbeMailbox *mailbox;
static FILE *probe_log;
static SceUID block = -1, lock = -1, module = -1;
static unsigned sequence, calls, total_us, maximum_us, repeat_calls;
static unsigned suspend_after, suspend_during_call;
static SceUID observer = -1, display = -1;
static SceUID livearea_thread = -1;
static int livearea_result;
static int bound, opened;

static void retain_until_reboot(const char *operation, int result)
{
    fprintf(probe_log, "RECOVERY REQUIRED: %s=%08x; retaining allocation\n", operation, result);
    fflush(probe_log);
    fsync(fileno(probe_log));
    for (;;)
        sceKernelDelayThread(1000000);
}

static int call(unsigned operation, unsigned bytes)
{
    if (sequence == UINT32_MAX)
        retain_until_reboot("short sequence exhausted", -1);
    descriptor.decoder = operation;
    descriptor.fixture_bytes = bytes;
    descriptor.repeats = ++sequence;
    vnz_mailbox_barrier();
    for (unsigned attempt = 0; ; ++attempt) {
        int result = vnz_probe_session_call(&descriptor);
        if (result)
            retain_until_reboot("short syscall", result);
        vnz_mailbox_barrier();
        if (mailbox->response.sequence == sequence)
            break;
        if (attempt >= 7)
            retain_until_reboot("short request incomplete", -1);
        // A suspend-cancelled call may return before its automatic replay.
        sceKernelDelayThread(1000);
    }
    if (repeat_calls) {
        vv_job_reply saved = mailbox->response.reply;
        int saved_status = mailbox->response.status;
        int result = vnz_probe_session_call(&descriptor);
        vnz_mailbox_barrier();
        if (result || mailbox->response.sequence != sequence ||
            mailbox->response.status != saved_status ||
            memcmp(&saved, &mailbox->response.reply, sizeof(saved)))
            retain_until_reboot("short cached reply", result ? result : -1);
    }
    return mailbox->response.status;
}

static int begin_observation(void)
{
    display = sceKernelAllocMemBlock("VnzShortDisplay",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 0x200000, NULL);
    unsigned *pixels = NULL;
    if (display < 0 || sceKernelGetMemBlockBase(display, (void **) &pixels) < 0)
        return -1;
    for (unsigned y = 0; y < 544; ++y) {
        for (unsigned x = 0; x < 960; ++x)
            pixels[y * 960 + x] = y < 32 ? 0xff38beed : 0xff2d241a;
    }
    SceDisplayFrameBuf frame = {
        .size = sizeof(frame), .base = pixels, .pitch = 960,
        .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, .width = 960, .height = 544
    };
    int presented = sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME);
    fprintf(probe_log, "short display frame=%08x\n", presented);
    if (presented < 0)
        return -1;
    sceDisplayWaitVblankStart();
    observer = taiLoadStartKernelModule(ROOT "lifecycle.skprx", 0, NULL, 0);
    fprintf(probe_log, "short observer=%08x\n", observer);
    if (observer >= 0) {
        for (unsigned second = 0; second < 5; ++second) {
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
            sceKernelDelayThread(1000000);
        }
    }
    return observer < 0 ? -1 : 0;
}

static void suspend_between_jobs(void)
{
    fprintf(probe_log, "SHORT LIVEAREA begin calls=%u sequence=%u\n", calls, sequence);
    int requested = sceAppMgrLaunchAppByUri(0, "psgm:open?titleid=VNZP00001");
    fprintf(probe_log, "short livearea URI=%08x\n", requested);
    if (requested < 0)
        retain_until_reboot("short LiveArea request", requested);
    // The host foregrounds only after the independent observer sees suspension.
    for (unsigned second = 0; second < 20; ++second) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        int delayed = sceKernelDelayThread(1000000);
        if (delayed < 0 && (unsigned) delayed != 0x8002802d)
            retain_until_reboot("short LiveArea delay", delayed);
    }
    fprintf(probe_log, "SHORT LIVEAREA returned calls=%u sequence=%u\n", calls, sequence);
}

static int request_livearea(SceSize size, void *argument)
{
    (void) size;
    (void) argument;
    sceKernelDelayThread(1000000);
    livearea_result = sceAppMgrLaunchAppByUri(0, "psgm:open?titleid=VNZP00001");
    return 0;
}

static void arm_livearea(void)
{
    fprintf(probe_log, "SHORT LIVEAREA armed calls=%u next_sequence=%u\n", calls, sequence + 1);
    livearea_result = -1;
    livearea_thread = sceKernelCreateThread("VnzShortLiveArea", request_livearea,
                                            0x10000100, 0x4000, 0, 0, NULL);
    if (livearea_thread < 0)
        retain_until_reboot("short LiveArea thread", livearea_thread);
    int started = sceKernelStartThread(livearea_thread, 0, NULL);
    if (started < 0)
        retain_until_reboot("short LiveArea start", started);
}

static void join_livearea(void)
{
    int joined = sceKernelWaitThreadEnd(livearea_thread, NULL, NULL);
    int deleted = joined < 0 ? joined : sceKernelDeleteThread(livearea_thread);
    fprintf(probe_log, "short livearea URI=%08x join=%08x delete=%08x\n",
            livearea_result, joined, deleted);
    if (livearea_result < 0 || joined < 0 || deleted < 0)
        retain_until_reboot("short LiveArea join", -1);
    livearea_thread = -1;
    fprintf(probe_log, "SHORT LIVEAREA returned calls=%u sequence=%u\n", calls, sequence);
}

int vnz_probe_mailbox_stop(void)
{
    int result = 0;
    if (opened) {
        if (call(VNZ_SHORT_CLOSE, 16))
            retain_until_reboot("short close", -1);
        opened = 0;
        fprintf(probe_log, "SHORT CLIENT CLOSED sequence=%u\n", sequence);
    }
    if (bound) {
        int unbound = vnz_probe_session_unbind();
        fprintf(probe_log, "session shim unloaded=%08x\n", unbound);
        if (unbound < 0)
            retain_until_reboot("short shim unload", unbound);
        bound = 0;
    }
    if (module >= 0)
        fprintf(probe_log, "MeP provider idle; retained until reboot\n");
    if (observer >= 0) {
        int status = 0;
        int unloaded = taiStopUnloadKernelModule(observer, 0, NULL, 0, NULL, &status);
        fprintf(probe_log, "short observer unload=%08x stop=%08x\n", unloaded, status);
        if (unloaded < 0 || status < 0)
            retain_until_reboot("short observer unload", unloaded < 0 ? unloaded : status);
        observer = -1;
    }
    // The display owns this framebuffer until process exit; do not free it here.
    if (block >= 0) {
        result = sceKernelFreeMemBlock(block);
        if (result < 0)
            retain_until_reboot("short memory release", result);
        block = -1;
    }
    if (lock >= 0) {
        result = sceKernelDeleteSema(lock);
        if (result < 0)
            retain_until_reboot("short semaphore delete", result);
        lock = -1;
    }
    mailbox = NULL;
    descriptor.image = NULL;
    fprintf(probe_log, "short client calls=%u total_us=%u max_us=%u repeat_calls=%u\n",
            calls, total_us, maximum_us, repeat_calls);
    return 0;
}

int vnz_probe_mailbox_start(FILE *log)
{
    if (!log || block >= 0 || opened)
        return -1;
    probe_log = log;
    calls = total_us = maximum_us = 0;
    repeat_calls = 1;
    suspend_after = suspend_during_call = 0;
    FILE *file = fopen(ROOT "short-replay.txt", "r");
    if (file) {
        int parsed = fscanf(file, "%u", &repeat_calls);
        fclose(file);
        if (parsed != 1 || repeat_calls > 1)
            return -1;
    }
    file = fopen(ROOT "short-suspend.txt", "r");
    if (file) {
        int parsed = fscanf(file, "%u %u", &suspend_after, &suspend_during_call);
        fclose(file);
        if (parsed < 1 || suspend_after > 10000 || suspend_during_call > 1 ||
            (!suspend_after && suspend_during_call))
            return -1;
    }
    descriptor.size = 0x400000;
    lock = sceKernelCreateSema("VnzShortClient", 0, 1, 1, NULL);
    if (lock < 0)
        goto failed;
    block = sceKernelAllocMemBlock("VnzShortImage", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                    descriptor.size, NULL);
    if (block < 0 || sceKernelGetMemBlockBase(block, &descriptor.image) < 0)
        goto failed;
    memset(descriptor.image, 0, descriptor.size);
    file = fopen(ROOT "decoder.elf", "rb");
    if (!file)
        goto failed;
    unsigned bytes = fread(descriptor.image, 1, 0x30000, file);
    int extra = fgetc(file);
    fclose(file);
    if (bytes < 52 || extra != EOF || memcmp(descriptor.image, "\177ELF", 4))
        goto failed;
    descriptor.entry = ((uint32_t *) descriptor.image)[6] - 0x20000000;
    if (descriptor.entry >= 0x30000)
        goto failed;
    mailbox = (void *) ((unsigned char *) descriptor.image + VNZ_MAILBOX_OFFSET);
    mailbox->magic = VNZ_MAILBOX_MAGIC;
    vnz_mailbox_barrier();
    // This image is linked at the start of CDRAM. Allocate the diagnostic
    // framebuffer afterward so it cannot take the image's fixed address.
    if (suspend_after && begin_observation())
        goto failed;
    if (module < 0) {
#ifdef VV_RESIDENT_DECODER
        unsigned existing = 0;
        file = fopen(ROOT "resident-existing.txt", "r");
        if (!file)
            goto failed;
        int parsed = fscanf(file, "%u", &existing);
        fclose(file);
        if (parsed != 1 || existing > 1)
            goto failed;
        if (existing)
            module = 0;
        else
            module = taiLoadStartKernelModule(ROOT "resident-decoder.skprx", 0, NULL, 0);
        fprintf(probe_log, "resident decoder existing=%u module=%08x\n", existing, module);
#else
        module = taiLoadStartKernelModule(ROOT "smoke.skprx", 0, NULL, 0);
#endif
    }
    fprintf(probe_log, "short module startup=%08x\n", module);
    if (module < 0)
        goto failed;
    int binding = vnz_probe_session_bind();
    fprintf(probe_log, "session shim loaded=%08x\n", binding);
    if (binding)
        retain_until_reboot("short shim bind", binding);
    bound = 1;
#ifdef VV_RESIDENT_DECODER
    // Replay sequences are local to each newly acquired lease generation.
    sequence = 0;
#endif
    if (call(VNZ_SHORT_OPEN, 16))
        retain_until_reboot("short open", -1);
    opened = 1;
#ifdef VV_RESIDENT_DECODER
    if (vnz_probe_session_test_busy())
        retain_until_reboot("resident premature detach", -1);
#endif
    fprintf(probe_log, "SHORT CLIENT READY sequence=%u repeat_calls=%u\n", sequence, repeat_calls);
    return 0;
failed:
    vnz_probe_mailbox_stop();
    return -1;
}

int vnz_probe_mailbox_job(const void *request, size_t bytes, int16_t *pcm,
                          size_t pcm_bytes, vv_job_reply *reply)
{
    if (!opened || !request || bytes < 16 || bytes > VV_JOB_INPUT_LIMIT || !reply)
        return VV_INVALID;
    int waited;
    do {
        waited = sceKernelWaitSema(lock, 1, NULL);
    } while ((unsigned) waited == 0x8002802d);
    if (waited)
        return VV_INVALID;
    if (suspend_during_call && calls + 1 == suspend_after)
        arm_livearea();
    SceInt64 started = sceKernelGetSystemTimeWide();
    memcpy((unsigned char *) descriptor.image + 0x200000, request, bytes);
    int result = call(VNZ_SHORT_JOB, (unsigned) bytes);
    *reply = mailbox->response.reply;
    if (!result && reply->frames) {
        if (!pcm || reply->channels < 1 || reply->channels > 2 ||
            reply->frames > VV_JOB_OUTPUT_LIMIT / (reply->channels * 2) ||
            reply->frames > pcm_bytes / (reply->channels * 2)) {
            result = VV_INVALID;
        } else {
            memcpy(pcm, (unsigned char *) descriptor.image + 0x300000,
                   reply->frames * reply->channels * 2);
        }
    }
    unsigned elapsed = (unsigned) (sceKernelGetSystemTimeWide() - started);
    ++calls;
    total_us += elapsed;
    if (elapsed > maximum_us)
        maximum_us = elapsed;
    if (sceKernelSignalSema(lock, 1))
        retain_until_reboot("short client unlock", -1);
    if (livearea_thread >= 0)
        join_livearea();
    else if (suspend_after && calls == suspend_after)
        suspend_between_jobs();
    return result;
}
