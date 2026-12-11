/* Link the kernel syscall only after its provider has been loaded. */
#include <psp2/kernel/modulemgr.h>
#include "session.h"

int module_start(SceSize size, const void *arguments)
{
    typedef int (*SessionCall)(const VnzProbeImage *);
    if (size != sizeof(SessionCall *) || !arguments)
        return SCE_KERNEL_START_FAILED;
    SessionCall *target = *(SessionCall *const *) arguments;
    if (!target)
        return SCE_KERNEL_START_FAILED;
    *target = vnzProbeRunSession;
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    return SCE_KERNEL_STOP_SUCCESS;
}
