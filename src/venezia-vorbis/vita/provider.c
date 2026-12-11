/* Resident module entry points. Applications supply paths through the loader. */
#include "worker.h"
#include <psp2kern/kernel/modulemgr.h>

extern const unsigned char vv_worker_image[];
extern const size_t vv_worker_image_bytes;

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;

    /* A null logger skips formatting and filesystem work during playback. */
    int result = vv_vita_worker_start(vv_worker_image, vv_worker_image_bytes, NULL);
    /* Positive means partial startup retained resources; keep the module alive. */
    return result < 0 ? SCE_KERNEL_START_FAILED : SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;

    /* Retain the module if the worker cannot prove its resources are idle. */
    return vv_vita_worker_stop() ? SCE_KERNEL_STOP_CANCEL : SCE_KERNEL_STOP_SUCCESS;
}
