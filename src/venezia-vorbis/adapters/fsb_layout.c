#include "vnz_vorbis_layout.h"
#include <stdlib.h>
#include <string.h>

#define METADATA_LIMIT (16u * 1024 * 1024)

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static void write32(unsigned char *data, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        data[i] = (unsigned char) (value >> (i * 8));
}

typedef struct {
    unsigned char *prefix;
    uint32_t prefix_bytes, fsb_offset, old_fsb_bytes, new_fsb_bytes, sample_count;
    int force_streaming;
    unsigned sndh_count;
} BankPatch;

static int patch_chunks(BankPatch *patch, uint64_t start, uint64_t end, unsigned depth)
{
    if (depth > 32)
        return -1;
    int64_t delta = (int64_t) patch->new_fsb_bytes - patch->old_fsb_bytes;
    while (start < end && start < patch->prefix_bytes) {
        if (end - start < 8 || patch->prefix_bytes - start < 8)
            return -1;
        unsigned char *header = patch->prefix + start;
        uint32_t size = read32(header + 4);
        uint64_t body = start + 8, next = body + size + (size & 1);
        if (next > end)
            return -1;
        if (body <= patch->fsb_offset && patch->fsb_offset < body + size) {
            int64_t changed = size + delta;
            if (changed < 0 || changed > UINT32_MAX)
                return -1;
            write32(header + 4, (uint32_t) changed);
        }
        if (!memcmp(header, "RIFF", 4) || !memcmp(header, "LIST", 4)) {
            if (size < 4 || body + 4 > patch->prefix_bytes ||
                patch_chunks(patch, body + 4, body + size, depth + 1))
                return -1;
        } else if (!memcmp(header, "SNDH", 4)) {
            if (size != 12 || body + size > patch->prefix_bytes)
                return -1;
            unsigned char *record = patch->prefix + body;
            if (read32(record + 4) != patch->fsb_offset ||
                read32(record + 8) != patch->old_fsb_bytes || patch->sndh_count++)
                return -1;
            write32(record + 8, patch->new_fsb_bytes);
        } else if (!memcmp(header, "WAV ", 4) && patch->force_streaming) {
            if (size != 30 || body + size > patch->prefix_bytes)
                return -1;
            unsigned char *wave = patch->prefix + body;
            if (read32(wave + 16) != 12 || wave[20] || wave[21] ||
                read32(wave + 22) >= patch->sample_count ||
                (read32(wave + 26) != 0 && read32(wave + 26) != 2))
                return -1;
            write32(wave + 26, 2);
        }
        start = next;
    }
    return 0;
}

void vv_fsb_layout_clear(vv_fsb_layout *layout)
{
    if (!layout)
        return;
    free(layout->prefix);
    free(layout->tail);
    free(layout->samples);
    memset(layout, 0, sizeof(*layout));
}

