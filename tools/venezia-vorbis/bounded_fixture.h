#ifndef VV_BOUNDED_FIXTURE_H
#define VV_BOUNDED_FIXTURE_H

#include "vnz_vorbis_jobs.h"

#ifndef VV_FIXTURE_WINDOW_BYTES
#define VV_FIXTURE_WINDOW_BYTES 16384u
#endif
#if VV_FIXTURE_WINDOW_BYTES < 4 || VV_FIXTURE_WINDOW_BYTES > VV_JOB_OUTPUT_LIMIT || VV_FIXTURE_WINDOW_BYTES % 4
#error "Fixture windows must contain whole stereo frames within the job output limit"
#endif

typedef int (*vv_probe_job_fn)(const void *request, size_t bytes, int16_t *pcm,
                               size_t pcm_bytes, vv_job_reply *reply);
typedef struct vv_bounded_fixture vv_bounded_fixture;

/* The fixture remains owned by the caller until close. Seeking backward
 * restarts and discards PCM; indexed preroll is a separate future improvement. */
vv_bounded_fixture *vv_bounded_fixture_open(const unsigned char *fixture, size_t bytes,
                                            unsigned frames, unsigned channels,
                                            vv_probe_job_fn execute);
int vv_bounded_fixture_window(vv_bounded_fixture *stream, unsigned offset,
                              const unsigned char **data, unsigned *available);
int vv_bounded_fixture_close(vv_bounded_fixture *stream);

#endif
