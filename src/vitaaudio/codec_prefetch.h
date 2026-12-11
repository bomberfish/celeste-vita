/* Private Vita scheduler around the reusable, synchronous FSB reader.
 * The caller serializes start/stop and each object's reads, seeks and close.
 * Close all streams before stopping; a completed stop permits a new session. */
#ifndef CODEC_PREFETCH_H
#define CODEC_PREFETCH_H

#include "vnz_vorbis_fsb.h"
#include <stdio.h>

typedef struct CodecPrefetch CodecPrefetch;

#define CODEC_PREFETCH_CACHE_BYTES 3219456u

/* Storage must be max_align_t-aligned and remain valid until stop succeeds. */
int codec_prefetch_start(vv_fsb_job_fn execute, void *storage, size_t bytes);
CodecPrefetch *codec_prefetch_open(const vv_fsb_source *source,
                                  const unsigned char *setup, size_t setup_bytes);
int codec_prefetch_read(CodecPrefetch *stream, unsigned frame, void *output,
                        unsigned frames);
/* Pause joins this source's current fill before native file/seek housekeeping.
 * Reposition discards queued PCM and resumes from the requested absolute frame. */
int codec_prefetch_pause(CodecPrefetch *stream);
int codec_prefetch_reposition(CodecPrefetch *stream, unsigned frame);
/* 0: released; 1: released after a data error; -1: ownership retained. */
int codec_prefetch_close(CodecPrefetch *stream);
int codec_prefetch_stop(FILE *log);

#endif
