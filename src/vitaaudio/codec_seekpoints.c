#include "codec_seekpoints.h"
#include <stdlib.h>

static uint32_t read32(const unsigned char *data)
{
    return (uint32_t) data[0] | (uint32_t) data[1] << 8 |
        (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

int codec_seekpoints_copy(const unsigned char *chunk, size_t bytes, uint32_t crc,
                          const vv_fsb_source *source, vv_fsb_seekpoint **points,
                          unsigned *count)
{
    if (!points || !count)
        return -1;
    *points = NULL;
    *count = 0;
    if (!chunk || !source || !crc || !source->frames || source->bytes < 2 ||
        bytes < 8 || bytes - 8 > CODEC_SEEKPOINT_BYTES || (bytes & 7) ||
        read32(chunk) != crc || read32(chunk + 4) != bytes - 8)
        return -1;
    unsigned capacity = (unsigned) (bytes - 8) / 8;
    if (!capacity)
        return 0;
    vv_fsb_seekpoint *copy = malloc(capacity * sizeof(*copy));
    if (!copy)
        return -1;
    unsigned used = 0;
    for (unsigned i = 0; i < capacity; ++i) {
        uint32_t frame = read32(chunk + 8 + i * 8);
        uint32_t offset = read32(chunk + 12 + i * 8);
        /* Match the container parser's treatment of the trimmed EOS anchor. */
        if (!frame || frame >= source->frames)
            continue;
        if (offset > source->bytes - 2 || (used &&
            (frame <= copy[used - 1].frame || offset <= copy[used - 1].packet_offset))) {
            free(copy);
            return -1;
        }
        copy[used++] = (vv_fsb_seekpoint) {frame, offset};
    }
    if (!used) {
        free(copy);
        return 0;
    }
    *points = copy;
    *count = used;
    return 0;
}
