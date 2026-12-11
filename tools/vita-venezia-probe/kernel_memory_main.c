#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
    FILE *log = fopen(ROOT "kernel-memory-user.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    SceUID module = taiLoadStartKernelModule(ROOT "kernel-memory.skprx", 0, NULL, 0);
    fprintf(log, "kernel memory module=%08x\n", module);
    if (module < 0) {
        fclose(log);
        return 1;
    }
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
        char buffer[2048] = {0};
        FILE *file = fopen(ROOT "kernel-memory.log", "r");
        if (!file)
            continue;
        fread(buffer, 1, sizeof(buffer) - 1, file);
        fclose(file);
        if (strstr(buffer, "KERNEL MEMORY FINISHED result=0"))
            break;
        if (strstr(buffer, "RECOVERY REQUIRED")) {
            fprintf(log, "RECOVERY REQUIRED: retaining kernel memory control\n");
            for (;;)
                sceKernelDelayThread(1000000);
        }
    }
    int status = 0;
    int unloaded = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
    fprintf(log, "kernel memory unload=%08x stop=%08x\n", unloaded, status);
    int failed = unloaded < 0 || status < 0;
    fprintf(log, "KERNEL MEMORY USER FINISHED result=%d\n", failed);
    fclose(log);
    return failed;
}
