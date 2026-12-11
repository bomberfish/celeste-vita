/* Portable request ordering for the kernel worker transport.
 * Callers serialize access and own the immutable request/result buffers. */
#ifndef VNZ_WORKER_QUEUE_H
#define VNZ_WORKER_QUEUE_H

#include <stdint.h>

typedef enum {
    VNZ_WORK_UNBOUND,
    VNZ_WORK_IDLE,
    VNZ_WORK_QUEUED,
    VNZ_WORK_RUNNING,
    VNZ_WORK_READY,
    VNZ_WORK_ABANDONED,
    VNZ_WORK_FAILED
} VnzWorkPhase;

enum {
    VNZ_WORK_OPEN = 1,
    VNZ_WORK_JOB,
    VNZ_WORK_CLOSE
};

enum {
    VNZ_WORK_OK = 0,
    VNZ_WORK_PENDING = 1,
    VNZ_WORK_CACHED = 2,
    VNZ_WORK_INVALID = -1,
    VNZ_WORK_BUSY = -2,
    VNZ_WORK_STALE = -3,
    VNZ_WORK_RECOVERY = -4
};

typedef struct {
    uint64_t generation;
    uint32_t sequence, operation;
    VnzWorkPhase phase;
    int owner_lost;
} VnzWorkerQueue;

int vnz_work_bind(VnzWorkerQueue *queue, uint64_t generation, int engine_quiescent);
/* For duplicate sequences, the native caller must compare the complete stored
 * request with the new bytes. A hash alone is not an equality check. */
int vnz_work_submit(VnzWorkerQueue *queue, uint64_t generation, uint32_t sequence,
                    unsigned operation, int payload_equal);
int vnz_work_take(VnzWorkerQueue *queue);
int vnz_work_finish(VnzWorkerQueue *queue, uint64_t generation, uint32_t sequence,
                    int transport_healthy);
int vnz_work_poll(const VnzWorkerQueue *queue, uint64_t generation, uint32_t sequence);
void vnz_work_owner_exit(VnzWorkerQueue *queue);
/* Queue emptiness is insufficient: reset and native resource teardown must
 * independently establish quiescence before rebinding to another generation. */
int vnz_work_release(VnzWorkerQueue *queue, int engine_quiescent);

#endif
