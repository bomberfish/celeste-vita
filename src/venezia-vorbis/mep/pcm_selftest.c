#include "pcm_ivc2.h"
#include <limits.h>
#include <stddef.h>

static int reference(int32_t sample)
{
    // Express floor division independently of the SIMD arithmetic shift.
    int64_t value = sample;
    value = value >= 0 ? value / 512 : -((-value + 511) / 512);
    return value > 32767 ? 32767 : (value < -32768 ? -32768 : (int) value);
}

int vv_pcm16_selftest(void)
{
    static const int32_t edges[] = {
        INT32_MIN, INT32_MAX, -16777217, -16777216, -16777215,
        16776703, 16776704, 16777215, 16777216,
        -513, -512, -511, -1, 0, 1, 511, 512, 513
    };
    int left[64] __attribute__((aligned(8)));
    int right[64] __attribute__((aligned(8)));
    int16_t output[132] __attribute__((aligned(8)));
    uint32_t random = 0x912457a3;
    for (unsigned pass = 0; pass < 8; ++pass) {
        for (unsigned i = 0; i < 64; ++i) {
            random = random * 1664525u + 1013904223u;
            left[i] = pass == 0 ? edges[i % (sizeof(edges) / sizeof(*edges))] : (int32_t) random;
            random = random * 1664525u + 1013904223u;
            right[i] = pass == 0 ? edges[(i * 7 + 3) % (sizeof(edges) / sizeof(*edges))] : (int32_t) random;
        }
        for (unsigned count = 2; count <= 64; count += 2) {
            for (unsigned i = 0; i < 132; ++i)
                output[i] = 0x1234;
            vv_pcm16_stereo(output, left, right, count);
            for (unsigned i = 0; i < count; ++i) {
                if (output[i * 2] != reference(left[i]) ||
                    output[i * 2 + 1] != reference(right[i]))
                    return -1;
            }
            for (unsigned i = count * 2; i < 132; ++i) {
                if (output[i] != 0x1234)
                    return -2;
            }
        }
    }
    return 0;
}
