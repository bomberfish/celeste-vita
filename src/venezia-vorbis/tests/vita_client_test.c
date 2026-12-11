/* Exercise client retries and cached-output ownership without a Vita. The
 * fake low addresses are opaque to this transport; PCM correctness is tested
 * by the native replay, not by this protocol model. */
#include "client.h"
#include "worker_queue.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static VnzWorkerQueue queue;
static uint64_t lease_nonce;
static int opened, lose_query, lose_attach, lose_submit, busy, abort_wait;
static unsigned jobs, waits, current_frames;
static int codec_status;

static int wait_once(void *context)
{
    assert(context == &waits);
    ++waits;
    return abort_wait;
}

static int fake_call(const vv_vita_worker_request *request, vv_vita_worker_reply *reply)
{
    assert(request->magic == VV_VITA_WORKER_MAGIC && request->version == 1 && request->call_id);
    if (busy) {
        busy = 0;
        return VV_VITA_CALL_BUSY;
    }
    int status = VV_VITA_OK;
    if (request->command == VV_VITA_QUERY && lose_query) {
        lose_query = 0;
        return 0;
    }
    if (request->command == VV_VITA_ATTACH) {
        if (queue.phase == VNZ_WORK_UNBOUND) {
            assert(request->observed_generation == queue.generation);
            assert(vnz_work_bind(&queue, queue.generation + 1, !opened) == 0);
            lease_nonce = request->nonce;
        } else {
            assert(request->nonce == lease_nonce && request->observed_generation + 1 == queue.generation);
            status = VV_VITA_CACHED;
        }
        if (lose_attach) {
            lose_attach = 0;
            return 0;
        }
    } else if (request->command == VV_VITA_SUBMIT) {
        status = vnz_work_submit(&queue, request->generation, request->sequence, request->operation, 1);
        if (!status) {
            assert(vnz_work_take(&queue) == 0);
            if (request->operation == VV_VITA_OPEN) {
                assert(!opened);
                opened = 1;
                current_frames = 0;
            } else if (request->operation == VV_VITA_CLOSE) {
                opened = 0;
                current_frames = 0;
            } else {
                assert(opened && request->input_address == 0x1000 && request->input_bytes == 16);
                ++jobs;
                current_frames = codec_status ? 0 : 16;
            }
        }
        if (lose_submit) {
            lose_submit = 0;
            return 0;
        }
    } else if (request->command == VV_VITA_POLL) {
        status = vnz_work_poll(&queue, request->generation, request->sequence);
        if (status == VNZ_WORK_PENDING) {
            assert(vnz_work_finish(&queue, request->generation, request->sequence, 1) == 0);
        } else if (status == VNZ_WORK_CACHED && request->output_capacity < current_frames * 4) {
            status = VV_VITA_INVALID;
        }
    } else if (request->command == VV_VITA_DETACH) {
        status = vnz_work_release(&queue, !opened);
    }
    *reply = (vv_vita_worker_reply) {
        .magic = VV_VITA_WORKER_MAGIC, .call_id = request->call_id,
        .status = status, .generation = queue.generation, .phase = queue.phase,
        .owner = 123, .sequence = queue.sequence, .operation = queue.operation,
        .quiescent = !opened, .pcm_bytes = current_frames * 4,
        .codec = {.status = codec_status, .frames = current_frames, .channels = 2, .rate = 48000}
    };
    return 0;
}

int main(void)
{
    vv_vita_client client = {0};
    busy = lose_query = lose_attach = lose_submit = 1;
    assert(vv_vita_client_open(&client, fake_call, wait_once, &waits, 1) == 0);
    assert(client.bound && client.opened && client.generation == 1);
    assert(client.busy_retries == 1 && client.undelivered == 3 && !client.failed);
    vv_job_reply reply = {0};
    const void *request = (const void *) (uintptr_t) 0x1000;
    int16_t *pcm = (int16_t *) (uintptr_t) 0x2000;
    lose_submit = 1;
    assert(vv_vita_client_job(&client, request, 16, pcm, 16, &reply) == VV_NEED_OUTPUT);
    assert(client.pending_output && jobs == 1 && reply.frames == 16);
    unsigned sequence = client.sequence;
    assert(vv_vita_client_job(&client, request, 16, pcm, 64, &reply) == VV_NEED_OUTPUT);
    assert(jobs == 1 && client.sequence == sequence);
    assert(vv_vita_client_read(&client, pcm, 32, &reply) == VV_NEED_OUTPUT);
    assert(vv_vita_client_read(&client, pcm, 64, &reply) == 0);
    assert(!client.pending_output && jobs == 1 && reply.frames == 16);
    assert(vv_vita_client_read(&client, pcm, 64, &reply) == VV_VITA_INVALID);

    codec_status = VV_INVALID;
    assert(vv_vita_client_job(&client, request, 16, NULL, 0, &reply) == 0);
    assert(reply.status == VV_INVALID && !client.failed && jobs == 2);
    assert(vv_vita_client_close(&client) == 0 && !client.bound && !opened);
    assert(vv_vita_client_close(&client) == 0);

    codec_status = 0;
    assert(vv_vita_client_open(&client, fake_call, wait_once, &waits, 2) == 0);
    assert(client.generation == 2);
    assert(vv_vita_client_job(&client, request, 16, NULL, 0, &reply) == VV_NEED_OUTPUT);
    assert(vv_vita_client_close(&client) == 0 && !client.pending_output);

    assert(vv_vita_client_open(&client, fake_call, wait_once, &waits, 3) == 0);
    abort_wait = 1;
    assert(vv_vita_client_job(&client, request, 16, pcm, 64, &reply) == VV_VITA_CLIENT_FAILED);
    assert(client.failed && client.bound && opened);
    assert(vv_vita_client_close(&client) == VV_VITA_CLIENT_FAILED);
    assert(vv_vita_client_open(&client, fake_call, wait_once, &waits, 4) == VV_VITA_BUSY);
    puts("Vita client lost replies, native busy, cached output, codec errors and cancellation passed");
    return 0;
}
