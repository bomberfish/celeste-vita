#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include "resident_control.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 2 * 1024 * 1024;

static int check(FILE *log, VnzResidentCall call, VnzResidentRequest *request,
                  VnzResidentReply *reply, int expected)
{
    int result = call(request, reply);
    fprintf(log, "resident op=%u result=%08x status=%d generation=%llu phase=%u owner=%08x\n",
            request->operation, result, reply->status, (unsigned long long) reply->generation,
            reply->phase, reply->owner);
    return result || reply->magic != VNZ_RESIDENT_MAGIC || reply->status != expected ? -1 : 0;
}

int main(void)
{
    unsigned attach_existing = 0;
    FILE *config = fopen(ROOT "resident-existing.txt", "r");
    if (!config)
        return 1;
    int parsed = fscanf(config, "%u", &attach_existing);
    fclose(config);
    if (parsed != 1 || attach_existing > 1)
        return 1;
    FILE *log = fopen(ROOT "resident-user.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    fprintf(log, "RESIDENT CONTROL existing=%u pid=%08x; no media access\n",
            attach_existing, sceKernelGetProcessId());
    if (!attach_existing) {
        SceUID provider = taiLoadStartKernelModule(ROOT "resident-control.skprx", 0, NULL, 0);
        fprintf(log, "resident provider load=%08x\n", provider);
        if (provider < 0) {
            fclose(log);
            return 1;
        }
    }
    VnzResidentCall call = NULL;
    void *target = &call;
    int status = 0;
    SceUID shim = sceKernelLoadStartModule(ROOT "resident-client.suprx", sizeof(target),
                                          &target, 0, NULL, &status);
    fprintf(log, "resident shim load=%08x start=%08x\n", shim, status);
    int result = shim < 0 || status || !call ? -1 : 0;
    VnzResidentRequest request = {
        .magic = VNZ_RESIDENT_MAGIC, .version = VNZ_RESIDENT_VERSION,
        .operation = VNZ_RESIDENT_QUERY
    };
    VnzResidentReply reply = {0};
    if (!result)
        result = check(log, call, &request, &reply, VNZ_LEASE_OK);
    if (!result && reply.phase != VNZ_LEASE_FREE)
        result = -1;
    request.operation = VNZ_RESIDENT_ATTACH;
    request.observed_generation = reply.generation;
    request.nonce = (uint64_t) sceKernelGetSystemTimeWide() + 1;
    if (!result)
        result = check(log, call, &request, &reply, VNZ_LEASE_OK);
    uint64_t generation = reply.generation;
    if (!result)
        result = check(log, call, &request, &reply, VNZ_LEASE_CACHED);
    request.operation = VNZ_RESIDENT_CHECK;
    request.generation = generation;
    if (!result)
        result = check(log, call, &request, &reply, VNZ_LEASE_OK);
    request.operation = VNZ_RESIDENT_DETACH;
    if (!result)
        result = check(log, call, &request, &reply, VNZ_LEASE_OK);
    if (!result)
        result = check(log, call, &request, &reply, VNZ_LEASE_CACHED);
    request.operation = VNZ_RESIDENT_ATTACH;
    if (!result)
        result = check(log, call, &request, &reply, VNZ_LEASE_STALE);
    if (shim >= 0) {
        status = 0;
        int unloaded = sceKernelStopUnloadModule(shim, 0, NULL, 0, NULL, &status);
        fprintf(log, "resident shim unload=%08x stop=%08x\n", unloaded, status);
        if (unloaded < 0 || status < 0)
            result = -1;
    }
    fprintf(log, "RESIDENT CONTROL FINISHED result=%d generation=%llu; provider retained\n",
            result, (unsigned long long) generation);
    fclose(log);
    sceKernelExitProcess(result != 0);
    return result != 0;
}
