/* Isolate module lifetime from decoding and long custom syscalls. */
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "session.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

static void retain_process(FILE *log, const char *reason)
{
    fprintf(log, "RECOVERY REQUIRED: %s\n", reason);
    fsync(fileno(log));
    for (;;)
        sceKernelDelayThread(1000000);
}

int main(void)
{
    unsigned stage = 0, seconds = 70, tick = 0;
    FILE *config = fopen(ROOT "suspend-control.txt", "r");
    if (!config)
        return 1;
    int parsed = fscanf(config, "%u %u %u", &stage, &seconds, &tick);
    fclose(config);
    if (parsed != 3 || stage > 4 || seconds < 1 || seconds > 240 || tick > 1)
        return 1;

    FILE *log = fopen(ROOT "lifecycle-user.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    fprintf(log, "MODULE CONTROL stage=%u seconds=%u tick_all=%u\n", stage, seconds, tick);

    SceUID observer = taiLoadStartKernelModule(ROOT "lifecycle.skprx", 0, NULL, 0);
    fprintf(log, "observer module=%08x\n", observer);
    if (observer < 0) {
        fclose(log);
        return 1;
    }

    SceUID block = -1;
    int bound = 0;
    if (stage >= 1) {
        // The host must supply the wait-only bridge with its delay omitted.
        SceUID provider = taiLoadStartKernelModule(ROOT "smoke.skprx", 0, NULL, 0);
        fprintf(log, "provider loaded=%08x\n", provider);
        if (provider < 0)
            retain_process(log, "provider did not load");
    }
    if (stage >= 2) {
        int result = vnz_probe_session_bind();
        fprintf(log, "session shim loaded=%08x\n", result);
        if (result < 0)
            retain_process(log, "shim did not load");
        bound = 1;
    }
    if (stage >= 3) {
        VnzProbeImage request = {.size = 0x40000, .repeats = 1};
        block = sceKernelAllocMemBlock("VnzSuspendControl",
                                       SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                       request.size, NULL);
        if (block < 0 || sceKernelGetMemBlockBase(block, &request.image) < 0)
            retain_process(log, "control allocation failed");
        memset(request.image, 0, request.size);
        int result = vnz_probe_session_call(&request);
        unsigned completed = *(unsigned *) ((char *) request.image + 0x3fff0);
        fprintf(log, "session syscall returned=%08x completed=%u\n", result, completed);
        if (result != 0 || completed != 1)
            retain_process(log, "short control call did not complete");
    }
    if (stage == 4) {
        int result = vnz_probe_session_unbind();
        fprintf(log, "session shim unloaded before wait=%08x\n", result);
        if (result < 0)
            retain_process(log, "shim did not unload before wait");
        bound = 0;
    }

    SceInt64 started = sceKernelGetSystemTimeWide();
    SceInt64 deadline = started + (SceInt64) seconds * 1000000;
    fprintf(log, "MODULE CONTROL WAITING\n");
    do {
        int power = tick ? sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT) : 0;
        int delayed = sceKernelDelayThread(1000000);
        fprintf(log, "elapsed_us=%llu tick=%08x delay=%08x\n",
                (unsigned long long) (sceKernelGetSystemTimeWide() - started), power, delayed);
        if (power < 0 || delayed < 0)
            retain_process(log, "ordinary user wait failed");
    } while (sceKernelGetSystemTimeWide() < deadline);

    if (bound) {
        int result = vnz_probe_session_unbind();
        fprintf(log, "session shim unloaded=%08x\n", result);
        if (result < 0)
            retain_process(log, "shim did not unload after wait");
    }
    if (block >= 0 && sceKernelFreeMemBlock(block) < 0)
        retain_process(log, "control allocation did not free");
    int status = 0;
    int unloaded = taiStopUnloadKernelModule(observer, 0, NULL, 0, NULL, &status);
    fprintf(log, "observer unload=%08x stop=%08x\n", unloaded, status);
    if (unloaded < 0 || status < 0)
        retain_process(log, "observer remains registered");
    if (stage >= 1)
        fprintf(log, "Provider idle; retained until reboot\n");
    fprintf(log, "LIFECYCLE FINISHED result=0\n");
    fclose(log);
    return 0;
}
