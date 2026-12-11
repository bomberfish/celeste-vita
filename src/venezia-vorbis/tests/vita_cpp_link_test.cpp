/* Link a C++ application against the actual C client and loader objects.
 * Invalid requests exercise their public entry points without device I/O. */
#include "client.h"
#include "modules.h"

int main()
{
    vv_vita_client client = {};
    vv_vita_modules modules = {};
    vv_job_reply reply = {};

    if (vv_vita_client_open(&client, nullptr, nullptr, nullptr, 0) >= 0 ||
        vv_vita_client_job(&client, nullptr, 0, nullptr, 0, &reply) >= 0 ||
        vv_vita_client_read(&client, nullptr, 0, &reply) >= 0 ||
        vv_vita_client_close(&client) >= 0)
        return 1;
    if (vv_vita_modules_open(&modules, nullptr, nullptr) != VV_VITA_CALL_INVALID ||
        vv_vita_modules_close(&modules) != VV_VITA_CALL_INVALID)
        return 2;
    return 0;
}
