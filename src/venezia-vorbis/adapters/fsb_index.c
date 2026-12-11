#include "vnz_vorbis_index.h"
#include <stdlib.h>
#include <string.h>

#define MAX_SAMPLES 65536u
#define MAX_SEEKPOINTS 1048576u

struct vv_fsb_index {
    vv_fsb_sample *samples;
    vv_fsb_seekpoint *points;
    unsigned count, point_count, point_capacity;
};

typedef struct {
    vv_fsb_read_fn read_at;
    void *context;
    uint64_t base;
    uint32_t size, position, cache_start, cached;
    unsigned char cache[4096];
} HeaderReader;

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

int vv_fsb_locate(vv_fsb_read_fn read_at, void *context, uint64_t file_bytes,
                   uint64_t *offset, uint64_t *bytes)
{
    if (!offset || !bytes)
        return -1;
    *offset = *bytes = 0;
    unsigned char header[12];
    if (!read_at || file_bytes < sizeof(header) ||
        read_at(context, 0, header, sizeof(header)))
        return -1;
    if (!memcmp(header, "FSB5", 4)) {
        *bytes = file_bytes;
        return 0;
    }
    if (memcmp(header, "RIFF", 4) || memcmp(header + 8, "FEV ", 4) ||
        (uint64_t) read32(header + 4) + 8 != file_bytes)
        return -1;

    uint64_t position = 12, found = 0, length = 0;
    while (position < file_bytes) {
        if (file_bytes - position < 8 || read_at(context, position, header, 8))
            return -1;
        uint32_t size = read32(header + 4);
        position += 8;
        if ((uint64_t) size + (size & 1) > file_bytes - position)
            return -1;
        if (!memcmp(header, "SND ", 4)) {
            unsigned padding = (unsigned) ((32 - (position & 31)) & 31);
            unsigned char prefix[35];
            if (found || size < padding + 4 ||
                read_at(context, position, prefix, padding + 4) ||
                memcmp(prefix + padding, "FSB5", 4))
                return -1;
            for (unsigned i = 0; i < padding; ++i) {
                if (prefix[i])
                    return -1;
            }
            found = position + padding;
            length = size - padding;
        }
        position += (uint64_t) size + (size & 1);
    }
    if (!found)
        return -1;
    *offset = found;
    *bytes = length;
    return 0;
}

static int take(HeaderReader *reader, void *output, unsigned bytes)
{
    if (bytes > reader->size - reader->position)
        return -1;
    unsigned char *destination = output;
    while (bytes) {
        if (reader->position < reader->cache_start ||
            reader->position - reader->cache_start >= reader->cached) {
            reader->cache_start = reader->position;
            reader->cached = reader->size - reader->position;
            if (reader->cached > sizeof(reader->cache))
                reader->cached = sizeof(reader->cache);
            if (reader->read_at(reader->context, reader->base + reader->position,
                                reader->cache, reader->cached))
                return -1;
        }
        unsigned within = reader->position - reader->cache_start;
        unsigned copied = reader->cached - within;
        if (copied > bytes)
            copied = bytes;
        memcpy(destination, reader->cache + within, copied);
        destination += copied;
        reader->position += copied;
        bytes -= copied;
    }
    return 0;
}

static int append_point(vv_fsb_index *index, uint32_t frame, uint32_t offset)
{
    if (index->point_count == index->point_capacity) {
        unsigned capacity = index->point_capacity ? index->point_capacity * 2 : 64;
        if (capacity > MAX_SEEKPOINTS)
            return -1;
        void *grown = realloc(index->points, capacity * sizeof(*index->points));
        if (!grown)
            return -1;
        index->points = grown;
        index->point_capacity = capacity;
    }
    index->points[index->point_count++] = (vv_fsb_seekpoint) { frame, offset };
    return 0;
}

