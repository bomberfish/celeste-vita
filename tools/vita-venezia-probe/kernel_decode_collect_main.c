#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <string.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
    FILE *log = fopen(ROOT "kernel-decode-collect-user.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    SceUID module = taiLoadStartKernelModule(ROOT "kernel-decode-collect.skprx", 0, NULL, 0);
    fprintf(log, "kernel decode collector module=%08x\n", module);
    if (module < 0) {
        fclose(log);
        return 1;
    }
    int status = -1;
    int unloaded = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
    fprintf(log, "kernel decode collector unload=%08x stop=%08x\n", unloaded, status);
    int failed = unloaded < 0 || status < 0;
    char buffer[256] = {0};
    FILE *file = fopen(ROOT "kernel-decode-collect.log", "r");
    if (file) {
        fread(buffer, 1, sizeof(buffer) - 1, file);
        fclose(file);
    }
    failed |= strstr(buffer, "KERNEL DECODE COLLECT query=00000000 unload=00000000 stop=00000000") == NULL;
    fprintf(log, "KERNEL DECODE COLLECTOR FINISHED result=%d\n", failed);
    fclose(log);
    return failed;
}
