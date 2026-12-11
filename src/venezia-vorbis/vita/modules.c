#include "modules.h"
#include <psp2/kernel/error.h>
#include <psp2/kernel/modulemgr.h>
#include <taihen.h>

static int bind_shim(vv_vita_modules *modules, const char *path)
{
    void *target = &modules->call;
    modules->start_status = 0;
    modules->shim = sceKernelLoadStartModule(path, sizeof(target), &target,
        0, NULL, &modules->start_status);
    if (modules->shim < 0)
        return modules->shim;
    if (modules->start_status != SCE_KERNEL_START_SUCCESS || !modules->call)
        return VV_VITA_CALL_INVALID;
    modules->bound = 1;
    return 0;
}

int vv_vita_modules_open(vv_vita_modules *modules, const char *provider_path,
                         const char *shim_path)
{
    if (!modules || !provider_path || !shim_path || modules->attempted)
        return VV_VITA_CALL_INVALID;
    modules->attempted = 1;
    modules->provider = -1;

    // Resolving the versioned import is also the resident-provider lookup.
    int result = bind_shim(modules, shim_path);
    modules->discovery = result;
    if ((uint32_t) result != SCE_KERNEL_ERROR_MODULEMGR_NO_LIB)
        return result;

    modules->provider = taiLoadStartKernelModule(provider_path, 0, NULL, 0);
    if (modules->provider < 0)
        return modules->provider;
    modules->provider_loaded = 1;
    return bind_shim(modules, shim_path);
}

int vv_vita_modules_close(vv_vita_modules *modules)
{
    if (!modules || !modules->bound)
        return VV_VITA_CALL_INVALID;
    int status = 0;
    int result = sceKernelStopUnloadModule(modules->shim, 0, NULL, 0, NULL, &status);
    if (result < 0 || status != SCE_KERNEL_STOP_SUCCESS)
        return result < 0 ? result : VV_VITA_CALL_INVALID;
    modules->bound = 0;
    modules->call = NULL;
    modules->shim = -1;
    return 0;
}
