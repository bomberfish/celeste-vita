/* Adapt the fixture harness to the versioned resident decoder protocol. */
#include <psp2/kernel/modulemgr.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <stdio.h>
#include <string.h>
#include "resident_decoder.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"

static SceUID client_module = -1;
static VnzResidentDecoderCall decoder_call;
static VnzResidentDecoderRequest request;
static uint64_t generation;
static FILE *log;

static int exchange(int expected, int trace)
{
    VnzResidentReply reply = {0};
    int result = decoder_call(&request, &reply);
    if (trace) {
        fprintf(log, "resident decoder op=%u result=%08x status=%d generation=%llu phase=%u owner=%08x\n",
                request.lease.operation, result, reply.status,
                (unsigned long long) reply.generation, reply.phase, reply.owner);
    }
    if (result || reply.magic != VNZ_RESIDENT_DECODER_MAGIC || reply.status != expected)
        return result ? result : -1;
    if (request.lease.operation == VNZ_RESIDENT_QUERY) {
        if (reply.phase != VNZ_LEASE_FREE)
            return -1;
        request.lease.observed_generation = reply.generation;
    } else {
        if (reply.owner != (uint32_t) sceKernelGetProcessId())
            return -1;
        if (request.lease.operation == VNZ_RESIDENT_ATTACH && expected == VNZ_LEASE_OK)
            generation = reply.generation;
        if (!generation || reply.generation != generation)
            return -1;
    }
    return 0;
}

int vnz_probe_session_bind(void)
{
    if (client_module >= 0)
        return -1;
    log = fopen(ROOT "resident-decoder-user.log", "a");
    if (!log)
        return -1;
    setvbuf(log, NULL, _IONBF, 0);
    void *target = &decoder_call;
    int status = 0;
    client_module = sceKernelLoadStartModule(ROOT "resident-decoder-client.suprx",
        sizeof(target), &target, 0, NULL, &status);
    if (client_module < 0 || status || !decoder_call)
        return -1;
    memset(&request, 0, sizeof(request));
    request.lease.magic = VNZ_RESIDENT_DECODER_MAGIC;
    request.lease.version = VNZ_RESIDENT_VERSION;
    request.lease.operation = VNZ_RESIDENT_QUERY;
    if (exchange(VNZ_LEASE_OK, 1))
        return -1;
    request.lease.operation = VNZ_RESIDENT_ATTACH;
    request.lease.nonce = (uint64_t) sceKernelGetSystemTimeWide() + 1;
    if (exchange(VNZ_LEASE_OK, 1) || exchange(VNZ_LEASE_CACHED, 1))
        return -1;
    // A foreign generation must be rejected before descriptor validation or RPC.
    request.lease.operation = VNZ_RESIDENT_EXECUTE;
    request.lease.generation = generation == UINT64_MAX ? generation - 1 : generation + 1;
    if (exchange(VNZ_LEASE_STALE, 1))
        return -1;
    request.lease.generation = generation;
    fprintf(log, "RESIDENT DECODER BOUND generation=%llu owner=%08x\n",
            (unsigned long long) generation, sceKernelGetProcessId());
    return 0;
}

int vnz_probe_session_test_busy(void)
{
    memset(&request.image, 0, sizeof(request.image));
    request.lease.operation = VNZ_RESIDENT_DETACH;
    return exchange(VNZ_LEASE_BUSY, 1);
}

int vnz_probe_session_call(const VnzProbeImage *image)
{
    if (!decoder_call || !image || !generation)
        return -1;
    request.lease.operation = VNZ_RESIDENT_EXECUTE;
    request.image = *image;
    return exchange(VNZ_LEASE_OK, 0);
}

int vnz_probe_session_unbind(void)
{
    if (client_module < 0)
        return 0;
    memset(&request.image, 0, sizeof(request.image));
    request.lease.operation = VNZ_RESIDENT_DETACH;
    if (exchange(VNZ_LEASE_OK, 1) || exchange(VNZ_LEASE_CACHED, 1))
        return -1;
    request.lease.operation = VNZ_RESIDENT_EXECUTE;
    if (exchange(VNZ_LEASE_STALE, 1))
        return -1;
    int status = 0;
    int result = sceKernelStopUnloadModule(client_module, 0, NULL, 0, NULL, &status);
    fprintf(log, "resident decoder shim unload=%08x stop=%08x\n", result, status);
    if (result < 0 || status < 0)
        return result < 0 ? result : status;
    fprintf(log, "RESIDENT DECODER DETACHED generation=%llu\n", (unsigned long long) generation);
    fclose(log);
    log = NULL;
    generation = 0;
    client_module = -1;
    decoder_call = NULL;
    return 0;
}