vv_fsb_index *vv_fsb_index_open(vv_fsb_read_fn read_at, void *context,
                               uint64_t offset, uint64_t bytes, uint8_t block_sizes)
{
    static const uint32_t rates[] = {
        0, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000
    };
    unsigned char header[60];
    unsigned small = block_sizes & 15, large = block_sizes >> 4;
    if (!read_at || bytes < sizeof(header) || bytes > UINT64_MAX - offset ||
        small < 6 || large < small || large > 13 ||
        read_at(context, offset, header, sizeof(header)) ||
        memcmp(header, "FSB5", 4) || read32(header + 4) != 1 || read32(header + 24) != 15)
        return NULL;
    uint32_t count = read32(header + 8), header_bytes = read32(header + 12);
    uint32_t name_bytes = read32(header + 16), data_bytes = read32(header + 20);
    uint64_t payload = sizeof(header) + (uint64_t) header_bytes + name_bytes;
    if (!count || count > MAX_SAMPLES || header_bytes < count * 8 ||
        payload > bytes || data_bytes > bytes - payload || !data_bytes)
        return NULL;
    vv_fsb_index *index = calloc(1, sizeof(*index));
    if (!index)
        return NULL;
    index->count = count;
    index->samples = calloc(count, sizeof(*index->samples));
    if (!index->samples)
        goto failed;
    HeaderReader reader = { .read_at = read_at, .context = context,
                            .base = offset + sizeof(header), .size = header_bytes };
    for (unsigned i = 0; i < count; ++i) {
        unsigned char packed[8];
        if (take(&reader, packed, sizeof(packed)))
            goto failed;
        uint64_t bits = read32(packed) | (uint64_t) read32(packed + 4) << 32;
        unsigned rate = (bits >> 1) & 15;
        uint64_t position = ((bits >> 7) & 0x07ffffff) * 32;
        vv_fsb_sample *sample = &index->samples[i];
        sample->source = (vv_fsb_source) {
            .read_at = read_at, .context = context,
            .offset = offset + payload + position,
            .frames = (uint32_t) (bits >> 34), .channels = ((bits >> 5) & 3) + 1,
            .rate = rate < sizeof(rates) / sizeof(rates[0]) ? rates[rate] : 0,
            .block_sizes = block_sizes
        };
        if (position >= data_bytes || (i && sample->source.offset <= index->samples[i - 1].source.offset))
            goto failed;
        if (i)
            index->samples[i - 1].source.bytes =
                (uint32_t) (sample->source.offset - index->samples[i - 1].source.offset);
        unsigned more = bits & 1, have_setup = 0;
        while (more) {
            if (take(&reader, packed, 4))
                goto failed;
            uint32_t chunk = read32(packed), size = (chunk >> 1) & 0xffffff;
            unsigned type = chunk >> 25;
            more = chunk & 1;
            if (size > reader.size - reader.position)
                goto failed;
            if (type == 11) {
                if (have_setup++ || size < 8 || take(&reader, packed, 8))
                    goto failed;
                sample->setup_crc = read32(packed);
                uint32_t seek_bytes = read32(packed + 4);
                if (!sample->setup_crc || seek_bytes != size - 8 || (seek_bytes & 7))
                    goto failed;
                uint32_t previous_frame = 0, previous_position = 0;
                for (uint32_t j = 0; j < seek_bytes / 8; ++j) {
                    if (take(&reader, packed, 8))
                        goto failed;
                    uint32_t frame = read32(packed), point = read32(packed + 4);
                    /* FMOD's final block anchor may be beyond EOS trimming. */
                    if (!frame || frame >= sample->source.frames)
                        continue;
                    if (sample->source.seekpoint_count &&
                        (frame <= previous_frame || point <= previous_position))
                        goto failed;
                    if (append_point(index, frame, point))
                        goto failed;
                    ++sample->source.seekpoint_count;
                    previous_frame = frame;
                    previous_position = point;
                }
            } else if (type == 1 || type == 2) {
                unsigned expected = type == 1 ? 1 : 4;
                if (size != expected || take(&reader, packed, expected))
                    goto failed;
                if (type == 1)
                    sample->source.channels = packed[0];
                else
                    sample->source.rate = read32(packed);
            } else {
                reader.position += size;
            }
        }
        if (!have_setup || !sample->source.frames || sample->source.channels < 1 ||
            sample->source.channels > 2 || !sample->source.rate || sample->source.rate > 192000)
            goto failed;
    }
    if (reader.position != reader.size)
        goto failed;
    index->samples[count - 1].source.bytes =
        (uint32_t) (offset + payload + data_bytes - index->samples[count - 1].source.offset);
    unsigned point = 0;
    for (unsigned i = 0; i < count; ++i) {
        vv_fsb_source *source = &index->samples[i].source;
        if (source->bytes < 2)
            goto failed;
        source->seekpoints = source->seekpoint_count ? index->points + point : NULL;
        for (unsigned j = 0; j < source->seekpoint_count; ++j) {
            if (source->seekpoints[j].packet_offset > source->bytes - 2)
                goto failed;
        }
        point += source->seekpoint_count;
    }
    return index;
failed:
    vv_fsb_index_close(index);
    return NULL;
}

unsigned vv_fsb_index_count(const vv_fsb_index *index)
{
    return index ? index->count : 0;
}

const vv_fsb_sample *vv_fsb_index_sample(const vv_fsb_index *index, unsigned sample)
{
    return index && sample < index->count ? &index->samples[sample] : NULL;
}

void vv_fsb_index_close(vv_fsb_index *index)
{
    if (index) {
        free(index->points);
        free(index->samples);
        free(index);
    }
}
