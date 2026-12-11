/* Load/bind/unbind an idle short-call provider. Never invoke a media request. */
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>
#include "session.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

static int inspect(FILE *log, unsigned stage)
{
    SceUID module = taiLoadStartKernelModule(ROOT "provider-inspect.skprx",
                                            sizeof(stage), &stage, 0);
    fprintf(log, "inspector stage=%u load=%08x\n", stage, module);
    if (module < 0)
        return -1;
    int status = 0;
    int result = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
    fprintf(log, "inspector stage=%u unload=%08x stop=%08x\n", stage, result, status);
    return result < 0 || status < 0 ? -1 : 0;
}

#ifdef VV_PROVIDER_KERNEL_REAP
static int kernel_reap(FILE *log)
{
    unsigned expected = 0;
    FILE *file = fopen(ROOT "provider-reap-nid.txt", "r");
    if (!file)
        return -1;
    int parsed = fscanf(file, "%x", &expected);
    fclose(file);
    if (parsed != 1 || !expected)
        return -1;
    SceUID module = taiLoadStartKernelModule(ROOT "provider-reap.skprx",
                                            sizeof(expected), &expected, 0);
    fprintf(log, "idle kernel reaper load=%08x\n", module);
    if (module < 0)
        return -1;
    for (unsigned attempt = 0; attempt < 100; ++attempt) {
        sceKernelDelayThread(100000);
        file = fopen(ROOT "provider-reap.log", "r");
        if (!file)
            continue;
        char text[768] = {0};
        fread(text, 1, sizeof(text) - 1, file);
        fclose(file);
        if (!strstr(text, "KERNEL REAP FINISHED"))
            continue;
        int status = 0;
        int unloaded = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
        fprintf(log, "idle kernel reaper unload=%08x stop=%08x\n", unloaded, status);
        return unloaded < 0 || status < 0 ? -1 : 0;
    }
    fprintf(log, "RECOVERY REQUIRED: idle reaper did not finish\n");
    // The worker could still execute this module. Keep the process for recovery.
    for (;;)
        sceKernelDelayThread(1000000);
}
#endif

int main(void)
{
    FILE *log = fopen(ROOT "provider-lifetime.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    SceUID provider = taiLoadStartKernelModule(ROOT "smoke.skprx", 0, NULL, 0);
    fprintf(log, "idle provider load=%08x; no session or media calls\n", provider);
    int result = provider < 0 ? -1 : inspect(log, 1);
    if (!result) {
        int bound = vnz_probe_session_bind();
        fprintf(log, "idle shim bind=%08x\n", bound);
        result = bound < 0 ? -1 : inspect(log, 2);
        if (bound >= 0) {
            int unbound = vnz_probe_session_unbind();
            fprintf(log, "idle shim unbind=%08x\n", unbound);
            if (unbound < 0)
                result = -1;
        }
    }
    if (!result)
        result = inspect(log, 3);
    if (!result) {
        int status = 0;
        int unloaded = taiStopUnloadKernelModule(provider, 0, NULL, 0, NULL, &status);
        fprintf(log, "idle provider unload=%08x stop=%08x\n", unloaded, status);
        // Unload failure is the observation; no decoder allocation exists.
        result = inspect(log, 4);
    }
#ifdef VV_PROVIDER_KERNEL_REAP
    if (!result)
        result = kernel_reap(log);
    if (!result)
        result = inspect(log, 5);
#endif
    fprintf(log, "PROVIDER LIFETIME FINISHED result=%d; no MeP access\n", result);
    fclose(log);
    return result != 0;
}
