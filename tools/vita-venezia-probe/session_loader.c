#include <psp2/kernel/modulemgr.h>
#include "session.h"

static SceUID client_module = -1;
static int (*session_call)(const VnzProbeImage *);

int vnz_probe_session_bind(void)
{
    if (client_module >= 0)
        return -1;
    session_call = NULL;
    void *target = &session_call;
    int status = 0;
    client_module = sceKernelLoadStartModule(
        "ux0:data/Celeste/venezia-probe/session-client.suprx",
        sizeof(target), &target, 0, NULL, &status);
    return client_module < 0 ? client_module : (status || !session_call ? -1 : 0);
}

int vnz_probe_session_call(const VnzProbeImage *image)
{
    return session_call ? session_call(image) : -1;
}

int vnz_probe_session_unbind(void)
{
    if (client_module < 0)
        return 0;
    int status = 0;
    int result = sceKernelStopUnloadModule(client_module, 0, NULL, 0, NULL, &status);
    if (result < 0 || status < 0)
        return result < 0 ? result : status;
    client_module = -1;
    session_call = NULL;
    return 0;
}
