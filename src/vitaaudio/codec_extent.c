#include "codec_extent.h"
#include <string.h>

typedef struct {
    const vv_fsb_source *source;
    uint32_t start, bytes;
    unsigned char data[4096];
} TailReader;

static int read_bytes(TailReader *reader, uint32_t offset, void *output, unsigned bytes)
{
    if (offset > reader->source->bytes || bytes > reader->source->bytes - offset)
        return -1;
    unsigned char *destination = output;
    while (bytes) {
        if (offset < reader->start || offset - reader->start >= reader->bytes) {
            unsigned count = reader->source->bytes - offset;
            if (count > sizeof(reader->data))
                count = sizeof(reader->data);
            reader->bytes = 0;
            if (reader->source->read_at(reader->source->context,
                    reader->source->offset + offset, reader->data, count))
                return -1;
            reader->start = offset;
            reader->bytes = count;
        }
        unsigned within = offset - reader->start;
        unsigned count = reader->bytes - within;
        if (count > bytes)
            count = bytes;
        memcpy(destination, reader->data + within, count);
        destination += count;
        offset += count;
        bytes -= count;
    }
    return 0;
}

int codec_encoded_extent_tail(const vv_fsb_source *source, uint32_t *frames,
                               uint32_t *trailing_bytes)
{
    if (!frames)
        return -1;
    *frames = 0;
    if (trailing_bytes)
        *trailing_bytes = 0;
    if (!source || !source->read_at || source->bytes < 3 || !source->frames ||
        source->offset > UINT64_MAX - source->bytes || source->channels < 1 ||
        source->channels > 2 || source->frames > UINT32_MAX / (source->channels * 2) ||
        !source->packet_modes ||
        (source->seekpoint_count && !source->seekpoints))
        return -1;
    const vv_packet_modes *modes = source->packet_modes;
    unsigned small = modes->block_sizes & 15, large = modes->block_sizes >> 4;
    if (!modes->mode_count || modes->mode_count > 64 || modes->mode_bits > 6 ||
        (1u << modes->mode_bits) < modes->mode_count || small < 6 ||
        large > 13 || small > large || modes->block_sizes != source->block_sizes)
        return -1;
    for (unsigned i = 0; i < modes->mode_count; ++i) {
        if (modes->block_flags[i] > 1)
            return -1;
    }

    uint32_t offset = 0, total = 0;
    if (source->seekpoint_count) {
        const vv_fsb_seekpoint *last = &source->seekpoints[source->seekpoint_count - 1];
        if (!last->frame || last->frame >= source->frames || last->packet_offset > source->bytes - 3)
            return -1;
        offset = last->packet_offset;
        total = last->frame;
    }
    TailReader reader = {.source = source};
    unsigned previous = 0;
    while (offset < source->bytes) {
        unsigned char header[2] = {0};
        unsigned remaining = source->bytes - offset;
        if (read_bytes(&reader, offset, header, remaining < 2 ? remaining : 2))
            return -1;
        unsigned bytes = header[0] | (unsigned) header[1] << 8;
        if (!bytes)
            break;
        if (remaining < 3 || bytes > remaining - 2)
            return -1;
        unsigned char first;
        if (read_bytes(&reader, offset + 2, &first, 1) || (first & 1))
            return -1;
        unsigned mode = (first >> 1) & ((1u << modes->mode_bits) - 1);
        if (mode >= modes->mode_count)
            return -1;
        unsigned block = 1u << (modes->block_flags[mode] ? large : small);
        unsigned step = previous ? (previous + block) / 4 : 0;
        if (step > UINT32_MAX / (source->channels * 2) - total)
            return -1;
        total += step;
        previous = block;
        offset += 2 + bytes;
    }
    /* The index identifies a preroll packet, whose first overlap is excluded.
     * Only the encoder's final partial block may extend past the FSB trim. */
    if (!previous || total < source->frames || total - source->frames > (1u << large))
        return -1;
    unsigned padding = source->bytes - offset;
    unsigned char tail[31];
    if (padding > sizeof(tail) || read_bytes(&reader, offset, tail, padding))
        return -1;
    for (unsigned i = 0; i < padding; ++i) {
        if (tail[i])
            return -1;
    }
    if (trailing_bytes)
        *trailing_bytes = padding;
    *frames = total;
    return 0;
}

int codec_encoded_extent(const vv_fsb_source *source, uint32_t *frames)
{
    return codec_encoded_extent_tail(source, frames, NULL);
}
