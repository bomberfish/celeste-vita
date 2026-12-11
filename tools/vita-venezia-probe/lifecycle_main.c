/* Compare normal idle timers with an explicit display/suspend power tick. */
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <unistd.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
    unsigned seconds = 120, tick = 0;
    FILE *config = fopen(ROOT "lifecycle.txt", "r");
    if (!config)
        return 1;
    int parsed = fscanf(config, "%u %u", &seconds, &tick);
    fclose(config);
    if (parsed != 2 || seconds < 1 || seconds > 240 || tick > 1)
        return 1;
    FILE *log = fopen(ROOT "lifecycle-user.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
#ifdef VV_PROBE_APPUTIL
    int utility = sceSysmoduleLoadModule(SCE_SYSMODULE_APPUTIL);
    fprintf(log, "apputil load=%08x\n", utility);
    if (utility >= 0) {
        SceAppUtilInitParam init = {0};
        SceAppUtilBootParam boot = {0};
        utility = sceAppUtilInit(&init, &boot);
        fprintf(log, "apputil init=%08x\n", utility);
    }
    if (utility < 0) {
        fclose(log);
        return 1;
    }
#endif
#ifdef VV_PROBE_VISIBLE
    // Give AppMgr a real app frame before exercising display suspension.
    SceUID display = sceKernelAllocMemBlock("VnzLifecycleDisplay",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 0x200000, NULL);
    unsigned *pixels = NULL;
    if (display < 0 || sceKernelGetMemBlockBase(display, (void **) &pixels) < 0) {
        fclose(log);
        return 1;
    }
    for (unsigned y = 0; y < 544; ++y) {
        for (unsigned x = 0; x < 960; ++x)
            pixels[y * 960 + x] = y < 32 ? 0xff38beed : 0xff2d241a;
    }
    SceDisplayFrameBuf frame = {
        .size = sizeof(frame), .base = pixels, .pitch = 960,
        .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, .width = 960, .height = 544
    };
    int presented = sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME);
    fprintf(log, "display frame=%08x block=%08x\n", presented, display);
    if (presented < 0) {
        fclose(log);
        return 1;
    }
    sceDisplayWaitVblankStart();
#endif
    SceUID module = taiLoadStartKernelModule(ROOT "lifecycle.skprx", 0, NULL, 0);
    fprintf(log, "observer module=%08x seconds=%u tick_all=%u\n", module, seconds, tick);
    if (module < 0) {
        fclose(log);
        return 1;
    }
    SceInt64 started = sceKernelGetSystemTimeWide();
    SceInt64 deadline = started + (SceInt64) seconds * 1000000;
    int failed = 0;
#ifdef VV_PROBE_LIVEAREA_URI
    int requested_livearea = 0;
#endif
    do {
#ifdef VV_PROBE_LIVEAREA_URI
        if (!requested_livearea && sceKernelGetSystemTimeWide() - started >= 5000000) {
            requested_livearea = 1;
            fprintf(log, "livearea URI request begin\n");
            int opened = sceAppMgrLaunchAppByUri(0, "psgm:open?titleid=VNZP00001");
            fprintf(log, "livearea URI request=%08x\n", opened);
            if (opened < 0) {
                failed = 1;
                break;
            }
        }
#endif
        int power = tick ? sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT) : 0;
        int delayed = sceKernelDelayThread(1000000);
        fprintf(log, "elapsed_us=%llu tick=%08x delay=%08x\n",
                (unsigned long long) (sceKernelGetSystemTimeWide() - started), power, delayed);
        if (power < 0 || delayed < 0) {
            failed = 1;
            break;
        }
    } while (sceKernelGetSystemTimeWide() < deadline);
    int status = 0;
    int unloaded = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
    fprintf(log, "observer unload=%08x stop=%08x\n", unloaded, status);
    if (unloaded < 0 || status < 0) {
        fprintf(log, "RECOVERY REQUIRED: observer callback remains registered\n");
        fsync(fileno(log));
        for (;;)
            sceKernelDelayThread(1000000);
    }
#ifdef VV_PROBE_APPUTIL
    int shutdown = sceAppUtilShutdown();
    int unloaded_utility = sceSysmoduleUnloadModule(SCE_SYSMODULE_APPUTIL);
    fprintf(log, "apputil shutdown=%08x unload=%08x\n", shutdown, unloaded_utility);
    if (shutdown < 0 || unloaded_utility < 0)
        failed = 1;
#endif
    fprintf(log, "LIFECYCLE FINISHED result=%d\n", failed);
    fclose(log);
    return failed;
}
