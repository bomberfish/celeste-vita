/* Check callback reads against PCM from the independent full-decode control. */
#include "bounded_fixture.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static vv_jobs jobs;

static int execute(const void *request, size_t bytes, int16_t *pcm,
                   size_t pcm_bytes, vv_job_reply *reply)
{
    return vv_jobs_execute(&jobs, request, bytes, pcm, pcm_bytes, reply);
}

static unsigned char *load(const char *path, size_t *bytes)
{
    FILE *file = fopen(path, "rb");
    if (!file || fseek(file, 0, SEEK_END))
        return NULL;
    long length = ftell(file);
    if (length <= 0 || fseek(file, 0, SEEK_SET)) {
        fclose(file);
        return NULL;
    }
    unsigned char *data = malloc((size_t) length);
    if (!data || fread(data, 1, (size_t) length, file) != (size_t) length) {
        free(data);
        fclose(file);
        return NULL;
    }
    fclose(file);
    *bytes = (size_t) length;
    return data;
}

static int check(vv_bounded_fixture *stream, const unsigned char *golden,
                 unsigned size, unsigned offset, unsigned bytes)
{
    while (bytes) {
        const unsigned char *data;
        unsigned available;
        if (vv_bounded_fixture_window(stream, offset, &data, &available) ||
            !available || available > VV_FIXTURE_WINDOW_BYTES || available > size - offset)
            return -1;
        unsigned take = available < bytes ? available : bytes;
        if (memcmp(data, golden + offset, take)) {
            fprintf(stderr, "PCM mismatch at byte %u\n", offset);
            return -1;
        }
        offset += take;
        bytes -= take;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s fixture.vvp golden.pcm\n", argv[0]);
        return 2;
    }
    size_t fixture_bytes = 0, pcm_bytes = 0;
    unsigned char *fixture = load(argv[1], &fixture_bytes);
    unsigned char *golden = load(argv[2], &pcm_bytes);
    if (!fixture || fixture_bytes < 8 || !golden || pcm_bytes > UINT32_MAX)
        return 1;
    unsigned frames = fixture[4] | (unsigned) fixture[5] << 8 |
                      (unsigned) fixture[6] << 16 | (unsigned) fixture[7] << 24;
    if (!frames || pcm_bytes % ((size_t) frames * 2))
        return 1;
    unsigned channels = (unsigned) (pcm_bytes / ((size_t) frames * 2));
    vv_jobs_init(&jobs);
    vv_bounded_fixture *stream = vv_bounded_fixture_open(fixture, fixture_bytes,
                                                        frames, channels, execute);
    if (!stream)
        return 1;
    int result = 1;
    unsigned size = (unsigned) pcm_bytes;
    /* Odd sizes exercise byte reads which split a PCM frame or window. */
    for (unsigned offset = 0; offset < size;) {
        unsigned bytes = 7919;
        if (bytes > size - offset)
            bytes = size - offset;
        if (check(stream, golden, size, offset, bytes))
            goto finished;
        offset += bytes;
    }
    unsigned positions[] = {size - 1, 1, size / 2 + 1, 0,
                             VV_FIXTURE_WINDOW_BYTES - 1, size - 3, 3, size / 3};
    for (unsigned i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i) {
        unsigned offset = positions[i] % size;
        unsigned bytes = VV_FIXTURE_WINDOW_BYTES + 7;
        if (bytes > size - offset)
            bytes = size - offset;
        if (check(stream, golden, size, offset, bytes))
            goto finished;
    }
    const unsigned char *data;
    unsigned available;
    if (!vv_bounded_fixture_window(stream, size, &data, &available) ||
        !vv_bounded_fixture_window(stream, UINT32_MAX, &data, &available))
        goto finished;
    result = 0;
finished:
    if (vv_bounded_fixture_close(stream))
        result = 1;
    vv_jobs_clear(&jobs);
    free(fixture);
    free(golden);
    if (!result)
        printf("PASS sequential/unaligned/seek/end frames=%u channels=%u %s\n",
               frames, channels, argv[1]);
    return result;
}
