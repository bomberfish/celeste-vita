#ifndef VNZ_VORBIS_LAYOUT_H
#define VNZ_VORBIS_LAYOUT_H

#include "vnz_vorbis_index.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t alignment;
    uint32_t guard_bytes;
    uint32_t offset_gap;
    int force_streaming;
} vv_fsb_layout_options;

typedef struct {
    uint32_t offset, bytes, frames, channels;
} vv_pcm_sample;

typedef struct {
    uint32_t file_bytes, prefix_bytes, tail_offset, tail_bytes, count;
    unsigned char *prefix, *tail;
    vv_pcm_sample *samples;
} vv_fsb_layout;

/* Build only metadata for a virtual PCM16 view of an original Vorbis bank.
 * The index must describe the same immutable source. Audio is neither read nor
 * allocated here; the file callback supplies decoded PCM and zero-filled gaps.
 * RIFF/FEV and standalone FSB5 are supported within FMOD's 32-bit file limit.
 * On failure the output is empty. Clear a successful layout before reusing it. */
int vv_fsb_layout_build(vv_fsb_read_fn read_at, void *context, uint64_t file_bytes,
                        const vv_fsb_index *index, const vv_fsb_layout_options *options,
                        vv_fsb_layout *layout);
void vv_fsb_layout_clear(vv_fsb_layout *layout);

#ifdef __cplusplus
}
#endif

#endif
