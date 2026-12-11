#ifndef VNZ_VORBIS_JOBS_H
#define VNZ_VORBIS_JOBS_H

#include "vnz_vorbis.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef VV_JOB_STREAMS
#define VV_JOB_STREAMS 8
#endif
/* Handles reserve zero and encode the slot in their low byte. All objects
 * sharing vv_jobs must use the same stream limit. The wire format is unchanged. */
#if VV_JOB_STREAMS < 1 || VV_JOB_STREAMS > 255
#error "VV_JOB_STREAMS must be between 1 and 255"
#endif
#define VV_JOB_INPUT_LIMIT 65536u
#define VV_JOB_OUTPUT_LIMIT 65536u

enum {
    VV_JOB_OPEN = 1,
    VV_JOB_DECODE = 2,
    VV_JOB_RESTART = 3,
    VV_JOB_CLOSE = 4
};

/* Wire integers are little-endian. No pointer crosses the transport boundary.
 * OPEN payload: three u32 lengths, each immediately followed by its header.
 * DECODE payload: packet_count records of u32 length, i64 granule, u32 EOS,
 * followed by that packet's bytes. Granule -1 means unknown.
 * RESTART/CLOSE have no payload. */
typedef struct {
    uint32_t operation;
    uint32_t handle;
    uint32_t packet_count;
    uint32_t output_frames;
} vv_job_request;

typedef struct {
    int32_t status;
    uint32_t handle;
    uint32_t packets_consumed;
    uint32_t frames;
    uint32_t channels;
    uint32_t rate;
} vv_job_reply;

/* Worker-owned state; initialize once before use. Its decoder pointers never
 * leave the worker, and jobs on one worker must execute serially. */
typedef struct {
    vv_decoder *decoders[VV_JOB_STREAMS];
    uint32_t generations[VV_JOB_STREAMS];
    vv_setup *setups[VV_JOB_STREAMS];
    unsigned char *setup_headers[VV_JOB_STREAMS];
    uint32_t setup_bytes[VV_JOB_STREAMS];
    unsigned setup_users[VV_JOB_STREAMS];
    unsigned stream_setup[VV_JOB_STREAMS];
} vv_jobs;

void vv_jobs_init(vv_jobs *jobs);
void vv_jobs_clear(vv_jobs *jobs);

/* A decode job may consume fewer packets than supplied when PCM fills up.
 * Resubmit the unconsumed suffix; a zero-packet job drains pending PCM.
 * Output is interleaved PCM16, at most VV_JOB_OUTPUT_LIMIT bytes per job. */
int vv_jobs_execute(vv_jobs *jobs, const void *request, size_t request_bytes,
                    int16_t *pcm, size_t pcm_bytes, vv_job_reply *reply);

#ifdef __cplusplus
}
#endif

#endif
