/* A portable fixture client for testing retained state across real RPCs. */
#include "job_control.h"
#include <string.h>

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static void write32(unsigned char *data, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        data[i] = value >> (i * 8);
}

int vnz_probe_job_control(VnzProbeTransport *transport, const unsigned char *fixture,
                          unsigned bytes, unsigned char *pcm, unsigned pcm_capacity,
                          VnzProbeSummary *summary)
{
    memset(summary, 0, sizeof(*summary));
    if (bytes < 8 || memcmp(fixture, "VVP1", 4))
        return -1;
    unsigned frames = read32(fixture + 4);
    unsigned offset = 8;
    for (unsigned i = 0; i < 3; ++i) {
        if (bytes - offset < 4 || read32(fixture + offset) > bytes - offset - 4)
            return -1;
        offset += 4 + read32(fixture + offset);
    }
    unsigned headers = offset - 8;
    if (headers > VV_JOB_INPUT_LIMIT - 16 || bytes - offset < 4)
        return -1;
    unsigned count = read32(fixture + offset);
    const unsigned char *cursor = fixture + offset + 4;
    const unsigned char *end = fixture + bytes;
    if (!count || count > bytes / 4)
        return -1;
    unsigned char *request = transport->request;
    vv_job_reply reply;
    int result = -1;
    unsigned position = 0, packet = 0;
    memset(request, 0, 16);
    if (transport->call(transport->context, 16, &reply))
        return -1;
    write32(request, VV_JOB_OPEN);
    memcpy(request + 16, fixture + 8, headers);
    if (transport->call(transport->context, 16 + headers, &reply))
        goto finished;
    uint32_t handle = reply.handle;
    unsigned channels = reply.channels;
    if (!frames || channels < 1 || channels > 2 || frames > pcm_capacity / (channels * 2))
        goto finished;
    while (position < frames) {
        const unsigned char *input = cursor;
        unsigned batch = 0, size = 16;
        while (packet + batch < count && batch < 17) {
            if (end - input < 4)
                goto finished;
            unsigned length = read32(input);
            if (!length || length > (unsigned) (end - input - 4))
                goto finished;
            if (size > VV_JOB_INPUT_LIMIT - 16 || length > VV_JOB_INPUT_LIMIT - size - 16)
                break;
            unsigned last = packet + batch + 1 == count;
            write32(request + size, length);
            write32(request + size + 4, last ? frames : UINT32_MAX);
            write32(request + size + 8, last ? 0 : UINT32_MAX);
            write32(request + size + 12, last);
            memcpy(request + size + 16, input + 4, length);
            input += 4 + length;
            size += 16 + length;
            ++batch;
        }
        write32(request, VV_JOB_DECODE);
        write32(request + 4, handle);
        write32(request + 8, batch);
        write32(request + 12, 4096);
        if (transport->call(transport->context, size, &reply) ||
            reply.handle != handle || reply.channels != channels ||
            (!reply.frames && !reply.packets_consumed) || reply.packets_consumed > batch ||
            reply.frames > frames - position || reply.frames > 4096)
            goto finished;
        memcpy(pcm + position * channels * 2, transport->pcm, reply.frames * channels * 2);
        position += reply.frames;
        for (unsigned i = 0; i < reply.packets_consumed; ++i)
            cursor += 4 + read32(cursor);
        packet += reply.packets_consumed;
        ++summary->jobs;
    }
    if (packet != count || cursor != end)
        goto finished;
    memset(request, 0, 16);
    write32(request, VV_JOB_CLOSE);
    write32(request + 4, handle);
    if (transport->call(transport->context, 16, &reply))
        goto finished;
    summary->frames = frames;
    summary->channels = channels;
    summary->hash = 2166136261u;
    for (unsigned i = 0; i < frames * channels * 2; ++i)
        summary->hash = (summary->hash ^ pcm[i]) * 16777619u;
    result = 0;
finished:
    memset(request, 0, 16);
    write32(request, UINT32_MAX);
    if (transport->call(transport->context, 16, &reply))
        result = -1;
    return result;
}
