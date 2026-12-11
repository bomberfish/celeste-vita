/* Record scalar-validated requests for an isolated native worker replay. */
#include "bounded_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static vv_jobs jobs;
static FILE *recording, *golden;
static uint32_t request_count, output_bytes, output_hash = 2166136261u;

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

static int execute(const void *request, size_t bytes, int16_t *pcm,
                   size_t pcm_bytes, vv_job_reply *reply)
{
    int result = vv_jobs_execute(&jobs, request, bytes, pcm, pcm_bytes, reply);
    if (result || bytes > VV_JOB_INPUT_LIMIT || request_count >= 16384)
        return VV_INVALID;
    uint32_t available = reply->frames * reply->channels * 2;
    if (available > pcm_bytes || available > UINT32_MAX - output_bytes)
        return VV_INVALID;
    unsigned char header[32];
    const uint32_t words[] = {
        (uint32_t) bytes, available, (uint32_t) reply->status, reply->handle,
        reply->packets_consumed, reply->frames, reply->channels, reply->rate
    };
    for (unsigned i = 0; i < 8; ++i)
        write32(header + i * 4, words[i]);
    if (fwrite(header, 1, sizeof(header), recording) != sizeof(header) ||
        fwrite(request, 1, bytes, recording) != bytes ||
        (available && fwrite(pcm, 1, available, golden) != available))
        return VV_INVALID;
    const unsigned char *data = (const unsigned char *) pcm;
    for (uint32_t i = 0; i < available; ++i)
        output_hash = (output_hash ^ data[i]) * 16777619u;
    output_bytes += available;
    ++request_count;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 4 && argc != 5) {
        fprintf(stderr, "usage: %s fixture.vvp requests.vjr reference.pcm [replays]\n", argv[0]);
        return 2;
    }
    unsigned replays = 1;
    if (argc == 5) {
        char *end;
        unsigned long parsed = strtoul(argv[4], &end, 10);
        if (!parsed || parsed > 16 || end == argv[4] || *end) {
            fprintf(stderr, "Select between one and sixteen complete replays\n");
            return 2;
        }
        replays = (unsigned) parsed;
    }
    if (!strcmp(argv[1], argv[2]) || !strcmp(argv[1], argv[3]) || !strcmp(argv[2], argv[3])) {
        fprintf(stderr, "Input and output paths must be distinct\n");
        return 2;
    }
    int result = 1;
    unsigned char *fixture = NULL;
    vv_bounded_fixture *stream = NULL;
    FILE *input = fopen(argv[1], "rb");
    if (!input || fseek(input, 0, SEEK_END))
        goto finished;
    long length = ftell(input);
    if (length < 42 || length > 0x800000 || fseek(input, 0, SEEK_SET))
        goto finished;
    fixture = malloc((size_t) length);
    if (!fixture || fread(fixture, 1, (size_t) length, input) != (size_t) length ||
        memcmp(fixture, "VVP1", 4))
        goto finished;
    unsigned frames = read32(fixture + 4);
    unsigned channels = fixture[23];
    if (!frames || channels < 1 || channels > 2 ||
        frames > UINT32_MAX / (channels * 2 * replays))
        goto finished;
    recording = fopen(argv[2], "wb");
    golden = fopen(argv[3], "wb");
    unsigned char header[16] = {'V', 'J', 'R', '1'};
    if (!recording || !golden || fwrite(header, 1, sizeof(header), recording) != sizeof(header))
        goto finished;
    vv_jobs_init(&jobs);
    unsigned total = frames * channels * 2;
    for (unsigned replay = 0; replay < replays; ++replay) {
        // Keep the worker's setup cache while giving each replay a fresh decoder.
        stream = vv_bounded_fixture_open(fixture, (size_t) length, frames, channels, execute);
        if (!stream)
            goto finished;
        for (unsigned offset = 0; offset < total;) {
            const unsigned char *data;
            unsigned available;
            if (vv_bounded_fixture_window(stream, offset, &data, &available) ||
                !available || available > total - offset)
                goto finished;
            offset += available;
        }
        int closed = vv_bounded_fixture_close(stream);
        stream = NULL;
        if (closed)
            goto finished;
    }
    if (output_bytes != total * replays)
        goto finished;
    write32(header + 4, request_count);
    write32(header + 8, output_bytes);
    write32(header + 12, output_hash);
    if (fseek(recording, 0, SEEK_SET) || fwrite(header, 1, sizeof(header), recording) != sizeof(header))
        goto finished;
    result = 0;

finished:
    if (stream)
        vv_bounded_fixture_close(stream);
    vv_jobs_clear(&jobs);
    if (recording && fclose(recording))
        result = 1;
    if (golden && fclose(golden))
        result = 1;
    if (input)
        fclose(input);
    free(fixture);
    if (result) {
        if (recording)
            remove(argv[2]);
        if (golden)
            remove(argv[3]);
        fprintf(stderr, "Could not record a complete scalar decode\n");
    } else {
        printf("PASS requests=%u bytes=%u pcm_fnv=%08x\n", request_count, output_bytes, output_hash);
    }
    return result;
}
