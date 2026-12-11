#include "worker_api.h"
#include <psp2/kernel/modulemgr.h>

int module_start(SceSize size, const void *arguments)
{
    if (size != sizeof(vv_vita_worker_call *) || !arguments)
        return SCE_KERNEL_START_FAILED;
    vv_vita_worker_call *target = *(vv_vita_worker_call *const *) arguments;
    if (!target)
        return SCE_KERNEL_START_FAILED;
    *target = vvVitaWorkerV1;
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
