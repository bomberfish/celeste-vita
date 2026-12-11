/* Versioned, bounded syscall ABI. Addresses below are used only during the
 * current call; the worker never retains or writes asynchronously to them. */
#ifndef VV_VITA_WORKER_API_H
#define VV_VITA_WORKER_API_H

#include "vnz_vorbis_jobs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VV_VITA_WORKER_MAGIC 0x56575731u
#define VV_VITA_WORKER_VERSION 1u

/* Use native error values at the syscall boundary. Vita translates small
 * negative returns (for example, -2 arrives as 0xbffffffe). Payload statuses
 * below are copied bytes and retain their portable values. */
#define VV_VITA_CALL_BUSY ((int32_t) 0x80570001u)
#define VV_VITA_CALL_INVALID ((int32_t) 0x80570002u)
#define VV_VITA_CALL_RECOVERY ((int32_t) 0x80570003u)

enum {
    VV_VITA_QUERY = 1,
    VV_VITA_ATTACH,
    VV_VITA_SUBMIT,
    VV_VITA_POLL,
    VV_VITA_DETACH
};

enum {
    VV_VITA_OPEN = 1,
    VV_VITA_JOB,
    VV_VITA_CLOSE
};

enum {
    VV_VITA_UNBOUND,
    VV_VITA_IDLE,
    VV_VITA_QUEUED,
    VV_VITA_RUNNING,
    VV_VITA_READY,
    VV_VITA_ABANDONED,
    VV_VITA_FAILED
};

enum {
    VV_VITA_OK = 0,
    VV_VITA_PENDING = 1,
    VV_VITA_CACHED = 2,
    VV_VITA_INVALID = -1,
    VV_VITA_BUSY = -2,
    VV_VITA_STALE = -3,
    VV_VITA_RECOVERY = -4,
    VV_VITA_EXHAUSTED = -5
};

typedef struct {
    uint32_t magic, version, command, call_id;
    uint64_t observed_generation, nonce, generation;
    uint32_t sequence, operation;
    uint32_t input_address, input_bytes, output_address, output_capacity;
} vv_vita_worker_request;

typedef struct {
    uint32_t magic;
    int32_t status;
    uint32_t phase, owner;
    uint64_t generation;
    uint32_t sequence, operation;
    int32_t result;
    uint32_t pcm_bytes;
    vv_job_reply codec;
    uint32_t quiescent, completed, reclaimed, call_id;
} vv_vita_worker_reply;

typedef char vv_vita_worker_request_size[sizeof(vv_vita_worker_request) == 64 ? 1 : -1];
typedef char vv_vita_worker_reply_size[sizeof(vv_vita_worker_reply) == 80 ? 1 : -1];

/* Give each logical call a nonzero ID and retry with that same ID. A return of
 * zero alone is insufficient: require matching magic and the echoed call_id.
 * Clear the reply magic before calling to detect a return without delivery.
 * A negative syscall return means no reply was delivered. CALL_BUSY is retryable.
 * A delivered CACHED reply holds the engine result and ordinary codec status
 * separately. Repeating SUBMIT must preserve every byte of its job payload.
 * POLL copy failures do not consume the result. A new sequence replaces it. */
typedef int (*vv_vita_worker_call)(const vv_vita_worker_request *, vv_vita_worker_reply *);
int vvVitaWorkerV1(const vv_vita_worker_request *request, vv_vita_worker_reply *reply);

#ifdef __cplusplus
}
#endif

#endif
