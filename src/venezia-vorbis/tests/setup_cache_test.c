/* Alternating prewarmed formats must remain reusable without rebuilding setup. */
#include "vnz_vorbis_jobs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Keep file reads and assertions active in Release builds too. */
#define CHECK(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(1); \
    } \
} while (0)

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

static size_t load_open(const char *path, unsigned char *request)
{
    FILE *file = fopen(path, "rb");
    CHECK(file);
    unsigned char prefix[8];
    CHECK(fread(prefix, sizeof(prefix), 1, file) == 1 && !memcmp(prefix, "VVP1", 4));
    memset(request, 0, 16);
    write32(request, VV_JOB_OPEN);
    size_t bytes = 16;
    for (unsigned i = 0; i < 3; ++i) {
        CHECK(bytes <= VV_JOB_INPUT_LIMIT - 4);
        CHECK(fread(request + bytes, 4, 1, file) == 1);
        unsigned length = read32(request + bytes);
        bytes += 4;
        CHECK(length && length <= VV_JOB_INPUT_LIMIT - bytes);
        CHECK(fread(request + bytes, 1, length, file) == length);
        bytes += length;
    }
    CHECK(!fclose(file));
    return bytes;
}

static unsigned cache_count(const vv_jobs *jobs)
{
    unsigned count = 0;
    for (unsigned i = 0; i < VV_JOB_STREAMS; ++i)
        count += jobs->setups[i] != NULL;
    return count;
}

static void close_handle(vv_jobs *jobs, uint32_t handle)
{
    unsigned char request[16] = {0};
    write32(request, VV_JOB_CLOSE);
    write32(request + 4, handle);
    vv_job_reply reply;
    CHECK(vv_jobs_execute(jobs, request, sizeof(request), NULL, 0, &reply) == VV_OK);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s first-format.vvp second-format.vvp\n", argv[0]);
        return 2;
    }
    unsigned char *requests[2] = {malloc(VV_JOB_INPUT_LIMIT), malloc(VV_JOB_INPUT_LIMIT)};
    CHECK(requests[0] && requests[1]);
    size_t bytes[2] = {load_open(argv[1], requests[0]), load_open(argv[2], requests[1])};
    vv_jobs jobs;
    vv_jobs_init(&jobs);
    vv_job_reply reply;
    CHECK(vv_jobs_execute(&jobs, requests[0], bytes[0], NULL, 0, &reply) == VV_OK);
    unsigned first_slot = jobs.stream_setup[(reply.handle & 255) - 1];
    vv_setup *first_setup = jobs.setups[first_slot];
    close_handle(&jobs, reply.handle);
    CHECK(vv_jobs_execute(&jobs, requests[1], bytes[1], NULL, 0, &reply) == VV_OK);
    unsigned second_slot = jobs.stream_setup[(reply.handle & 255) - 1];
    vv_setup *second_setup = jobs.setups[second_slot];
    close_handle(&jobs, reply.handle);
    if (cache_count(&jobs) != 2 || first_slot == second_slot ||
        jobs.setups[first_slot] != first_setup) {
        fprintf(stderr, "FAIL warming a second format evicted the first despite empty slots\n");
        vv_jobs_clear(&jobs);
        free(requests[0]);
        free(requests[1]);
        return 1;
    }
    for (unsigned iteration = 0; iteration < 100; ++iteration) {
        unsigned format = iteration % 2;
        CHECK(vv_jobs_execute(&jobs, requests[format], bytes[format], NULL, 0, &reply) == VV_OK);
        unsigned slot = jobs.stream_setup[(reply.handle & 255) - 1];
        CHECK(jobs.setups[slot] == (format ? second_setup : first_setup));
        CHECK(cache_count(&jobs) == 2);
        close_handle(&jobs, reply.handle);
    }
    vv_jobs_clear(&jobs);
    CHECK(!cache_count(&jobs));
    free(requests[0]);
    free(requests[1]);
    puts("PASS two warmed formats retained through 100 alternating source lifetimes");
    return 0;
}
