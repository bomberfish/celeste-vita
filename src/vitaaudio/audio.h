/* Celeste's FMOD integration. The packet decoder has no dependency on this API. */
#ifndef CV_VITA_AUDIO_H
#define CV_VITA_AUDIO_H

#include "vnz_vorbis_jobs.h"
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

int cv_audio_uses_original_banks(void);
int cv_audio_worker_start(FILE *log);
int cv_audio_worker_job(const void *request, size_t bytes, int16_t *pcm,
                        size_t capacity, vv_job_reply *reply);
int cv_audio_worker_stop(void);

/* Only process termination may recover ambiguous native ownership. */
void cv_audio_abort(const char *operation, int result) __attribute__((noreturn));
void cv_audio_shutdown(void);

#endif
