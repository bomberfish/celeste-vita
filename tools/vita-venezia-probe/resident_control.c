/* No-media control for successive processes sharing one resident provider. */
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/sysmem.h>
#include <psp2kern/kernel/threadmgr.h>
#include "resident_control.h"

static VnzResidentLease lease;
static SceUID gate = -1;

int vnzResidentControl(const VnzResidentRequest *user_request, VnzResidentReply *user_reply)
{
    if (gate < 0 || ksceKernelPollSema(gate, 1))
        return -1;
    VnzResidentRequest request;
    int result = ksceKernelCopyFromUser(&request, user_request, sizeof(request));
    if (result)
        goto finished;
    if (request.magic != VNZ_RESIDENT_MAGIC || request.version != VNZ_RESIDENT_VERSION || request.reserved) {
        result = -1;
        goto finished;
    }
    uint32_t owner = (uint32_t) ksceKernelGetProcessId();
    uint64_t generation = 0;
    int status;
    switch (request.operation) {
    case VNZ_RESIDENT_QUERY:
        status = VNZ_LEASE_OK;
        break;
    case VNZ_RESIDENT_ATTACH:
        status = vnz_lease_attach(&lease, owner, request.observed_generation,
                                  request.nonce, 1, &generation);
        break;
    case VNZ_RESIDENT_CHECK:
        status = vnz_lease_check(&lease, owner, request.generation);
        break;
    case VNZ_RESIDENT_DETACH:
        status = vnz_lease_detach(&lease, owner, request.generation, 1);
        break;
    default:
        status = VNZ_LEASE_INVALID;
        break;
    }
    // Quiescence above is true only because this control has no decoder,
    // mapping or pending native operation. Real transport must prove it.
    VnzResidentReply reply = {
        .magic = VNZ_RESIDENT_MAGIC, .status = status,
        .phase = lease.phase, .owner = lease.owner, .generation = lease.generation
    };
    result = ksceKernelCopyToUser(user_reply, &reply, sizeof(reply));
finished:
    if (ksceKernelSignalSema(gate, 1) < 0)
        return -1;
    return result;
}

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    gate = ksceKernelCreateSema("VnzResidentControl", 0, 1, 1, NULL);
    return gate < 0 ? SCE_KERNEL_START_FAILED : SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    if (gate < 0 || ksceKernelPollSema(gate, 1))
        return SCE_KERNEL_STOP_CANCEL;
    if (lease.phase != VNZ_LEASE_FREE || ksceKernelDeleteSema(gate) < 0) {
        ksceKernelSignalSema(gate, 1);
        return SCE_KERNEL_STOP_CANCEL;
    }
    gate = -1;
    return SCE_KERNEL_STOP_SUCCESS;
}
