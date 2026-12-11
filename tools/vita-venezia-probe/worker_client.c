/* FMOD/fixture harness adapter for the reusable synchronous convenience client.
 * Module paths and Vita waits belong here, outside the packet/worker library. */
#include "client.h"
#include "mailbox_client.h"
#ifdef VV_WORKER_AUTOLOAD
#include "modules.h"
#endif
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"

static vv_vita_client client;
static SceUID gate = -1, shim = -1;
static FILE *log_file;
#ifdef VV_WORKER_AUTOLOAD
static vv_vita_modules modules;
#endif

static void retain(const char *operation, int result)
{
    fprintf(log_file, "WORKER AUDIO RECOVERY REQUIRED operation=%s result=%08x\n", operation, result);
    fflush(log_file);
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
    }
}

static int wait_once(void *context)
{
    (void) context;
    int result = sceKernelDelayThread(1000);
    return (unsigned) result == 0x8002802d ? 0 : result;
}

int vnz_probe_mailbox_start(FILE *log)
{
    if (!log || gate >= 0 || client.bound)
        return -1;
    log_file = log;
    gate = sceKernelCreateSema("VvAudioClient", 0, 1, 1, NULL);
    if (gate < 0)
        return -1;
    vv_vita_worker_call call = NULL;
#ifdef VV_WORKER_AUTOLOAD
    int loaded = vv_vita_modules_open(&modules, ROOT "worker-provider.skprx",
        ROOT "worker-client.suprx");
    fprintf(log_file, "worker audio autoload result=%08x discovery=%08x loaded=%u "
            "provider=%08x shim=%08x status=%08x\n", loaded, modules.discovery,
            modules.provider_loaded, modules.provider, modules.shim, modules.start_status);
    if (loaded)
        retain("module binding", loaded);
    call = modules.call;
    shim = modules.shim;
#else
    SceUID provider = taiLoadStartKernelModule(ROOT "worker-provider.skprx", 0, NULL, 0);
    fprintf(log_file, "worker audio provider=%08x\n", provider);
    if (provider < 0)
        retain("provider", provider);
    void *target = &call;
    int status = 0;
    shim = sceKernelLoadStartModule(ROOT "worker-client.suprx",
        sizeof(target), &target, 0, NULL, &status);
    fprintf(log_file, "worker audio shim=%08x status=%08x\n", shim, status);
    if (shim < 0 || status || !call)
        retain("shim", shim < 0 ? shim : status);
#endif
    int opened = vv_vita_client_open(&client, call, wait_once, NULL,
                                      sceKernelGetSystemTimeWide() + 1);
    if (opened)
        retain("open", opened);
    fprintf(log_file, "WORKER AUDIO READY generation=%llu\n", (unsigned long long) client.generation);
    return 0;
}

int vnz_probe_mailbox_job(const void *request, size_t bytes, int16_t *pcm,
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
    if (client.failed)
        retain("job", result);
    if (sceKernelSignalSema(gate, 1))
        retain("gate", -1);
    return result;
}

int vnz_probe_mailbox_stop(void)
{
    if (gate < 0)
        return 0;
    // The harness calls this only after FMOD has joined its file callbacks.
    int result = vv_vita_client_close(&client);
    if (result)
        retain("close", result);
    int status = 0;
#ifdef VV_WORKER_AUTOLOAD
    int unloaded = vv_vita_modules_close(&modules);
#else
    int unloaded = sceKernelStopUnloadModule(shim, 0, NULL, 0, NULL, &status);
#endif
    fprintf(log_file, "worker audio shim unload=%08x stop=%08x\n", unloaded, status);
    if (unloaded < 0 || status < 0 || sceKernelDeleteSema(gate) < 0)
        retain("client cleanup", unloaded < 0 ? unloaded : status);
    shim = gate = -1;
    fprintf(log_file, "WORKER AUDIO CLOSED jobs=%u sequence=%u busy_retries=%u undelivered=%u quiescent=1\n",
            client.jobs, client.sequence, client.busy_retries, client.undelivered);
    fprintf(log_file, "MeP provider idle; retained until reboot\n");
    return 0;
}
