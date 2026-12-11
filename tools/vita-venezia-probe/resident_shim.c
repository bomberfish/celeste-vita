#include <psp2/kernel/modulemgr.h>
#include "resident_control.h"

int module_start(SceSize size, const void *arguments)
{
    if (size != sizeof(VnzResidentCall *) || !arguments)
        return SCE_KERNEL_START_FAILED;
    VnzResidentCall *target = *(VnzResidentCall *const *) arguments;
    if (!target)
        return SCE_KERNEL_START_FAILED;
    *target = vnzResidentControl;
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
