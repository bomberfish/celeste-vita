/* Run the transport client against separate calls to the MeP service body. */
#include "vnz_vorbis_jobs.h"
#include "job_control.h"
#include "../mep/service_layout.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void vv_fixture_decode(uint32_t *, unsigned char *);

static int call(void *workspace, unsigned bytes, vv_job_reply *reply)
{
    uint32_t words[12] = {0};
    words[2] = bytes;
    vv_fixture_decode(words, workspace);
    if (words[0] != 0x56564a31)
        return -1;
    reply->status = (int32_t) words[1];
    reply->handle = words[2];
    reply->packets_consumed = words[3];
    reply->frames = words[4];
    reply->channels = words[5];
    reply->rate = words[6];
    return reply->status;
}

static unsigned load(const char *path, void *output, unsigned capacity)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return 0;
    unsigned bytes = (unsigned) fread(output, 1, capacity, file);
    int extra = fgetc(file);
    fclose(file);
    return extra == EOF ? bytes : 0;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s fixture.vvp reference.pcm\n", argv[0]);
        return 2;
    }
    unsigned char *workspace = calloc(1, VV_LAYOUT_WORKSPACE_BYTES);
    unsigned char *fixture = malloc(0x100000);
    unsigned char *reference = malloc(0x100000);
    unsigned char *output = malloc(0x100000);
    if (!workspace || !fixture || !reference || !output)
        return 1;
    unsigned bytes = load(argv[1], fixture, 0x100000);
    unsigned expected = load(argv[2], reference, 0x100000);
    if (!bytes || !expected)
        return 1;
    VnzProbeTransport transport = {
        workspace, workspace + VV_LAYOUT_REQUEST_OFFSET - VV_LAYOUT_WORKSPACE_OFFSET,
        (void *) (workspace + VV_LAYOUT_PCM_OFFSET - VV_LAYOUT_WORKSPACE_OFFSET), call
    };
    for (unsigned pass = 0; pass < 2; ++pass) {
        VnzProbeSummary summary;
        if (vnz_probe_job_control(&transport, fixture, bytes, output, 0x100000, &summary) ||
            (uint64_t) summary.frames * summary.channels * 2 != expected ||
            memcmp(output, reference, expected))
            return 1;
        printf("PASS service cycle=%u jobs=%u frames=%u channels=%u\n",
               pass, summary.jobs, summary.frames, summary.channels);
    }
    free(workspace);
    free(fixture);
    free(reference);
    free(output);
    return 0;
}
