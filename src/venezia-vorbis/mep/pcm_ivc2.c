/* Convert two stereo frames per register without scalar sample transfers. */
#include "pcm_ivc2.h"

#ifdef __MEP__
#include <intrinsics.h>
#pragma GCC coprocessor available $c0...$c31
#pragma GCC coprocessor call_saved $c6...$c7
typedef int Pair __attribute__((vector_size(8), aligned(8), may_alias));

static inline __attribute__((always_inline)) Pair load_pair(const int *memory)
{
    Pair value;
    __asm__("lmcp %0,(%1)" : "=em"(value)
            : "r"(memory), "m"(*(const Pair *) memory));
    return value;
}

static inline __attribute__((always_inline)) void store_pair(int16_t *memory, Pair value)
{
    __asm__("smcp %1,(%2)" : "=m"(*(Pair *) memory)
            : "em"(value), "r"(memory));
}

static inline __attribute__((always_inline)) Pair convert_pair(Pair left, Pair right)
{
    left = mep_cpclipi3_w(mep_cpsrai3_w(left, 9), 16);
    right = mep_cpclipi3_w(mep_cpsrai3_w(right, 9), 16);
    // Each word becomes one little-endian L/R frame. Clear left's sign bits
    // before combining it with the right channel's upper halfword.
    left = mep_cpsrli3_w(mep_cpslli3_w(left, 16), 16);
    right = mep_cpslli3_w(right, 16);
    return (Pair) mep_cpor3((cp_vector) left, (cp_vector) right);
}

VV_VLIW void vv_pcm16_stereo(int16_t *restrict output, const int *restrict left,
                            const int *restrict right, unsigned count)
{
    unsigned i = 0;
    for (; i + 8 <= count; i += 8) {
        Pair a = convert_pair(load_pair(left + i), load_pair(right + i));
        Pair b = convert_pair(load_pair(left + i + 2), load_pair(right + i + 2));
        Pair c = convert_pair(load_pair(left + i + 4), load_pair(right + i + 4));
        Pair d = convert_pair(load_pair(left + i + 6), load_pair(right + i + 6));
        store_pair(output + i * 2, a);
        store_pair(output + i * 2 + 4, b);
        store_pair(output + i * 2 + 8, c);
        store_pair(output + i * 2 + 12, d);
    }
    for (; i < count; i += 2)
        store_pair(output + i * 2, convert_pair(load_pair(left + i), load_pair(right + i)));
}
#else
#include <stdlib.h>

void vv_pcm16_stereo(int16_t *output, const int *left,
                    const int *right, unsigned count)
{
    uintptr_t out = (uintptr_t) output;
    uintptr_t l = (uintptr_t) left, r = (uintptr_t) right;
    size_t bytes = (size_t) count * sizeof(*left);
    if (((out | l | r) & 7) || (count & 1) ||
        (out < l + bytes && l < out + bytes) ||
        (out < r + bytes && r < out + bytes))
        abort();
    for (unsigned i = 0; i < count; ++i) {
        int a = left[i] >> 9, b = right[i] >> 9;
        output[i * 2] = a > 32767 ? 32767 : (a < -32768 ? -32768 : a);
        output[i * 2 + 1] = b > 32767 ? 32767 : (b < -32768 ? -32768 : b);
    }
}
#endif
