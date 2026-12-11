/* Synchronous convenience client over the asynchronous worker protocol.
 * Serialize calls on one instance. The platform owns module loading and waits. */
#ifndef VV_VITA_CLIENT_H
#define VV_VITA_CLIENT_H

#include "worker_api.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Wait approximately 1 ms. Returning nonzero abandons further client calls;
 * the resident worker still owns and completes any accepted request. */
typedef int (*vv_vita_client_wait)(void *context);

typedef struct {
    vv_vita_worker_call call;
    vv_vita_client_wait wait;
    void *wait_context;
    uint64_t generation;
    uint32_t sequence, call_id;
    unsigned bound, opened, failed, pending_output, wait_budget;
    uint32_t jobs, busy_retries, undelivered;
} vv_vita_client;

#define VV_VITA_CLIENT_FAILED (-10)

/* Initialize the instance to zero before its first open. The nonce must be
 * nonzero and unique to this attachment. A failed transport must not be reset
 * in place: its final request may still belong to the kernel worker. */
int vv_vita_client_open(vv_vita_client *client, vv_vita_worker_call call,
                        vv_vita_client_wait wait, void *context, uint64_t nonce);

/* Zero means successful transport. Ordinary codec failures stay in reply.
 * Request/output memory need only outlive this call. Engine failures and
 * protocol errors are negative; inspect client->failed before further use.
 * VV_NEED_OUTPUT means decoding completed but the caller's buffer is too small.
 * Read the cached result before submitting another job, or close to discard it. */
int vv_vita_client_job(vv_vita_client *client, const void *request, size_t bytes,
                       int16_t *pcm, size_t capacity, vv_job_reply *reply);
int vv_vita_client_read(vv_vita_client *client, int16_t *pcm, size_t capacity,
                        vv_job_reply *reply);
int vv_vita_client_close(vv_vita_client *client);

#ifdef __cplusplus
}
#endif

#endif
