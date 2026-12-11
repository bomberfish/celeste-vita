/* Hardware correctness control for bounded jobs. Eight interleaved streams
 * share an arena; only stream zero's PCM is copied into the fixture result. */
#include "vnz_vorbis_jobs.h"
#include "vv_trace.h"
#include <stdlib.h>
#include <string.h>

void vv_arena_init(void *, size_t);
size_t vv_arena_peak(void);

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

void vv_fixture_decode(uint32_t *result, unsigned char *workspace)
{
    unsigned bytes = result[2], repeats = result[7];
    result[0] = 0;
    result[1] = (unsigned) VV_INVALID;
    if (bytes < 8 || bytes > 0x100000 || !repeats || repeats > 8)
        return;
    const unsigned char *fixture = workspace + 0x1c0000;
    if (read32(fixture) != 0x31505656)
        return;
    unsigned frames = read32(fixture + 4);
    size_t offset = 8;
    for (unsigned i = 0; i < 3; ++i) {
        if (bytes - offset < 4 || read32(fixture + offset) > bytes - offset - 4)
            return;
        offset += 4 + read32(fixture + offset);
    }
    size_t headers = offset - 8;
    if (headers > VV_JOB_INPUT_LIMIT - 16 || bytes - offset < 4)
        return;
    unsigned packet_count = read32(fixture + offset);
    const unsigned char *audio = fixture + offset + 4;
    const unsigned char *end = fixture + bytes;
    if (!packet_count || packet_count > bytes / 4)
        return;

    vv_arena_init(workspace, 0x1c0000);
    vv_jobs jobs;
    vv_jobs_init(&jobs);
    unsigned char *request = malloc(VV_JOB_INPUT_LIMIT);
    int16_t *output = malloc(VV_JOB_OUTPUT_LIMIT);
    uint32_t handles[VV_JOB_STREAMS];
    unsigned channels = 0, calls = 0;
    vv_job_reply reply;
    if (!request || !output)
        goto finished;
    for (unsigned stream = 0; stream < VV_JOB_STREAMS; ++stream) {
        memset(request, 0, 16);
        write32(request, VV_JOB_OPEN);
        memcpy(request + 16, fixture + 8, headers);
        if (vv_jobs_execute(&jobs, request, 16 + headers, NULL, 0, &reply) != VV_OK)
            goto finished;
        handles[stream] = reply.handle;
        channels = reply.channels;
    }
    if (!frames || frames > 0x100000 / (channels * 2))
        goto finished;
    VV_TRACE(3, VV_JOB_STREAMS);

    for (unsigned pass = 0; pass < repeats; ++pass) {
        unsigned position[VV_JOB_STREAMS] = {0}, packet[VV_JOB_STREAMS] = {0};
        uint32_t hashes[VV_JOB_STREAMS];
        const unsigned char *cursor[VV_JOB_STREAMS];
        for (unsigned stream = 0; stream < VV_JOB_STREAMS; ++stream) {
            cursor[stream] = audio;
            hashes[stream] = 2166136261u;
        }
        unsigned remaining = VV_JOB_STREAMS;
        while (remaining) {
            for (unsigned stream = 0; stream < VV_JOB_STREAMS; ++stream) {
                if (position[stream] == frames)
                    continue;
                const unsigned char *input = cursor[stream];
                unsigned batch = 0;
                size_t size = 16;
                while (packet[stream] + batch < packet_count && batch < 17) {
                    if (end - input < 4)
                        goto finished;
                    unsigned length = read32(input);
                    if (!length || length > (size_t) (end - input - 4))
                        goto finished;
                    if (size > VV_JOB_INPUT_LIMIT - 16 || length > VV_JOB_INPUT_LIMIT - size - 16)
                        break;
                    unsigned last = packet[stream] + batch + 1 == packet_count;
                    write32(request + size, length);
                    write32(request + size + 4, last ? frames : UINT32_MAX);
                    write32(request + size + 8, last ? 0 : UINT32_MAX);
                    write32(request + size + 12, last);
                    memcpy(request + size + 16, input + 4, length);
                    input += 4 + length;
                    size += 16 + length;
                    ++batch;
                }
                static const unsigned windows[] = {127, 513, 2048, 8192};
                write32(request, VV_JOB_DECODE);
                write32(request + 4, handles[stream]);
                write32(request + 8, batch);
                write32(request + 12, windows[(calls + stream) % 4]);
                if (vv_jobs_execute(&jobs, request, size, output, VV_JOB_OUTPUT_LIMIT, &reply) != VV_OK ||
                    (!reply.frames && !reply.packets_consumed) || reply.packets_consumed > batch ||
                    reply.frames > frames - position[stream])
                    goto finished;
                unsigned pcm_bytes = reply.frames * channels * 2;
                const unsigned char *pcm = (const unsigned char *) output;
                for (unsigned i = 0; i < pcm_bytes; ++i)
                    hashes[stream] = (hashes[stream] ^ pcm[i]) * 16777619u;
                if (!stream)
                    memcpy(workspace + 0x2c0000 + position[stream] * channels * 2, output, pcm_bytes);
                for (unsigned i = 0; i < reply.packets_consumed; ++i)
                    cursor[stream] += 4 + read32(cursor[stream]);
                position[stream] += reply.frames;
                packet[stream] += reply.packets_consumed;
                ++calls;
                if (position[stream] == frames) {
                    if (packet[stream] != packet_count || cursor[stream] != end)
                        goto finished;
                    --remaining;
                }
            }
        }
        for (unsigned stream = 0; stream < VV_JOB_STREAMS; ++stream) {
            if (hashes[stream] != hashes[0])
                goto finished;
            memset(request, 0, 16);
            write32(request, VV_JOB_RESTART);
            write32(request + 4, handles[stream]);
            if (vv_jobs_execute(&jobs, request, 16, NULL, 0, &reply) != VV_OK)
                goto finished;
        }
        result[6] = hashes[0];
    }
    result[0] = 0x56565031;
    result[1] = VV_OK;
    result[3] = frames;
    result[4] = channels;
    result[5] = vv_arena_peak();
    result[10] = VV_JOB_STREAMS;
    result[11] = calls;
finished:
    VV_TRACE(4, result[0]);
    vv_jobs_clear(&jobs);
    free(request);
    free(output);
}
