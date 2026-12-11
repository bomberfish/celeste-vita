#ifndef VNZ_VORBIS_FSB_H
#define VNZ_VORBIS_FSB_H

#include "vnz_vorbis_jobs.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef VV_FSB_PCM_BYTES
#define VV_FSB_PCM_BYTES 16384u
#endif
/* Larger windows amortize decoder calls, at the cost of per-stream memory
 * and longer individual reads. Keep every window within one bounded job. */
#if VV_FSB_PCM_BYTES != 16384 && VV_FSB_PCM_BYTES != 32768 && VV_FSB_PCM_BYTES != 65536
#error "Select a 16, 32 or 64 KiB PCM window"
#endif
#if VV_FSB_PCM_BYTES > VV_JOB_OUTPUT_LIMIT
#error "The PCM window exceeds the decoder's output limit"
#endif
/* Larger compressed reads reduce storage calls but cost memory per stream. */
#ifndef VV_FSB_READ_BYTES
#define VV_FSB_READ_BYTES 4096u
#endif
#if VV_FSB_READ_BYTES != 4096 && VV_FSB_READ_BYTES != 16384 && \
    VV_FSB_READ_BYTES != 32768 && VV_FSB_READ_BYTES != 65536
#error "Select a 4, 16, 32 or 64 KiB compressed read cache"
#endif
#ifndef VV_FSB_PCM_WINDOWS
#define VV_FSB_PCM_WINDOWS 1
#endif
#if VV_FSB_PCM_WINDOWS != 1 && VV_FSB_PCM_WINDOWS != 2
#error "Select one PCM window or two windows with bounded seek history"
#endif
#define VV_FSB_PCM_CACHE_BYTES (VV_FSB_PCM_BYTES * VV_FSB_PCM_WINDOWS)

/* Host-side adapter for an FSB5 Vorbis sample's u16-length-prefixed packets.
 * The container supplies the sample range and its privately obtained setup.
 * read_at must fill the requested range or return nonzero. Offsets are absolute.
 * Neither callback may use the same stream concurrently or reenter it. */
typedef int (*vv_fsb_read_fn)(void *context, uint64_t offset, void *data, size_t bytes);
/* Zero means a reply was delivered. Its codec status is checked separately;
 * a direct decoder may also return that status as its function result. */
typedef int (*vv_fsb_job_fn)(void *context, const void *request, size_t bytes,
                            int16_t *pcm, size_t pcm_bytes, vv_job_reply *reply);

typedef struct {
    uint32_t frame;         /* First valid output frame after the preroll packet. */
    uint32_t packet_offset; /* Sample-relative offset of that packet's u16 length. */
} vv_fsb_seekpoint;

typedef struct {
    vv_fsb_read_fn read_at;
    void *context;
    uint64_t offset;
    uint32_t bytes, frames, channels, rate;
    uint8_t block_sizes; /* Vorbis log2 block lengths, large in the high nibble. */
    const vv_fsb_seekpoint *seekpoints;
    unsigned seekpoint_count;
    const vv_packet_modes *packet_modes; /* Optional; copied during open. */
} vv_fsb_source;

typedef struct vv_fsb_stream vv_fsb_stream;

#ifdef VV_FSB_OPEN_DIAGNOSTICS
/* Optional integration-owned sink, called only on failure. It must not retain
 * source/reply pointers. Reasons: 1 source, 2 index, 3 allocation, 4/5 packet
 * modes, 6 decoder OPEN. Ordinary builds need no diagnostic implementation. */
void vv_fsb_open_failure(const vv_fsb_source *source, unsigned reason,
                         unsigned detail, unsigned allocation_bytes,
                         int transport, const vv_job_reply *reply);
#endif

/* Optional setup-only helper; link the packet decoder when using it. No audio
 * is decoded. Cache the result for sources with identical setup/format. */
int vv_fsb_read_packet_modes(const vv_fsb_source *source, const unsigned char *setup,
                             size_t setup_bytes, vv_packet_modes *modes);

/* Callback contexts and optional seekpoints must outlive the stream. Other
 * source fields/setup are copied or consumed during open. */
vv_fsb_stream *vv_fsb_stream_open(const vv_fsb_source *source,
                                 const unsigned char *setup, size_t setup_bytes,
                                 vv_fsb_job_fn execute, void *job_context);

/* The returned window lasts until the next call. Reads outside the retained
 * windows restart at the nearest earlier anchor and decode its preroll packet
 * when needed. Packet modes allow distant seeks to scan headers instead of
 * decoding skipped audio. If neither modes nor an index is available, seeking
 * replays from the beginning. The caller supplies an index matching these packets. */
int vv_fsb_stream_window(vv_fsb_stream *stream, uint32_t offset,
                         const unsigned char **data, unsigned *available);

/* Limit newly decoded windows without changing the allocated cache. The limit
 * must be a whole number of PCM frames, between one frame and VV_FSB_PCM_BYTES.
 * Existing cached windows may return more bytes. Seeking can require multiple
 * windows, so this bounds each decode batch rather than the whole call's time. */
int vv_fsb_stream_window_limit(vv_fsb_stream *stream, uint32_t offset,
                               unsigned window_bytes,
                               const unsigned char **data, unsigned *available);
int vv_fsb_stream_close(vv_fsb_stream *stream);

#ifdef __cplusplus
}
#endif

#endif
