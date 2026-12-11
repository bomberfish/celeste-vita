/* File cursor for the generated PCM view. Container and decoder lifetimes
 * belong to the caller; this layer only maps virtual byte ranges. */
#include "vnz_vorbis_view.h"
#include <string.h>

int vv_fsb_view_init(vv_fsb_view *view, const vv_fsb_layout *layout,
                      vv_pcm_window_fn window, void *context)
{
    if (!view)
        return VV_INVALID;
    memset(view, 0, sizeof(*view));
    if (!layout || !window || layout->prefix_bytes > layout->tail_offset ||
        layout->tail_offset > layout->file_bytes ||
        layout->tail_bytes != layout->file_bytes - layout->tail_offset ||
        (layout->prefix_bytes && !layout->prefix) ||
        (layout->tail_bytes && !layout->tail) || (layout->count && !layout->samples))
        return VV_INVALID;
    uint32_t end = layout->prefix_bytes;
    for (uint32_t i = 0; i < layout->count; ++i) {
        const vv_pcm_sample *sample = &layout->samples[i];
        if (sample->offset < end || sample->offset > layout->tail_offset ||
            sample->bytes > layout->tail_offset - sample->offset || !sample->frames ||
            sample->channels < 1 || sample->channels > 2 ||
            (uint64_t) sample->frames * sample->channels * 2 != sample->bytes)
            return VV_INVALID;
        end = sample->offset + sample->bytes;
    }
    view->layout = layout;
    view->window = window;
    view->context = context;
    view->sample = UINT32_MAX;
    return VV_OK;
}

int vv_fsb_view_seek(vv_fsb_view *view, uint32_t position)
{
    if (!view || !view->layout || position > view->layout->file_bytes)
        return VV_INVALID;
    view->position = position;
    return VV_OK;
}

static uint32_t find_sample(vv_fsb_view *view)
{
    const vv_fsb_layout *layout = view->layout;
    uint32_t position = view->position;
    if (view->sample < layout->count) {
        const vv_pcm_sample *sample = &layout->samples[view->sample];
        if (position >= sample->offset && position - sample->offset < sample->bytes)
            return view->sample;
    }
    // Find the first sample whose end follows this position. The position
    // may still be in the padding immediately before that sample.
    uint32_t low = 0, high = layout->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        const vv_pcm_sample *sample = &layout->samples[middle];
        if (position >= sample->offset + sample->bytes)
            low = middle + 1;
        else
            high = middle;
    }
    view->sample = low;
    return low;
}

int vv_fsb_view_read(vv_fsb_view *view, void *output, unsigned requested,
                      unsigned *received)
{
    if (!received)
        return VV_INVALID;
    *received = 0;
    if (!view || !view->layout || (!output && requested))
        return VV_INVALID;
    const vv_fsb_layout *layout = view->layout;
    unsigned remaining = layout->file_bytes - view->position;
    if (remaining > requested)
        remaining = requested;
    while (remaining) {
        const unsigned char *data = NULL;
        unsigned available;
        uint32_t position = view->position;
        if (position < layout->prefix_bytes) {
            data = layout->prefix + position;
            available = layout->prefix_bytes - position;
        } else if (position >= layout->tail_offset) {
            data = layout->tail + position - layout->tail_offset;
            available = layout->file_bytes - position;
        } else {
            uint32_t index = find_sample(view);
            if (index == layout->count) {
                available = layout->tail_offset - position;
            } else if (position < layout->samples[index].offset) {
                available = layout->samples[index].offset - position;
            } else {
                const vv_pcm_sample *sample = &layout->samples[index];
                unsigned offset = position - sample->offset;
                int result = view->window(view->context, index, offset, &data, &available);
                if (result)
                    return result;
                if (!data || !available || available > sample->bytes - offset)
                    return VV_INVALID;
            }
        }
        if (available > remaining)
            available = remaining;
        if (data)
            memcpy((unsigned char *) output + *received, data, available);
        else
            memset((unsigned char *) output + *received, 0, available);
        view->position += available;
        *received += available;
        remaining -= available;
    }
    return VV_OK;
}
