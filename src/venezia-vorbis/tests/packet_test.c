/* Compare full and fragmented PCM reads, then repeat after a decoder reset. */
#include "vnz_vorbis.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef VV_TEST_MEP_ARENA
static unsigned char arena[2 * 1024 * 1024] __attribute__((aligned(16)));
void vv_arena_init(void *, size_t);
size_t vv_arena_peak(void);
#endif

static unsigned read32(const unsigned char *p)
{
    return p[0] | (unsigned) p[1] << 8 | (unsigned) p[2] << 16 | (unsigned) p[3] << 24;
}

static unsigned char *blob(FILE *file, unsigned *size)
{
    unsigned char header[4];
    if (fread(header, 1, 4, file) != 4)
        return NULL;
    *size = read32(header);
    if (*size == 0 || *size > 256 * 1024)
        return NULL;
    unsigned char *data = malloc(*size);
    if (!data || fread(data, 1, *size, file) != *size) {
        free(data);
        return NULL;
    }
    return data;
}

static int decode(vv_decoder *decoder, FILE *file, unsigned expected,
                  int16_t *output, unsigned chunk)
{
    unsigned total = 0;
    unsigned channels = vv_decoder_channels(decoder);
    unsigned char count_bytes[4];
    if (fread(count_bytes, 1, 4, file) != 4)
        return -1;
    unsigned count = read32(count_bytes);
    for (unsigned packet = 0; packet < count; ++packet) {
        unsigned size;
        unsigned char *data = blob(file, &size);
        if (!data)
            return -1;
        int last = packet + 1 == count;
        int result = vv_decoder_submit(decoder, data, size,
                                        last ? (int64_t) expected : -1, last);
        free(data);
        if (result != VV_OK)
            return -1;
        int16_t pcm[2048 * 2];
        for (;;) {
            int got = vv_decoder_read(decoder, pcm, chunk);
            if (got < 0 || total + got > expected)
                return -1;
            if (!got)
                break;
            memcpy(output + total * channels, pcm, got * channels * sizeof(*pcm));
            total += got;
        }
    }
    return total == expected ? 0 : -1;
}

static int check_setup_lifetime(const unsigned char *headers[3], unsigned lengths[3],
                                FILE *file, long start, unsigned frames,
                                const int16_t *reference, int16_t *output, size_t bytes)
{
    vv_setup *setup = NULL;
    vv_decoder *first = NULL, *second = NULL;
    int result = -1;
    if (vv_setup_create(headers, lengths, &setup) != VV_OK ||
        vv_decoder_create_with_setup(setup, &first) != VV_OK ||
        vv_decoder_create_with_setup(setup, &second) != VV_OK)
        goto done;

    // Closing one decoder must leave the other decoder's tables intact.
    vv_decoder_destroy(first);
    first = NULL;
    if (fseek(file, start, SEEK_SET) ||
        decode(second, file, frames, output, 127) || memcmp(reference, output, bytes))
        goto done;
    vv_decoder_destroy(second);
    second = NULL;

    // Reuse a setup with no live decoders, then release the caller's reference.
    if (vv_decoder_create_with_setup(setup, &first) != VV_OK)
        goto done;
    vv_setup_release(setup);
    setup = NULL;
    for (unsigned pass = 0; pass < 2; ++pass) {
        if ((pass && vv_decoder_restart(first) != VV_OK) ||
            fseek(file, start, SEEK_SET) ||
            decode(first, file, frames, output, 513) || memcmp(reference, output, bytes))
            goto done;
    }
    result = 0;

done:
    vv_decoder_destroy(first);
    vv_decoder_destroy(second);
    vv_setup_release(setup);
    return result;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: %s fixture.vvp [output.pcm]\n", argv[0]);
        return 2;
    }
    FILE *file = fopen(argv[1], "rb");
    unsigned char prefix[8];
    if (!file || fread(prefix, 1, 8, file) != 8 || memcmp(prefix, "VVP1", 4))
        return 1;
    unsigned expected = read32(prefix + 4);
    if (!expected || expected > 48000 * 300)
        return 1;
    const unsigned char *headers[3];
    unsigned lengths[3];
    for (unsigned i = 0; i < 3; ++i) {
        headers[i] = blob(file, &lengths[i]);
        if (!headers[i])
            return 1;
    }
    vv_decoder *decoder = NULL;
#ifdef VV_TEST_MEP_ARENA
    vv_arena_init(arena, sizeof(arena));
#endif
    if (vv_decoder_create(headers, lengths, &decoder) != VV_OK)
        return 1;
    unsigned channels = vv_decoder_channels(decoder);
    size_t bytes = expected * channels * sizeof(int16_t);
    int16_t *reference = malloc(bytes), *fragmented = malloc(bytes);
    if (!reference || !fragmented)
        return 1;
    long start = ftell(file);
    if (decode(decoder, file, expected, reference, 2048))
        return 1;
    if (vv_decoder_restart(decoder) != VV_OK || fseek(file, start, SEEK_SET) ||
        decode(decoder, file, expected, fragmented, 127) ||
        memcmp(reference, fragmented, bytes))
        return 1;
    if (check_setup_lifetime(headers, lengths, file, start, expected,
                             reference, fragmented, bytes)) {
        fprintf(stderr, "Shared setup lifetime changed PCM output\n");
        return 1;
    }
    for (unsigned i = 0; i < 3; ++i)
        free((void *) headers[i]);
    unsigned hash = 2166136261u;
    for (size_t i = 0; i < bytes; ++i)
        hash = (hash ^ ((unsigned char *) reference)[i]) * 16777619u;
    if (argc == 3) {
        FILE *pcm = fopen(argv[2], "wb");
        if (!pcm || fwrite(reference, 1, bytes, pcm) != bytes || fclose(pcm))
            return 1;
    }
    printf("PASS frames=%u channels=%u rate=%u pcm_fnv=%08x %s\n",
           expected, channels, vv_decoder_rate(decoder), hash, argv[1]);
#ifdef VV_TEST_MEP_ARENA
    printf("arena_peak=%zu\n", vv_arena_peak());
#endif
    vv_decoder_destroy(decoder);
    fclose(file);
    free(reference);
    free(fragmented);
    return 0;
}
