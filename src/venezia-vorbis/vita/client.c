#include "client.h"
#include "engine.h"
#include <string.h>

#define WAIT_LIMIT 10000u

static int fail(vv_vita_client *client)
{
    client->failed = 1;
    return VV_VITA_CLIENT_FAILED;
}

static int pause_client(vv_vita_client *client)
{
    if (!client->wait_budget || client->wait(client->wait_context))
        return fail(client);
    --client->wait_budget;
    return 0;
}

static int exchange(vv_vita_client *client, vv_vita_worker_request *request,
                     vv_vita_worker_reply *reply)
{
    if (client->failed || client->call_id == UINT32_MAX)
        return fail(client);
    request->magic = VV_VITA_WORKER_MAGIC;
    request->version = VV_VITA_WORKER_VERSION;
    request->call_id = ++client->call_id;
    for (;;) {
        reply->magic = 0;
        int result = client->call(request, reply);
        if (result == VV_VITA_CALL_BUSY) {
            ++client->busy_retries;
        } else if (result) {
            return fail(client);
        } else if (reply->magic == VV_VITA_WORKER_MAGIC && reply->call_id == request->call_id) {
            return 0;
        } else {
            ++client->undelivered;
        }
        if (pause_client(client))
            return VV_VITA_CLIENT_FAILED;
    }
}

static int poll_result(vv_vita_client *client, vv_vita_worker_request *request,
                        vv_vita_worker_reply *reply)
{
    request->command = VV_VITA_POLL;
    for (;;) {
        if (exchange(client, request, reply) || reply->generation != client->generation ||
            reply->sequence != client->sequence || reply->operation != request->operation)
            return fail(client);
        if (reply->status == VV_VITA_CACHED) {
            client->pending_output = 0;
            return reply->result;
        }
        if (reply->status == VV_VITA_INVALID && reply->pcm_bytes > request->output_capacity) {
            client->pending_output = 1;
            return VV_NEED_OUTPUT;
        }
        if (reply->status != VV_VITA_PENDING || pause_client(client))
            return fail(client);
    }
}

static int execute(vv_vita_client *client, unsigned operation,
                    const void *data, size_t bytes, void *pcm, size_t capacity,
                    vv_vita_worker_reply *reply)
{
    if (!client->bound || client->failed || client->sequence == UINT32_MAX)
        return fail(client);
    client->wait_budget = WAIT_LIMIT;
    vv_vita_worker_request request = {
        .command = VV_VITA_SUBMIT, .generation = client->generation,
        .sequence = ++client->sequence, .operation = operation,
        .input_address = (uint32_t) (uintptr_t) data, .input_bytes = (uint32_t) bytes,
        .output_address = (uint32_t) (uintptr_t) pcm, .output_capacity = (uint32_t) capacity
    };
    if (exchange(client, &request, reply) || reply->status < VV_VITA_OK || reply->status > VV_VITA_CACHED)
        return fail(client);
    return poll_result(client, &request, reply);
}

int vv_vita_client_close(vv_vita_client *client)
{
    if (!client || !client->call)
        return VV_VITA_INVALID;
    if (client->failed)
        return VV_VITA_CLIENT_FAILED;
    if (!client->bound)
        return 0;
    vv_vita_worker_reply reply = {0};
    if (execute(client, VV_VITA_CLOSE, NULL, 0, NULL, 0, &reply) || !reply.quiescent)
        return fail(client);
    client->opened = 0;
    vv_vita_worker_request request = {
        .command = VV_VITA_DETACH, .generation = client->generation
    };
    if (exchange(client, &request, &reply) || reply.generation != client->generation ||
        (reply.status != VV_VITA_OK && reply.status != VV_VITA_CACHED) ||
        reply.phase != VV_VITA_UNBOUND || !reply.quiescent)
        return fail(client);
    client->bound = 0;
    return 0;
}

