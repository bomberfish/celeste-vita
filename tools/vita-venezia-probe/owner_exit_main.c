#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <stdint.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
#ifdef VV_EXIT_COLLECT
    FILE *log = fopen(ROOT "owner-exit-collect-user.log", "w");
    if (!log)
        return 1;
    SceUID module = taiLoadStartKernelModule(ROOT "owner-exit-collect.skprx", 0, NULL, 0);
    int status = -1;
    int result = module < 0 ? module :
        taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
    fprintf(log, "EXIT COLLECTOR FINISHED load=%08x unload=%08x stop=%08x\n", module, result, status);
    fclose(log);
    return result < 0 || status < 0;
#else
    unsigned mode = 0;
    FILE *config = fopen(ROOT "owner-exit-mode.txt", "r");
    if (!config)
        return 1;
    int parsed = fscanf(config, "%u", &mode);
    fclose(config);
    if (parsed != 1 || mode > 1)
        return 1;
    FILE *log = fopen(ROOT "owner-exit-user.log", "w");
    if (!log)
        return 1;
#ifdef VV_EXIT_MAP
    SceUID block = sceKernelAllocMemBlock("VnzExitSentinel",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, 0x40000, NULL);
#else
    SceUID block = sceKernelAllocMemBlock("VnzExitSentinel",
        SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 0x1000, NULL);
#endif
    uint32_t *sentinel = NULL;
    if (block < 0 || sceKernelGetMemBlockBase(block, (void **) &sentinel) < 0) {
        fclose(log);
        return 1;
    }
    *sentinel = 0x564e5a45;
    SceUID module = taiLoadStartKernelModule(ROOT "owner-exit.skprx",
                                            sizeof(sentinel), &sentinel, 0);
    fprintf(log, "OWNER EXIT READY mode=%u module=%08x; no media access\n", mode, module);
    fclose(log);
    if (module < 0)
        return 1;
    // Keep the sentinel allocated so the callbacks can observe teardown order.
    if (!mode) {
        sceKernelDelayThread(3000000);
        sceKernelExitProcess(0);
    }
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
    }
#endif
}
