/* Experimental Vita backend. One kernel worker owns this singleton engine.
 * All arguments refer to kernel memory; no app pointer may be retained here. */
#ifndef VV_VITA_ENGINE_H
#define VV_VITA_ENGINE_H

#include "vnz_vorbis_jobs.h"

enum {
    VV_VITA_ENGINE_OK = 0,
    VV_VITA_ENGINE_INVALID = -1,
    VV_VITA_ENGINE_BUSY = -2,
    VV_VITA_ENGINE_RECOVERY = -3,
    VV_VITA_ENGINE_UNSUPPORTED = -4,
    VV_VITA_ENGINE_UNAVAILABLE = -5
};

typedef void (*vv_vita_engine_log)(const char *line);

typedef struct {
    uint64_t rpc_us;
    uint32_t rpc_calls, rpc_max_us, stack_peak;
} vv_vita_engine_stats;

/* The embedded image must also pass the host ELF/layout validator at build
 * time. Unsupported firmware or unavailable fixed CDRAM can fail before any
 * media access; an ambiguous hardware failure instead retains ownership. */
int vv_vita_engine_open(const void *image, size_t bytes, vv_vita_engine_log log);

/* A successful transport may carry a normal codec error in reply->status.
 * PCM remains owned by the engine until the next job or close. */
int vv_vita_engine_job(const void *request, size_t bytes, vv_job_reply *reply,
                       const int16_t **pcm, size_t *pcm_bytes);
int vv_vita_engine_close(void);
int vv_vita_engine_quiescent(void);
void vv_vita_engine_get_stats(vv_vita_engine_stats *stats);

#endif
