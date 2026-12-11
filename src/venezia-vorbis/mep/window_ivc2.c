/* Two fixed-point window products per IVC2 operation, with no scalar lane
 * transfers. Keep the discarded product bit identical to Tremor's MULT31. */
#include "window_ivc2.h"

#ifdef __MEP__
#include <intrinsics.h>
#pragma GCC coprocessor available $c0...$c31
#pragma GCC coprocessor call_saved $c6...$c7
typedef int SamplePair __attribute__((vector_size(8), aligned(8), may_alias));

static inline __attribute__((always_inline)) SamplePair load_pair(const int *memory)
{
    SamplePair value;
    __asm__("lmcp %0,(%1)" : "=em"(value)
            : "r"(memory), "m"(*(const SamplePair *) memory));
    return value;
}

static inline __attribute__((always_inline)) void store_pair(int *memory, SamplePair value)
{
    __asm__("smcp %1,(%2)" : "=m"(*(SamplePair *) memory)
            : "em"(value), "r"(memory));
}

static inline __attribute__((always_inline)) SamplePair swap_pair(SamplePair value)
{
    cp_data_bus_int bits = (cp_data_bus_int) value;
    return (SamplePair) mep_cpor3((cp_vector) mep_cdslli3(bits, 32),
                                  (cp_vector) mep_cdsrli3(bits, 32));
}

static inline __attribute__((always_inline)) SamplePair multiply(SamplePair a, SamplePair b)
{
    mep_cpmulla1_w(a, b);
    return mep_cpslli3_w(mep_cpmovhla1_w(), 1);
}

VV_VLIW void vv_window_multiply(int *restrict destination, const int *restrict window,
                               unsigned count, int reverse)
{
    if (reverse) {
        for (unsigned i = 0; i < count; i += 2) {
            SamplePair weights = swap_pair(load_pair(window + count - i - 2));
            store_pair(destination + i, multiply(load_pair(destination + i), weights));
        }
    } else {
        for (unsigned i = 0; i < count; i += 2)
            store_pair(destination + i, multiply(load_pair(destination + i), load_pair(window + i)));
    }
}
#else
#include <stdint.h>
#include <stdlib.h>

void vv_window_multiply(int *destination, const int *window, unsigned count, int reverse)
{
    uintptr_t output = (uintptr_t) destination;
    uintptr_t input = (uintptr_t) window;
    size_t bytes = (size_t) count * sizeof(*destination);
    if (((output | input) & 7) || (count & 1) ||
        (output < input + bytes && input < output + bytes))
        abort();
    for (unsigned i = 0; i < count; ++i) {
        int64_t product = (int64_t) destination[i] * window[reverse ? count - i - 1 : i];
        destination[i] = (int) ((uint32_t) (product >> 32) << 1);
    }
}
#endif
