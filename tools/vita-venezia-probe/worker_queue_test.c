/* Exercise lost replies, owner loss and delayed completion across generations. */
#include "worker_queue.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void assert_unchanged(const VnzWorkerQueue *queue, const VnzWorkerQueue *before)
{
    assert(!memcmp(queue, before, sizeof(*queue)));
}

int main(void)
{
    VnzWorkerQueue queue = {0};
    assert(vnz_work_bind(&queue, 1, 0) == VNZ_WORK_BUSY);
    assert(vnz_work_bind(&queue, 1, 1) == VNZ_WORK_OK);
    assert(vnz_work_submit(&queue, 1, 1, VNZ_WORK_OPEN, 0) == VNZ_WORK_OK);
    assert(vnz_work_submit(&queue, 1, 1, VNZ_WORK_OPEN, 1) == VNZ_WORK_PENDING);
    assert(vnz_work_take(&queue) == VNZ_WORK_OK);
    VnzWorkerQueue saved = queue;
    assert(vnz_work_take(&queue) == VNZ_WORK_BUSY);
    assert(vnz_work_submit(&queue, 1, 1, VNZ_WORK_OPEN, 0) == VNZ_WORK_INVALID);
    assert(vnz_work_submit(&queue, 1, 1, VNZ_WORK_JOB, 1) == VNZ_WORK_INVALID);
    assert(vnz_work_submit(&queue, 1, 2, VNZ_WORK_JOB, 0) == VNZ_WORK_BUSY);
    assert(vnz_work_finish(&queue, 2, 1, 1) == VNZ_WORK_STALE);
    assert(vnz_work_finish(&queue, 1, 2, 1) == VNZ_WORK_STALE);
    assert(vnz_work_release(&queue, 1) == VNZ_WORK_BUSY);
    assert_unchanged(&queue, &saved);
    assert(vnz_work_finish(&queue, 1, 1, 1) == VNZ_WORK_OK);

    // Failed result delivery must leave the same reply available indefinitely.
    for (unsigned retry = 0; retry < 100; ++retry) {
        assert(vnz_work_poll(&queue, 1, 1) == VNZ_WORK_CACHED);
        assert(vnz_work_submit(&queue, 1, 1, VNZ_WORK_OPEN, 1) == VNZ_WORK_CACHED);
    }
    assert(vnz_work_release(&queue, 0) == VNZ_WORK_BUSY);
    assert(vnz_work_submit(&queue, 1, 2, VNZ_WORK_JOB, 0) == VNZ_WORK_OK);
    vnz_work_owner_exit(&queue);
    assert(vnz_work_take(&queue) == VNZ_WORK_STALE);
    assert(vnz_work_poll(&queue, 1, 2) == VNZ_WORK_STALE);
    assert(vnz_work_release(&queue, 0) == VNZ_WORK_BUSY);
    assert(vnz_work_release(&queue, 1) == VNZ_WORK_OK);

    for (uint64_t generation = 2; generation <= 10001; ++generation) {
        assert(vnz_work_bind(&queue, generation - 1, 1) == VNZ_WORK_STALE);
        assert(vnz_work_bind(&queue, generation, 1) == VNZ_WORK_OK);
        assert(vnz_work_submit(&queue, generation, 1, VNZ_WORK_JOB, 0) == VNZ_WORK_OK);
        assert(vnz_work_take(&queue) == VNZ_WORK_OK);
        vnz_work_owner_exit(&queue);
        assert(vnz_work_bind(&queue, generation + 1, 1) == VNZ_WORK_BUSY);
        assert(vnz_work_release(&queue, 1) == VNZ_WORK_BUSY);
        saved = queue;
        assert(vnz_work_finish(&queue, generation - 1, 1, 1) == VNZ_WORK_STALE);
        assert_unchanged(&queue, &saved);
        assert(vnz_work_finish(&queue, generation, 1, 1) == VNZ_WORK_OK);
        assert(vnz_work_poll(&queue, generation, 1) == VNZ_WORK_STALE);
        assert(vnz_work_release(&queue, 0) == VNZ_WORK_BUSY);
        assert(vnz_work_release(&queue, 1) == VNZ_WORK_OK);
    }

    assert(vnz_work_bind(&queue, 10002, 1) == VNZ_WORK_OK);
    assert(vnz_work_submit(&queue, 10002, 1, VNZ_WORK_OPEN, 0) == VNZ_WORK_OK);
    assert(vnz_work_take(&queue) == VNZ_WORK_OK);
    assert(vnz_work_finish(&queue, 10002, 1, 0) == VNZ_WORK_RECOVERY);
    assert(vnz_work_poll(&queue, 10002, 1) == VNZ_WORK_RECOVERY);
    assert(vnz_work_submit(&queue, 10002, 2, VNZ_WORK_CLOSE, 0) == VNZ_WORK_RECOVERY);
    assert(vnz_work_release(&queue, 0) == VNZ_WORK_BUSY);

    queue = (VnzWorkerQueue) {
        .generation = UINT64_MAX, .sequence = UINT32_MAX,
        .operation = VNZ_WORK_JOB, .phase = VNZ_WORK_READY
    };
    assert(vnz_work_submit(&queue, UINT64_MAX, 0, VNZ_WORK_JOB, 1) == VNZ_WORK_INVALID);
    assert(vnz_work_submit(&queue, UINT64_MAX, 1, VNZ_WORK_JOB, 0) == VNZ_WORK_STALE);
    assert(vnz_work_release(&queue, 1) == VNZ_WORK_OK);
    assert(vnz_work_bind(&queue, UINT64_MAX, 1) == VNZ_WORK_STALE);
    assert(vnz_work_bind(&queue, 1, 1) == VNZ_WORK_STALE);
    puts("worker queue replay, owner loss, stale completion and exhaustion passed");
    return 0;
}
