#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

int main(void)
{
    FILE *input = fopen(ROOT "reap-nid.txt", "r");
    unsigned nid = 0;
    if (!input)
        return 1;
    int parsed = fscanf(input, "%x", &nid);
    fclose(input);
    if (parsed != 1 || !nid)
        return 1;
    FILE *log = fopen(ROOT "reap-user.log", "w");
    if (!log)
        return 1;
    SceUID module = taiLoadStartKernelModule(ROOT "session-reap.skprx", sizeof(nid), &nid, 0);
    fprintf(log, "reaper module=%08x\n", module);
    if (module >= 0) {
        int status = 0;
        int result = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
        fprintf(log, "reaper unload=%08x stop=%08x\n", result, status);
    }
    fprintf(log, "REAPER FINISHED\n");
    fclose(log);
    return 0;
}
