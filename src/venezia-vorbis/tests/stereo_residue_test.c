/* Known one-bit codewords exercise partial vectors, EOF and scalar fallbacks. */
#include "codebook.h"
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static long reference(codebook *book, ogg_int32_t **output, int offset, int channels,
                      oggpack_buffer *bits, int count, int shift)
{
    int channel = 0;
    for (int position = offset; position < offset + count;) {
        long entry = oggpack_read(bits, 1);
        if (entry < 0)
            return -1;
        for (int i = 0; i < book->dim && position < offset + count; ++i) {
            int32_t value = book->valuelist[entry * book->dim + i];
            uint32_t scaled = shift >= 0 ? (uint32_t) (value >> shift) : (uint32_t) value << -shift;
            output[channel][position] = (int32_t) ((uint32_t) output[channel][position] + scaled);
            if (++channel == channels) {
                channel = 0;
                ++position;
            }
        }
    }
    return 0;
}

int main(void)
{
    unsigned char compressed[] = {0x91, 0x5e, 0xab, 0x38};
    ogg_uint32_t table[] = {1, 2};
#ifdef VV_TEST_PACKED_CODEBOOK
    table[0] |= 1u << 24;
    table[1] |= 1u << 24;
#endif
    char lengths[] = {1, 1};
    int32_t values[32];
    for (int i = 0; i < 32; ++i)
        values[i] = (i % 3 ? 1 : -1) * (i * 971 + 137);
    codebook book = {
        .used_entries = 2, .entries = 2, .valuelist = values,
        .dec_firsttable = table, .dec_codelengths = lengths,
        .dec_firsttablen = 1, .dec_maxlength = 1
    };
    unsigned cases = 0;
    for (int dim = 1; dim <= 16; ++dim) {
        book.dim = dim;
        for (int channels = 1; channels <= 3; ++channels) {
            for (int count = 0; count <= 17; ++count) {
                for (int bytes = 0; bytes <= 4; ++bytes) {
                    for (int shift = -3; shift <= 3; ++shift) {
                        int32_t expected[3][32], actual[3][32];
                        int32_t *reference_channels[] = {expected[0], expected[1], expected[2]};
                        int32_t *actual_channels[] = {actual[0], actual[1], actual[2]};
                        memset(expected, 0x5a, sizeof(expected));
                        memcpy(actual, expected, sizeof(actual));
                        oggpack_buffer reference_bits, actual_bits;
                        oggpack_readinit(&reference_bits, compressed, bytes);
                        oggpack_readinit(&actual_bits, compressed, bytes);
                        int offset = count % 7;
                        long wanted = reference(&book, reference_channels, offset, channels,
                                                 &reference_bits, count, shift);
                        long got = vorbis_book_decodevv_add(&book, actual_channels, offset,
                                                            channels, &actual_bits, count, shift);
                        if (wanted != got || memcmp(expected, actual, sizeof(actual)) ||
                            oggpack_bits(&reference_bits) != oggpack_bits(&actual_bits)) {
                            fprintf(stderr, "Residue mismatch dim=%d channels=%d count=%d bytes=%d shift=%d\n",
                                    dim, channels, count, bytes, shift);
                            return 1;
                        }
                        ++cases;
                    }
                }
            }
        }
    }
    printf("Stereo residue boundary and fallback checks passed: %u cases\n", cases);
    return 0;
}
