/* Keep distinct mono/stereo streams alive together in the bounded MeP arena.
 * Each complete replay must retain the independent scalar fixture hash. */
#include "bounded_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

typedef struct {
    unsigned char *fixture;
    size_t bytes;
    unsigned frames, channels, expected;
    vv_bounded_fixture *stream;
} fixture_stream;

static vv_jobs jobs;

static unsigned read32(const unsigned char *data)
{
    return data[0] | (unsigned) data[1] << 8 |
           (unsigned) data[2] << 16 | (unsigned) data[3] << 24;
}

static int execute(const void *request, size_t bytes, int16_t *pcm,
                   size_t capacity, vv_job_reply *reply)
{
    return vv_jobs_execute(&jobs, request, bytes, pcm, capacity, reply);
}

static int load(const char *name, const char *hash, fixture_stream *stream)
{
    FILE *file = fopen(name, "rb");
    if (!file || fseek(file, 0, SEEK_END))
        return -1;
    long bytes = ftell(file);
    if (bytes < 42 || bytes > 0x1000000 || fseek(file, 0, SEEK_SET))
        return -1;
    stream->bytes = bytes;
    stream->fixture = malloc(bytes);
    if (!stream->fixture || fread(stream->fixture, bytes, 1, file) != 1 || fclose(file) ||
        memcmp(stream->fixture, "VVP1", 4))
        return -1;
    stream->frames = read32(stream->fixture + 4);
    stream->channels = stream->fixture[23];
    char *end;
    unsigned long expected = strtoul(hash, &end, 16);
    if (!stream->frames || stream->channels < 1 || stream->channels > 2 ||
        expected > UINT32_MAX || end == hash || *end)
        return -1;
    stream->expected = expected;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 5 || argc > 1 + VV_JOB_STREAMS * 2 || !(argc & 1)) {
        fprintf(stderr, "usage: %s fixture.vvp scalar-fnv [fixture.vvp scalar-fnv ...]\n", argv[0]);
        return 2;
    }
    unsigned count = (argc - 1) / 2;
    fixture_stream streams[VV_JOB_STREAMS] = {0};
    for (unsigned i = 0; i < count; ++i) {
        if (load(argv[1 + i * 2], argv[2 + i * 2], &streams[i]))
            return 1;
    }
#ifdef VV_TEST_MEP_ARENA
    extern void vv_arena_init(void *, size_t);
    extern size_t vv_arena_peak(void);
    void *arena = malloc(0x1bf000);
    if (!arena)
        return 1;
    vv_arena_init(arena, 0x1bf000);
#endif
    vv_jobs_init(&jobs);
    for (unsigned i = 0; i < count; ++i) {
        fixture_stream *source = &streams[i];
        source->stream = vv_bounded_fixture_open(source->fixture, source->bytes,
            source->frames, source->channels, execute);
        if (!source->stream) {
            fprintf(stderr, "Mixed stream %u could not open\n", i);
            return 1;
        }
    }
    if (count == VV_JOB_STREAMS) {
        fixture_stream *source = &streams[0];
        if (vv_bounded_fixture_open(source->fixture, source->bytes,
                source->frames, source->channels, execute)) {
            fprintf(stderr, "A ninth stream bypassed the stream bound\n");
            return 1;
        }
    }

    // Backward reads restart each decoder on the second pass. Other streams
    // keep their independent overlap state and shared setup references.
    for (unsigned pass = 0; pass < 2; ++pass) {
        unsigned positions[VV_JOB_STREAMS] = {0};
        unsigned hashes[VV_JOB_STREAMS];
        for (unsigned i = 0; i < count; ++i)
            hashes[i] = 2166136261u;
        unsigned remaining;
        do {
            remaining = 0;
            for (unsigned i = 0; i < count; ++i) {
                fixture_stream *source = &streams[i];
                unsigned total = source->frames * source->channels * 2;
                if (positions[i] == total)
                    continue;
                const unsigned char *data;
                unsigned bytes;
                if (vv_bounded_fixture_window(source->stream, positions[i], &data, &bytes) ||
                    !bytes || bytes > total - positions[i]) {
                    fprintf(stderr, "Mixed read failed pass=%u stream=%u offset=%u\n", pass, i, positions[i]);
                    return 1;
                }
                for (unsigned j = 0; j < bytes; ++j)
                    hashes[i] = (hashes[i] ^ data[j]) * 16777619u;
                positions[i] += bytes;
                ++remaining;
            }
        } while (remaining);
        for (unsigned i = 0; i < count; ++i) {
            if (hashes[i] != streams[i].expected) {
                fprintf(stderr, "Mixed PCM mismatch pass=%u stream=%u expected=%08x actual=%08x\n",
                    pass, i, streams[i].expected, hashes[i]);
                return 1;
            }
        }
    }
    for (unsigned i = 0; i < count; ++i) {
        if (vv_bounded_fixture_close(streams[i].stream))
            return 1;
        free(streams[i].fixture);
    }
    vv_jobs_clear(&jobs);
    printf("PASS mixed_streams=%u complete_replays=2", count);
#ifdef VV_TEST_MEP_ARENA
    printf(" arena_peak=%zu", vv_arena_peak());
    free(arena);
#endif
    puts("");
    return 0;
}
