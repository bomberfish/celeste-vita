/* Compare virtual reads against a materialized independent file, including
 * sparse high offsets and callback failures after partially copied metadata. */
#include "vnz_vorbis_view.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REQUIRE(condition) do { \
    if (!(condition)) { \
        fprintf(stderr, "View check failed at line %u\n", __LINE__); \
        exit(1); \
    } \
} while (0)

typedef struct {
    vv_fsb_layout *layout;
    unsigned char *reference;
    unsigned calls, mode;
} context;

static int sample_window(void *opaque, unsigned index, unsigned offset,
                          const unsigned char **data, unsigned *available)
{
    context *source = opaque;
    ++source->calls;
    if (source->mode == 1)
        return VV_BAD_PACKET;
    const vv_pcm_sample *sample = &source->layout->samples[index];
    REQUIRE(offset < sample->bytes);
    *data = source->reference + sample->offset + offset;
    *available = sample->bytes - offset;
    if (*available > 13)
        *available = 13;
    if (source->mode == 2)
        *available = 0;
    if (source->mode == 3)
        *available = sample->bytes - offset + 1;
    if (source->mode == 4)
        *data = NULL;
    return VV_OK;
}

static unsigned random_word(unsigned *state)
{
    *state = *state * 1664525u + 1013904223u;
    return *state;
}

int main(void)
{
    unsigned char prefix[31], tail[17];
    for (unsigned i = 0; i < sizeof(prefix); ++i)
        prefix[i] = 0x80 + i;
    for (unsigned i = 0; i < sizeof(tail); ++i)
        tail[i] = 0x40 + i;
    vv_pcm_sample samples[5000];
    unsigned end = sizeof(prefix);
    for (unsigned i = 0; i < 5000; ++i) {
        unsigned channels = 1 + i % 2;
        samples[i] = (vv_pcm_sample) {end + i % 7, (3 + i % 29) * channels * 2,
                                     3 + i % 29, channels};
        end = samples[i].offset + samples[i].bytes;
    }
    vv_fsb_layout layout = {
        .file_bytes = end + 11 + sizeof(tail), .prefix_bytes = sizeof(prefix),
        .tail_offset = end + 11, .tail_bytes = sizeof(tail), .count = 5000,
        .prefix = prefix, .tail = tail, .samples = samples
    };
    unsigned char *golden = calloc(1, layout.file_bytes);
    unsigned char *output = malloc(layout.file_bytes);
    REQUIRE(golden && output);
    memcpy(golden, prefix, sizeof(prefix));
    memcpy(golden + layout.tail_offset, tail, sizeof(tail));
    for (unsigned i = 0; i < layout.count; ++i) {
        for (unsigned byte = 0; byte < samples[i].bytes; ++byte)
            golden[samples[i].offset + byte] = (i * 37 + byte * 11) & 255;
    }
    context source = {&layout, golden, 0, 0};
    vv_fsb_view view;
    REQUIRE(vv_fsb_view_init(&view, &layout, sample_window, &source) == VV_OK);
    unsigned received;
    REQUIRE(vv_fsb_view_read(&view, output, layout.file_bytes, &received) == VV_OK);
    REQUIRE(received == layout.file_bytes && !memcmp(output, golden, received));
    unsigned seed = 42;
    for (unsigned i = 0; i < 20000; ++i) {
        unsigned position = random_word(&seed) % (layout.file_bytes + 1);
        unsigned requested = random_word(&seed) % 2049;
        unsigned expected = layout.file_bytes - position;
        if (expected > requested)
            expected = requested;
        REQUIRE(vv_fsb_view_seek(&view, position) == VV_OK);
        REQUIRE(vv_fsb_view_read(&view, output, requested, &received) == VV_OK);
        REQUIRE(received == expected && view.position == position + expected);
        REQUIRE(!memcmp(output, golden + position, expected));
    }
    unsigned calls = source.calls;
    REQUIRE(vv_fsb_view_read(&view, NULL, 0, &received) == VV_OK && !received);
    REQUIRE(vv_fsb_view_seek(&view, layout.file_bytes) == VV_OK);
    REQUIRE(vv_fsb_view_read(&view, output, 100, &received) == VV_OK && !received);
    REQUIRE(source.calls == calls);
    REQUIRE(vv_fsb_view_seek(&view, layout.file_bytes + 1) == VV_INVALID);
    REQUIRE(view.position == layout.file_bytes);

    for (unsigned mode = 1; mode <= 4; ++mode) {
        source.mode = mode;
        REQUIRE(vv_fsb_view_seek(&view, 0) == VV_OK);
        REQUIRE(vv_fsb_view_read(&view, output, 100, &received) != VV_OK);
        REQUIRE(received == samples[0].offset && view.position == received);
        REQUIRE(!memcmp(output, golden, received));
        source.mode = 0;
        unsigned partial;
        REQUIRE(vv_fsb_view_read(&view, output + received, 100 - received, &partial) == VV_OK);
        REQUIRE(received + partial == 100 && !memcmp(output, golden, 100));
    }
    vv_fsb_layout invalid = layout;
    invalid.tail_bytes++;
    REQUIRE(vv_fsb_view_init(&view, &invalid, sample_window, &source) == VV_INVALID);
    REQUIRE(!view.layout);
    REQUIRE(vv_fsb_view_read(&view, output, 1, &received) == VV_INVALID && !received);
    invalid = layout;
    invalid.prefix = NULL;
    REQUIRE(vv_fsb_view_init(&view, &invalid, sample_window, &source) == VV_INVALID);
    unsigned original_offset = samples[1].offset;
    samples[1].offset = samples[0].offset;
    REQUIRE(vv_fsb_view_init(&view, &layout, sample_window, &source) == VV_INVALID);
    samples[1].offset = original_offset;

    // A virtual bank can be near FMOD's 32-bit size limit without allocating
    // the gap. These reads must never call the decoder or wrap the cursor.
    vv_fsb_layout sparse = {
        .file_bytes = UINT32_MAX, .tail_offset = UINT32_MAX - sizeof(tail),
        .tail_bytes = sizeof(tail), .tail = tail
    };
    REQUIRE(vv_fsb_view_init(&view, &sparse, sample_window, &source) == VV_OK);
    REQUIRE(vv_fsb_view_seek(&view, UINT32_MAX - sizeof(tail) - 5) == VV_OK);
    calls = source.calls;
    REQUIRE(vv_fsb_view_read(&view, output, 100, &received) == VV_OK);
    REQUIRE(received == 5 + sizeof(tail) && view.position == UINT32_MAX);
    REQUIRE(!memcmp(output, "\0\0\0\0\0", 5) && !memcmp(output + 5, tail, sizeof(tail)));
    REQUIRE(source.calls == calls);
    free(output);
    free(golden);
    puts("PASS virtual file: 5000 samples, 20000 random reads, partial failures and high offsets");
    return 0;
}
