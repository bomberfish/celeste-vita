#ifndef VNZ_PROBE_JOB_CONTROL_H
#define VNZ_PROBE_JOB_CONTROL_H

#include "vnz_vorbis_jobs.h"

typedef struct {
    void *context;
    unsigned char *request;
    const int16_t *pcm;
    int (*call)(void *context, unsigned bytes, vv_job_reply *reply);
} VnzProbeTransport;

typedef struct {
    unsigned frames, channels, hash, jobs;
} VnzProbeSummary;

int vnz_probe_job_control(VnzProbeTransport *transport, const unsigned char *fixture,
                          unsigned bytes, unsigned char *pcm, unsigned pcm_capacity,
                          VnzProbeSummary *summary);

#endif
