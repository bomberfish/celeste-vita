/* User-side binding for the resident worker. Paths belong to the application. */
#ifndef VV_VITA_MODULES_H
#define VV_VITA_MODULES_H

#include "worker_api.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    vv_vita_worker_call call;
    int32_t shim, provider, discovery, start_status;
    unsigned attempted, bound, provider_loaded;
} vv_vita_modules;

/* Start with a zeroed instance. A missing import library permits loading the
 * provider; other failures never trigger a provider load. No lease is opened.
 * The provider path must resolve in kernel context: use sceAppMgrGetRawPath
 * for packaged app0: files. The user shim may use app0: directly.
 * On an ambiguous module failure, preserve the instance until process exit.
 * The resident provider is never unloaded by this adapter. */
int vv_vita_modules_open(vv_vita_modules *modules, const char *provider_path,
                         const char *shim_path);

/* Join every caller and close/detach its worker lease before unbinding. */
int vv_vita_modules_close(vv_vita_modules *modules);

#ifdef __cplusplus
}
#endif

#endif
