/* Standalone capability probe. Does not load Celeste or open its saves/banks. */
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"

int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
    sceIoMkdir(ROOT, 0777);
    FILE *log = fopen(ROOT "probe.log", "w");
    if (!log)
        return 1;
    SceKernelFwInfo firmware = { .size = sizeof(firmware) };
    int result = sceKernelGetSystemSwVersion(&firmware);
    fprintf(log, "firmware query=%08x version=%08x\n", result, firmware.version);
    fflush(log);

    SceUID module = taiLoadStartKernelModule(ROOT "capabilities.skprx", 0, NULL, 0);
    fprintf(log, "capability module=%08x\n", module);
    fflush(log);
    if (module >= 0) {
        int status = 0;
        result = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
        fprintf(log, "unload=%08x stop=%08x\n", result, status);
    }
    fprintf(log, "PROBE FINISHED\n");
    fclose(log);
    return 0;
}
