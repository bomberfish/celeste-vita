#include "worker_queue.h"

int vnz_work_bind(VnzWorkerQueue *queue, uint64_t generation, int engine_quiescent)
{
    if (!queue || !generation)
        return VNZ_WORK_INVALID;
    if (queue->phase != VNZ_WORK_UNBOUND || !engine_quiescent)
        return VNZ_WORK_BUSY;
    if (generation <= queue->generation)
        return VNZ_WORK_STALE;
    *queue = (VnzWorkerQueue) {.generation = generation, .phase = VNZ_WORK_IDLE};
    return VNZ_WORK_OK;
}

int vnz_work_poll(const VnzWorkerQueue *queue, uint64_t generation, uint32_t sequence)
{
    if (!queue || !generation || !sequence)
        return VNZ_WORK_INVALID;
    if (queue->phase == VNZ_WORK_UNBOUND || queue->generation != generation ||
        queue->sequence != sequence || queue->owner_lost)
        return VNZ_WORK_STALE;
    switch (queue->phase) {
    case VNZ_WORK_QUEUED:
    case VNZ_WORK_RUNNING:
        return VNZ_WORK_PENDING;
    case VNZ_WORK_READY:
        return VNZ_WORK_CACHED;
    case VNZ_WORK_FAILED:
        return VNZ_WORK_RECOVERY;
    default:
        return VNZ_WORK_STALE;
    }
}

int vnz_work_submit(VnzWorkerQueue *queue, uint64_t generation, uint32_t sequence,
                    unsigned operation, int payload_equal)
{
    if (!queue || !generation || !sequence || operation < VNZ_WORK_OPEN || operation > VNZ_WORK_CLOSE)
        return VNZ_WORK_INVALID;
    if (queue->phase == VNZ_WORK_UNBOUND || queue->generation != generation || queue->owner_lost)
        return VNZ_WORK_STALE;
    if (queue->phase == VNZ_WORK_FAILED)
        return VNZ_WORK_RECOVERY;
    if (sequence == queue->sequence) {
        if (operation != queue->operation || !payload_equal)
            return VNZ_WORK_INVALID;
        return vnz_work_poll(queue, generation, sequence);
    }
    if (queue->sequence == UINT32_MAX || sequence != queue->sequence + 1)
        return VNZ_WORK_STALE;
    if (queue->phase != VNZ_WORK_IDLE && queue->phase != VNZ_WORK_READY)
        return VNZ_WORK_BUSY;
    queue->sequence = sequence;
    queue->operation = operation;
    queue->phase = VNZ_WORK_QUEUED;
    return VNZ_WORK_OK;
}

int vnz_work_take(VnzWorkerQueue *queue)
{
    if (!queue)
        return VNZ_WORK_INVALID;
    if (queue->owner_lost)
        return VNZ_WORK_STALE;
    if (queue->phase != VNZ_WORK_QUEUED)
        return VNZ_WORK_BUSY;
    queue->phase = VNZ_WORK_RUNNING;
    return VNZ_WORK_OK;
}

int vnz_work_finish(VnzWorkerQueue *queue, uint64_t generation, uint32_t sequence,
                    int transport_healthy)
{
    if (!queue || !generation || !sequence)
        return VNZ_WORK_INVALID;
    if (queue->generation != generation || queue->sequence != sequence || queue->phase != VNZ_WORK_RUNNING)
        return VNZ_WORK_STALE;
    if (!transport_healthy) {
        queue->phase = VNZ_WORK_FAILED;
        return VNZ_WORK_RECOVERY;
    }
    queue->phase = queue->owner_lost ? VNZ_WORK_ABANDONED : VNZ_WORK_READY;
    return VNZ_WORK_OK;
}

void vnz_work_owner_exit(VnzWorkerQueue *queue)
{
    if (!queue || queue->phase == VNZ_WORK_UNBOUND)
        return;
    queue->owner_lost = 1;
    if (queue->phase != VNZ_WORK_RUNNING && queue->phase != VNZ_WORK_FAILED)
        queue->phase = VNZ_WORK_ABANDONED;
}

int vnz_work_release(VnzWorkerQueue *queue, int engine_quiescent)
{
    if (!queue)
        return VNZ_WORK_INVALID;
    if (!engine_quiescent || queue->phase == VNZ_WORK_RUNNING || queue->phase == VNZ_WORK_QUEUED)
        return VNZ_WORK_BUSY;
    queue->phase = VNZ_WORK_UNBOUND;
    return VNZ_WORK_OK;
}
