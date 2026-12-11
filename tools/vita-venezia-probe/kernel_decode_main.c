#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
    FILE *log = fopen(ROOT "kernel-decode-user.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    SceUID module = taiLoadStartKernelModule(ROOT "kernel-decode.skprx", 0, NULL, 0);
    fprintf(log, "kernel decode module=%08x\n", module);
    if (module < 0) {
        fclose(log);
        return 1;
    }
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
        char buffer[4096] = {0};
        FILE *file = fopen(ROOT "kernel-decode.log", "r");
        if (!file)
            continue;
        // Replays can produce longer logs; completion is always at the end.
        if (!fseek(file, 0, SEEK_END)) {
            long length = ftell(file);
            fseek(file, length > (long) sizeof(buffer) - 1 ?
                  length - (long) sizeof(buffer) + 1 : 0, SEEK_SET);
        }
        fread(buffer, 1, sizeof(buffer) - 1, file);
        fclose(file);
        if (strstr(buffer, "KERNEL DECODE FINISHED result=0"))
            break;
        if (strstr(buffer, "RECOVERY REQUIRED")) {
            fprintf(log, "RECOVERY REQUIRED: retaining kernel decode control\n");
            for (;;)
                sceKernelDelayThread(1000000);
        }
    }
    int status = 0;
    int unloaded = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
    fprintf(log, "kernel decode unload=%08x stop=%08x\n", unloaded, status);
    int failed = unloaded < 0 || status < 0;
    fprintf(log, "KERNEL DECODE USER FINISHED result=%d\n", failed);
    fclose(log);
    return failed;
}
