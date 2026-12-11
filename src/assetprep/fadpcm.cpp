#include "prep.h"
#include <algorithm>
#include <cstring>
#include <limits>

namespace prep {
// Publicly documented FADPCM block layout: 8 groups of 32 samples, independent
// predictor/shift per group, and two signed histories per 140-byte channel block.
// Format reference: vgmstream/src/coding/fadpcm_decoder.c. This is an encoder,
// written here; no FMOD encoder, table of game samples, or SDK is embedded.
static const int coefficients[5][2] = {{0, 0}, {60, 0}, {122, 60}, {115, 52}, {98, 55}};
static int floor64(int n) { return n >= 0 ? n / 64 : -((-n + 63) / 64); }
void fadpcm_block(const int16_t* input, unsigned stride, unsigned frames,
                  int16_t history[2], uint8_t output[140]) {
    require(stride == 1 || stride == 2, "Unsupported audio channel count.");
    require(frames <= 256, "FADPCM block is too large.");
    memset(output, 0, 140);
    put16(output + 8, uint16_t(history[0])); put16(output + 10, uint16_t(history[1]));
    int h1 = history[0], h2 = history[1]; uint32_t filters = 0, shifts = 0;
    for (unsigned group = 0; group < 8; ++group) {
        uint64_t best = std::numeric_limits<uint64_t>::max();
        int best_h1 = h1, best_h2 = h2; unsigned best_filter = 0, best_shift = 0;
        uint8_t best_codes[32] = {};
        for (unsigned filter = 0; filter < 5 && best; ++filter) {
            for (unsigned shift = 0; shift <= 14 && best; ++shift) {
                int a = h1, b = h2, step = 1 << (shift + 6);
                uint64_t error = 0; uint8_t codes[32];
                unsigned j = 0;
                for (; j < 32; ++j) {
                    unsigned sample = group * 32 + j;
                    int target = sample < frames ? input[size_t(sample) * stride] : 0;
                    int predictor = a * coefficients[filter][0] - b * coefficients[filter][1];
                    int residual = target * 64 - predictor;
                    int q = residual >= 0 ? (residual + step / 2) / step : -((-residual + step / 2) / step);
                    q = std::max(-8, std::min(7, q));
                    int decoded = std::max(-32768, std::min(32767, floor64(predictor + q * step)));
                    int64_t difference = int64_t(target) - decoded; error += uint64_t(difference * difference);
                    codes[j] = uint8_t(q & 15); b = a; a = decoded;
                    if (error >= best) break;
                }
                if (j == 32 && error < best) {
                    best = error; best_filter = filter; best_shift = shift;
                    best_h1 = a; best_h2 = b; memcpy(best_codes, codes, 32);
                }
            }
        }
        filters |= best_filter << (group * 4); shifts |= best_shift << (group * 4);
        for (unsigned j = 0; j < 16; ++j)
            output[12 + group * 16 + j] = best_codes[j * 2] | (best_codes[j * 2 + 1] << 4);
        h1 = best_h1; h2 = best_h2;
    }
    put32(output, filters); put32(output + 4, shifts);
    history[0] = int16_t(h1); history[1] = int16_t(h2);
}
}
