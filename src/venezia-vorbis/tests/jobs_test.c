/* Interleave the configured stream limit with small output buffers, retained setup, and
 * stale handles. Compare every returned byte against the packet driver. */
#include "vnz_vorbis_jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const unsigned char *data;
    uint32_t bytes;
} Packet;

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

static unsigned char *load(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (!file || fseek(file, 0, SEEK_END))
        return NULL;
    long length = ftell(file);
    if (length < 0 || fseek(file, 0, SEEK_SET))
        return NULL;
    *size = (size_t) length;
    unsigned char *data = malloc(*size);
    if (!data || fread(data, 1, *size, file) != *size)
        return NULL;
    fclose(file);
    return data;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s fixture.vvp reference.pcm\n", argv[0]);
        return 2;
    }
    size_t bytes, reference_bytes;
    unsigned char *fixture = load(argv[1], &bytes);
    unsigned char *reference = load(argv[2], &reference_bytes);
    if (!fixture || !reference || bytes < 8 || memcmp(fixture, "VVP1", 4))
        return 1;
    unsigned frames = read32(fixture + 4);
    size_t offset = 8;
    for (unsigned i = 0; i < 3; ++i) {
        if (bytes - offset < 4 || read32(fixture + offset) > bytes - offset - 4)
            return 1;
        offset += 4 + read32(fixture + offset);
    }
    size_t headers = offset - 8;
    if (headers > VV_JOB_INPUT_LIMIT - 16 || bytes - offset < 4)
        return 1;
    unsigned count = read32(fixture + offset);
    offset += 4;
    if (!count || count > bytes / 4)
        return 1;
    Packet *packets = calloc(count, sizeof(*packets));
    if (!packets)
        return 1;
    for (unsigned i = 0; i < count; ++i) {
        if (bytes - offset < 4 || read32(fixture + offset) > bytes - offset - 4)
            return 1;
        packets[i].bytes = read32(fixture + offset);
        packets[i].data = fixture + offset + 4;
        offset += 4 + packets[i].bytes;
    }
    if (offset != bytes)
        return 1;

#ifdef VV_TEST_MEP_ARENA
    extern void vv_arena_init(void *, size_t);
    void *arena = malloc(0x1bf000);
    if (!arena)
        return 1;
    vv_arena_init(arena, 0x1bf000);
#endif
    vv_jobs jobs;
    vv_jobs_init(&jobs);
    unsigned char *request = malloc(VV_JOB_INPUT_LIMIT);
    int16_t *output = malloc(VV_JOB_OUTPUT_LIMIT);
    if (!request || !output)
        return 1;
    uint32_t handles[VV_JOB_STREAMS];
    unsigned channels = 0, calls = 0;
    vv_job_reply reply;
    for (unsigned i = 0; i < VV_JOB_STREAMS; ++i) {
        memset(request, 0, 16);
        write32(request, VV_JOB_OPEN);
        memcpy(request + 16, fixture + 8, headers);
        if (vv_jobs_execute(&jobs, request, 16 + headers, NULL, 0, &reply) != VV_OK)
            return 1;
        handles[i] = reply.handle;
        channels = reply.channels;
    }
    // A full worker must reject another stream without damaging live decoders.
    if (vv_jobs_execute(&jobs, request, 16 + headers, NULL, 0, &reply) != VV_NOMEM ||
        reply.status != VV_NOMEM || reply.handle)
        return 1;
    if ((uint64_t) frames * channels * 2 != reference_bytes)
        return 1;

    for (unsigned pass = 0; pass < 2; ++pass) {
        unsigned position[VV_JOB_STREAMS] = {0}, packet[VV_JOB_STREAMS] = {0};
        unsigned remaining = VV_JOB_STREAMS;
        while (remaining) {
            for (unsigned stream = 0; stream < VV_JOB_STREAMS; ++stream) {
                if (position[stream] == frames)
                    continue;
                static const unsigned windows[] = {127, 513, 2048, 8192};
                unsigned window = windows[(calls + stream) % 4];
                unsigned batch = 0;
                size_t size = 16;
                while (packet[stream] + batch < count && batch < 17) {
                    unsigned index = packet[stream] + batch;
                    Packet *p = &packets[index];
                    if (size > VV_JOB_INPUT_LIMIT - 16 ||
                        p->bytes > VV_JOB_INPUT_LIMIT - size - 16)
                        break;
                    write32(request + size, p->bytes);
                    write32(request + size + 4, index + 1 == count ? frames : UINT32_MAX);
                    write32(request + size + 8, index + 1 == count ? 0 : UINT32_MAX);
                    write32(request + size + 12, index + 1 == count);
                    memcpy(request + size + 16, p->data, p->bytes);
                    size += 16 + p->bytes;
                    ++batch;
                }
                write32(request, VV_JOB_DECODE);
                write32(request + 4, handles[stream]);
                write32(request + 8, batch);
                write32(request + 12, window);
                /* A truncated batch must not advance the decoder. */
                if (batch && vv_jobs_execute(&jobs, request, size - 1, output,
                                             VV_JOB_OUTPUT_LIMIT, &reply) != VV_INVALID)
                    return 1;
                if (vv_jobs_execute(&jobs, request, size, output, VV_JOB_OUTPUT_LIMIT, &reply) != VV_OK ||
                    (!reply.frames && !reply.packets_consumed) || reply.packets_consumed > batch ||
                    reply.frames > frames - position[stream] ||
                    memcmp(output, reference + position[stream] * channels * 2,
                           reply.frames * channels * 2)) {
                    fprintf(stderr, "Job mismatch pass=%u stream=%u frame=%u\n",
                            pass, stream, position[stream]);
                    return 1;
                }
                packet[stream] += reply.packets_consumed;
                position[stream] += reply.frames;
                ++calls;
                if (position[stream] == frames) {
                    if (packet[stream] != count)
                        return 1;
                    --remaining;
                }
            }
        }
        for (unsigned i = 0; i < VV_JOB_STREAMS; ++i) {
            memset(request, 0, 16);
            write32(request, VV_JOB_RESTART);
            write32(request + 4, handles[i]);
            if (vv_jobs_execute(&jobs, request, 16, NULL, 0, &reply) != VV_OK)
                return 1;
        }
    }
    for (unsigned i = 0; i < VV_JOB_STREAMS; ++i) {
        memset(request, 0, 16);
        write32(request, VV_JOB_CLOSE);
        write32(request + 4, handles[i]);
        if (vv_jobs_execute(&jobs, request, 16, NULL, 0, &reply) != VV_OK ||
            vv_jobs_execute(&jobs, request, 16, NULL, 0, &reply) != VV_INVALID)
            return 1;
    }
    vv_jobs_clear(&jobs);
    printf("PASS jobs=%u streams=%u passes=2 frames=%u channels=%u %s\n",
           calls, VV_JOB_STREAMS, frames, channels, argv[1]);
    free(request);
    free(output);
    free(packets);
    free(fixture);
    free(reference);
#ifdef VV_TEST_MEP_ARENA
    free(arena);
#endif
    return 0;
}
