/* Two 32-bit samples per IVC2 register. Four independent pairs let GCC pack
 * scalar address work beside SIMD arithmetic in VLIW64 instruction bundles. */
#include "overlap.h"

#ifdef __MEP__
#include <intrinsics.h>
#pragma GCC coprocessor available $c0...$c31
#pragma GCC coprocessor call_saved $c6...$c7
typedef int SamplePair __attribute__((vector_size(8), aligned(8), may_alias));

static inline __attribute__((always_inline)) SamplePair load_pair(const int *memory)
{
    SamplePair value;
    /* The SDK's pointer-result load intrinsic spills through the stack.
     * A loadable coprocessor constraint keeps these pairs in registers. */
    __asm__("lmcp %0,(%1)" : "=em"(value)
            : "r"(memory), "m"(*(const SamplePair *) memory));
    return value;
}

static inline __attribute__((always_inline)) void store_pair(int *memory, SamplePair value)
{
    __asm__("smcp %1,(%2)" : "=m"(*(SamplePair *) memory)
            : "em"(value), "r"(memory));
}

VV_VLIW void vv_overlap_add(int *restrict destination, const int *restrict source,
                            unsigned count)
{
    unsigned i = 0;
    for (; i + 8 <= count; i += 8) {
        SamplePair a = mep_cpadd3_w(load_pair(destination + i), load_pair(source + i));
        SamplePair b = mep_cpadd3_w(load_pair(destination + i + 2), load_pair(source + i + 2));
        SamplePair c = mep_cpadd3_w(load_pair(destination + i + 4), load_pair(source + i + 4));
        SamplePair d = mep_cpadd3_w(load_pair(destination + i + 6), load_pair(source + i + 6));
        store_pair(destination + i, a);
        store_pair(destination + i + 2, b);
        store_pair(destination + i + 4, c);
        store_pair(destination + i + 6, d);
    }
    for (; i < count; i += 2)
        store_pair(destination + i,
                   mep_cpadd3_w(load_pair(destination + i), load_pair(source + i)));
}
#else
#include <stdint.h>
#include <stdlib.h>

void vv_overlap_add(int *destination, const int *source, unsigned count)
{
#ifdef VV_TEST_IVC2_OVERLAP_MODEL
    /* Exercise the hardware preconditions even in release-mode host tests. */
    uintptr_t out = (uintptr_t) destination;
    uintptr_t in = (uintptr_t) source;
    size_t bytes = (size_t) count * sizeof(*destination);
    if (((out | in) & 7) || (count & 1) ||
        (out < in + bytes && in < out + bytes))
        abort();
#endif
    for (unsigned i = 0; i < count; ++i)
        destination[i] = (int) ((unsigned) destination[i] + (unsigned) source[i]);
}
#endif