int vv_vita_client_open(vv_vita_client *client, vv_vita_worker_call call,
                        vv_vita_client_wait wait, void *context, uint64_t nonce)
{
    if (!client || !call || !wait || !nonce)
        return VV_VITA_INVALID;
    if (client->bound || client->failed)
        return VV_VITA_BUSY;
    client->call = call;
    client->wait = wait;
    client->wait_context = context;
    client->wait_budget = WAIT_LIMIT;
    vv_vita_worker_request request = {.command = VV_VITA_QUERY};
    vv_vita_worker_reply reply = {0};
    if (exchange(client, &request, &reply))
        return VV_VITA_CLIENT_FAILED;
    if (reply.status != VV_VITA_OK)
        return reply.status;
    if (reply.phase != VV_VITA_UNBOUND || !reply.quiescent)
        return VV_VITA_BUSY;
    if (reply.generation == UINT64_MAX)
        return VV_VITA_EXHAUSTED;
    request.command = VV_VITA_ATTACH;
    request.observed_generation = reply.generation;
    request.nonce = nonce;
    if (exchange(client, &request, &reply))
        return VV_VITA_CLIENT_FAILED;
    if (reply.status != VV_VITA_OK && reply.status != VV_VITA_CACHED)
        return reply.status;
    if (reply.generation != request.observed_generation + 1)
        return fail(client);
    client->generation = reply.generation;
    client->bound = 1;
    client->sequence = 0;
    int result = execute(client, VV_VITA_OPEN, NULL, 0, NULL, 0, &reply);
    if (result) {
        // A supported pre-media failure can release its lease normally.
        if (!client->failed && reply.quiescent && vv_vita_client_close(client))
            return VV_VITA_CLIENT_FAILED;
        return result;
    }
    if (reply.quiescent)
        return fail(client);
    client->opened = 1;
    return 0;
}

static int copy_reply(vv_vita_client *client, const vv_vita_worker_reply *response,
                       size_t capacity, vv_job_reply *reply, int result)
{
    if (client->failed)
        return VV_VITA_CLIENT_FAILED;
    *reply = response->codec;
    if (result == VV_NEED_OUTPUT)
        return result;
    if (response->pcm_bytes > capacity ||
        (response->pcm_bytes && (reply->channels < 1 || reply->channels > 2 ||
         reply->frames > capacity / (reply->channels * 2) ||
         response->pcm_bytes != reply->frames * reply->channels * 2)))
        return fail(client);
    return result;
}

int vv_vita_client_read(vv_vita_client *client, int16_t *pcm, size_t capacity,
                        vv_job_reply *reply)
{
    if (!client || !client->bound || !client->pending_output || !reply ||
        capacity > VV_JOB_OUTPUT_LIMIT || (!pcm && capacity))
        return VV_VITA_INVALID;
#if UINTPTR_MAX > UINT32_MAX
    if ((uintptr_t) pcm > UINT32_MAX)
        return VV_VITA_INVALID;
#endif
    client->wait_budget = WAIT_LIMIT;
    vv_vita_worker_request request = {
        .command = VV_VITA_POLL, .generation = client->generation,
        .sequence = client->sequence, .operation = VV_VITA_JOB,
        .output_address = (uint32_t) (uintptr_t) pcm, .output_capacity = (uint32_t) capacity
    };
    vv_vita_worker_reply response = {0};
    int result = poll_result(client, &request, &response);
    return copy_reply(client, &response, capacity, reply, result);
}

int vv_vita_client_job(vv_vita_client *client, const void *data, size_t bytes,
                       int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    if (!client || !client->opened || !data || !reply || bytes < sizeof(vv_job_request) ||
        bytes > VV_JOB_INPUT_LIMIT || capacity > VV_JOB_OUTPUT_LIMIT || (!pcm && capacity))
        return VV_VITA_INVALID;
    if (client->pending_output)
        return VV_NEED_OUTPUT;
#if UINTPTR_MAX > UINT32_MAX
    if ((uintptr_t) data > UINT32_MAX || (uintptr_t) pcm > UINT32_MAX)
        return VV_VITA_INVALID;
#endif
    vv_vita_worker_reply response = {0};
    int result = execute(client, VV_VITA_JOB, data, bytes, pcm, capacity, &response);
    ++client->jobs;
    return copy_reply(client, &response, capacity, reply, result);
}
