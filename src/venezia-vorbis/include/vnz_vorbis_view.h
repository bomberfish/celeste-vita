#ifndef VNZ_VORBIS_VIEW_H
#define VNZ_VORBIS_VIEW_H

#include "vnz_vorbis_layout.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Return a borrowed PCM window starting at the requested sample byte offset.
 * It stays readable until the next callback. Return zero on success. */
typedef int (*vv_pcm_window_fn)(void *context, unsigned sample, unsigned offset,
                               const unsigned char **data, unsigned *available);

typedef struct {
    const vv_fsb_layout *layout;
    vv_pcm_window_fn window;
    void *context;
    uint32_t position, sample;
} vv_fsb_view;

/* Validate and borrow immutable layout metadata. No audio is decoded here.
 * The layout, callback and context must outlive this per-file cursor.
 * Calls on one cursor must be serialized; separate cursors share no state. */
int vv_fsb_view_init(vv_fsb_view *view, const vv_fsb_layout *layout,
                      vv_pcm_window_fn window, void *context);
int vv_fsb_view_seek(vv_fsb_view *view, uint32_t position);

/* Reads prefix/suffix metadata, PCM windows and zero-filled alignment gaps.
 * EOF is a successful short read. On callback failure, position and received
 * retain only the successfully copied prefix, so the caller can retry.
 * PCM callbacks are never invoked for metadata, padding, EOF or zero bytes. */
int vv_fsb_view_read(vv_fsb_view *view, void *output, unsigned requested,
                      unsigned *received);

#ifdef __cplusplus
}
#endif

#endif
