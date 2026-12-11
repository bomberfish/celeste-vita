/* Serialize game requests through the reusable Vita client.
 * Load modules from the VPK; no taiHEN configuration edits are required. */
#include "client.h"
#include "audio.h"
#include "modules.h"
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>

#define ROOT "app0:audio/"

static vv_vita_client client;
static SceUID gate = -1, shim = -1;
static FILE *log_file;
static uint32_t live_handles[256];
static unsigned live_count, peak_live_count;

static vv_vita_modules modules;

static void retain(const char *operation, int result)
{
    cv_audio_abort(operation, result);
}

static int wait_once(void *context)
{
    (void) context;
    int result = sceKernelDelayThread(1000);
    return (unsigned) result == 0x8002802d ? 0 : result;
}

int cv_audio_worker_start(FILE *log)
{
    if (!log || gate >= 0 || client.bound)
        return -1;
    log_file = log;
    gate = sceKernelCreateSema("VvAudioClient", 0, 1, 1, NULL);
    if (gate < 0)
        return -1;
    /* The kernel loader cannot see this process's app0: mount. */
    char provider_path[1024] = {0};
    int resolved = sceAppMgrGetRawPath(ROOT "worker-provider.skprx",
                                      provider_path, sizeof(provider_path));
    if (resolved < 0 || !provider_path[0] ||
        !memchr(provider_path, '\0', sizeof(provider_path)))
        retain("provider path", resolved < 0 ? resolved : -1);
    fprintf(log_file, "worker audio provider path=%s\n", provider_path);
    vv_vita_worker_call call = NULL;
    int loaded = vv_vita_modules_open(&modules, provider_path,
        ROOT "worker-client.suprx");
    fprintf(log_file, "worker audio autoload result=%08x discovery=%08x loaded=%u "
            "provider=%08x shim=%08x status=%08x\n", loaded, modules.discovery,
            modules.provider_loaded, modules.provider, modules.shim, modules.start_status);
    if (loaded)
        retain("module binding", loaded);
    call = modules.call;
    shim = modules.shim;
    int opened = vv_vita_client_open(&client, call, wait_once, NULL,
                                      sceKernelGetSystemTimeWide() + 1);
    if (opened)
        retain("open", opened);
    fprintf(log_file, "WORKER AUDIO READY generation=%llu\n", (unsigned long long) client.generation);
    return 0;
}

int cv_audio_worker_job(const void *request, size_t bytes, int16_t *pcm,
                          size_t capacity, vv_job_reply *reply)
{
    if (gate < 0 || !client.opened)
        return VV_INVALID;
    int waited;
    do {
        waited = sceKernelWaitSema(gate, 1, NULL);
    } while ((unsigned) waited == 0x8002802d);
    if (waited)
        return VV_INVALID;
    int result = vv_vita_client_job(&client, request, bytes, pcm, capacity, reply);
    // The client gate preserves the worker's exact OPEN/CLOSE order.
    uint32_t header[4] = {0};
    if (request && bytes >= sizeof(header))
        memcpy(header, request, sizeof(header));
    if (!result && !reply->status) {
        if (header[0] == VV_JOB_OPEN && reply->handle) {
            unsigned slot = reply->handle & 255;
            if (!live_handles[slot])
                ++live_count;
            live_handles[slot] = reply->handle;
            if (live_count > peak_live_count)
                peak_live_count = live_count;
        } else if (header[0] == VV_JOB_CLOSE) {
            unsigned slot = header[1] & 255;
            if (live_handles[slot] == header[1] && header[1]) {
                live_handles[slot] = 0;
                --live_count;
            }
        }
    } else {
        fprintf(log_file, "WORKER AUDIO JOB ERROR operation=%u handle=%08x "
                "transport=%d status=%d live=%u peak=%u\n", header[0], header[1],
                result, reply->status, live_count, peak_live_count);
        fflush(log_file);
    }
    if (client.failed)
        retain("job", result);
    if (sceKernelSignalSema(gate, 1))
        retain("gate", -1);
    return result;
}

int cv_audio_worker_stop(void)
{
    if (gate < 0)
        return 0;
    // FMOD has joined its file callbacks before the worker is closed.
    int result = vv_vita_client_close(&client);
    if (result)
        retain("close", result);
    int status = 0;
    int unloaded = vv_vita_modules_close(&modules);
    fprintf(log_file, "worker audio shim unload=%08x stop=%08x\n", unloaded, status);
    if (unloaded < 0 || status < 0 || sceKernelDeleteSema(gate) < 0)
        retain("client cleanup", unloaded < 0 ? unloaded : status);
    shim = gate = -1;
    fprintf(log_file, "WORKER AUDIO CLOSED jobs=%u sequence=%u busy_retries=%u undelivered=%u quiescent=1\n",
            client.jobs, client.sequence, client.busy_retries, client.undelivered);
    fprintf(log_file, "MeP provider idle; retained until reboot\n");
    return 0;
}
