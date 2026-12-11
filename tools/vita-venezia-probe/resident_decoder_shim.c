#include <psp2/kernel/modulemgr.h>
#include "resident_decoder.h"

int module_start(SceSize size, const void *arguments)
{
    if (size != sizeof(VnzResidentDecoderCall *) || !arguments)
        return SCE_KERNEL_START_FAILED;
    VnzResidentDecoderCall *target = *(VnzResidentDecoderCall *const *) arguments;
    if (!target)
        return SCE_KERNEL_START_FAILED;
    *target = vnzResidentDecoder;
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