int vv_fsb_layout_build(vv_fsb_read_fn read_at, void *context, uint64_t file_bytes,
                        const vv_fsb_index *index, const vv_fsb_layout_options *options,
                        vv_fsb_layout *layout)
{
    if (!layout)
        return -1;
    memset(layout, 0, sizeof(*layout));
    if (!read_at || !index || !options || file_bytes > UINT32_MAX ||
        (options->alignment != 32 && options->alignment != 2048) ||
        options->guard_bytes % options->alignment || options->offset_gap % options->alignment)
        return -1;
    uint64_t fsb_offset, fsb_bytes;
    unsigned char header[60];
    if (vv_fsb_locate(read_at, context, file_bytes, &fsb_offset, &fsb_bytes) ||
        fsb_bytes < sizeof(header) || (fsb_offset && (fsb_bytes & 1)) ||
        fsb_offset > METADATA_LIMIT ||
        read_at(context, fsb_offset, header, sizeof(header)) ||
        read32(header + 4) != 1 || read32(header + 24) != 15)
        return -1;
    uint32_t count = read32(header + 8), old_headers = read32(header + 12);
    uint32_t names = read32(header + 16), old_payload = read32(header + 20);
    uint64_t old_prefix = fsb_offset + 60 + old_headers + names;
    if (!count || count != vv_fsb_index_count(index) ||
        old_prefix > METADATA_LIMIT || old_headers < (uint64_t) count * 8 ||
        60 + (uint64_t) old_headers + names + old_payload != fsb_bytes ||
        fsb_bytes > file_bytes - fsb_offset)
        return -1;

    unsigned char *original = malloc((size_t) old_prefix);
    unsigned char *converted = malloc(old_headers);
    layout->samples = calloc(count, sizeof(*layout->samples));
    if (!original || !converted || !layout->samples)
        goto failed;
    if (read_at(context, 0, original, (size_t) old_prefix))
        goto failed;
    const unsigned char *source = original + fsb_offset + 60;
    uint32_t input = 0, output = 0;
    uint64_t payload = options->offset_gap;
    for (unsigned i = 0; i < count; ++i) {
        const vv_fsb_sample *sample = vv_fsb_index_sample(index, i);
        if (old_headers - input < 8 || !sample || !sample->source.frames ||
            sample->source.channels < 1 || sample->source.channels > 2)
            goto failed;
        uint64_t bits = read32(source + input) | (uint64_t) read32(source + input + 4) << 32;
        uint64_t bytes = (uint64_t) sample->source.frames * sample->source.channels * 2;
        if ((bits >> 34) != sample->source.frames || payload / 32 > 0x07ffffff ||
            payload + bytes > UINT32_MAX)
            goto failed;
        layout->samples[i] = (vv_pcm_sample) {
            (uint32_t) payload, (uint32_t) bytes, sample->source.frames, sample->source.channels
        };
        payload += (bytes + options->alignment - 1) & -(uint64_t) options->alignment;
        payload += options->guard_bytes;
        if (payload > UINT32_MAX)
            goto failed;
        uint32_t sample_start = output, last_chunk = 0;
        uint64_t offset_mask = (uint64_t) 0x07ffffff << 7;
        unsigned more = bits & 1, have_vorbis = 0;
        bits = (bits & ~(offset_mask | 1)) | ((uint64_t) layout->samples[i].offset / 32 << 7);
        write32(converted + output, (uint32_t) bits);
        write32(converted + output + 4, (uint32_t) (bits >> 32));
        input += 8;
        output += 8;
        while (more) {
            if (old_headers - input < 4)
                goto failed;
            uint32_t chunk = read32(source + input);
            uint32_t bytes = (chunk >> 1) & 0xffffff;
            input += 4;
            more = chunk & 1;
            if (bytes > old_headers - input)
                goto failed;
            if ((chunk >> 25) == 11) {
                if (have_vorbis++ || bytes < 8 || read32(source + input) != sample->setup_crc)
                    goto failed;
            } else {
                /* Rebuild continuation bits after removing the Vorbis chunk. */
                if (last_chunk)
                    converted[last_chunk] |= 1;
                else
                    converted[sample_start] |= 1;
                last_chunk = output;
                write32(converted + output, chunk & ~1u);
                memcpy(converted + output + 4, source + input, bytes);
                output += 4 + bytes;
            }
            input += bytes;
        }
        if (!have_vorbis)
            goto failed;
    }
    if (input != old_headers)
        goto failed;

    uint64_t prefix = fsb_offset + 60 + output + names;
    uint32_t padding = options->alignment > 32 ?
        (uint32_t) (-prefix & (options->alignment - 1)) : 0;
    prefix += padding;
    uint64_t tail_bytes = file_bytes - fsb_offset - fsb_bytes;
    uint64_t total = prefix + payload + tail_bytes;
    if (prefix + tail_bytes > METADATA_LIMIT || total > UINT32_MAX)
        goto failed;
    layout->file_bytes = (uint32_t) total;
    layout->prefix_bytes = (uint32_t) prefix;
    layout->tail_offset = (uint32_t) (prefix + payload);
    layout->tail_bytes = (uint32_t) tail_bytes;
    layout->count = count;
    layout->prefix = calloc(1, (size_t) prefix);
    layout->tail = malloc(tail_bytes ? (size_t) tail_bytes : 1);
    if (!layout->prefix || !layout->tail)
        goto failed;
    memcpy(layout->prefix, original, (size_t) fsb_offset + 60);
    memcpy(layout->prefix + fsb_offset + 60, converted, output);
    memcpy(layout->prefix + fsb_offset + 60 + output,
           original + fsb_offset + 60 + old_headers, names);
    unsigned char *new_header = layout->prefix + fsb_offset;
    write32(new_header + 12, output);
    write32(new_header + 16, names + padding);
    write32(new_header + 20, (uint32_t) payload);
    write32(new_header + 24, 2); /* FSB5 PCM16, not the FMOD API format enum. */
    if (tail_bytes && read_at(context, fsb_offset + fsb_bytes, layout->tail, (size_t) tail_bytes))
        goto failed;
    for (unsigned i = 0; i < count; ++i)
        layout->samples[i].offset += (uint32_t) prefix;
    if (fsb_offset) {
        BankPatch patch = {layout->prefix, (uint32_t) fsb_offset, (uint32_t) fsb_offset,
                          (uint32_t) fsb_bytes, (uint32_t) (prefix - fsb_offset + payload),
                          count, options->force_streaming, 0};
        if (patch_chunks(&patch, 0, file_bytes, 0) || patch.sndh_count != 1)
            goto failed;
    }
    free(original);
    free(converted);
    return 0;

failed:
    free(original);
    free(converted);
    vv_fsb_layout_clear(layout);
    return -1;
}
