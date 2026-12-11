/* SIMD adaptation of Tremor's 8/16/32-point MDCT butterflies.
 * Original algorithm: Xiph.Org, 1994-2002; vendor/tremor/COPYING applies.
 * Keep each fixed-point product's rounding identical to the scalar code. */
#include "mdct32_ivc2.h"

typedef int Pair __attribute__((vector_size(8), aligned(8), may_alias));
#define INLINE static inline __attribute__((always_inline))

#ifdef __MEP__
#include <intrinsics.h>
#pragma GCC coprocessor available $c0...$c31
#pragma GCC coprocessor call_saved $c6...$c7

INLINE Pair load(const int *memory)
{
    Pair value;
    __asm__("lmcp %0,(%1)" : "=em"(value)
            : "r"(memory), "m"(*(const Pair *) memory));
    return value;
}

INLINE void store(int *memory, Pair value)
{
    __asm__("smcp %1,(%2)" : "=m"(*(Pair *) memory)
            : "em"(value), "r"(memory));
}

INLINE Pair add(Pair a, Pair b) { return mep_cpadd3_w(a, b); }
INLINE Pair sub(Pair a, Pair b) { return mep_cpsub3_w(a, b); }

INLINE Pair swap(Pair value)
{
    return (Pair) mep_cpfsftbi((cp_data_bus_int) value, (cp_data_bus_int) value, 4);
}

INLINE Pair negate_high(Pair value, Pair mask, Pair one)
{
    return add((Pair) mep_cpxor3((cp_vector) value, (cp_vector) mask), one);
}

INLINE Pair multiply31(Pair value, Pair weights)
{
    mep_cpmulla1_w(value, weights);
    return mep_cpslli3_w(mep_cpmovhla1_w(), 1);
}
#else
#include <stdint.h>
#include <stdlib.h>

INLINE Pair load(const int *memory) { return *(const Pair *) memory; }
INLINE void store(int *memory, Pair value) { *(Pair *) memory = value; }
INLINE Pair add(Pair a, Pair b) { return a + b; }
INLINE Pair sub(Pair a, Pair b) { return a - b; }
INLINE Pair swap(Pair value) { return (Pair) {value[1], value[0]}; }
INLINE Pair negate_high(Pair value, Pair mask, Pair one) { return (value ^ mask) + one; }

INLINE Pair multiply31(Pair value, Pair weights)
{
    return (Pair) {
        (int) ((uint32_t) (((int64_t) value[0] * weights[0]) >> 32) << 1),
        (int) ((uint32_t) (((int64_t) value[1] * weights[1]) >> 32) << 1)
    };
}
#endif

typedef struct {
    Pair cosine1, cosine2, cosine3;
    Pair mask, one, zero;
} Constants;

static const int constants[] __attribute__((aligned(8))) = {
    0x7641af3d, 0x7641af3d, 0x5a82799a, 0x5a82799a, 0x30fbc54d, 0x30fbc54d,
    0, -1, 0, 1, 0, 0
};

/* Rotate the two lanes by a quarter turn: (a,b) -> (b,-a). */
INLINE Pair rotate(Pair value, const Constants *k)
{
    return negate_high(swap(value), k->mask, k->one);
}

INLINE void butterfly8(Pair *data, const Constants *k)
{
    Pair a = data[0], b = data[1];
    Pair c = data[2], d = data[3];
    Pair sum0 = add(c, a), difference0 = rotate(sub(c, a), k);
    Pair sum1 = add(d, b), difference1 = sub(d, b);
    data[0] = add(difference1, difference0);
    data[1] = sub(difference1, difference0);
    data[2] = sub(sum1, sum0);
    data[3] = add(sum1, sum0);
}

INLINE Pair combine(Pair *upper, const Pair *lower)
{
    Pair a = *upper, b = *lower;
    *upper = add(a, b);
    return sub(a, b);
}

INLINE void butterfly16(Pair *data, const Constants *k)
{
    Pair a = sub(k->zero, combine(data + 4, data));
    data[0] = multiply31(add(a, rotate(a, k)), k->cosine2);
    Pair b = combine(data + 5, data + 1);
    data[1] = sub(k->zero, rotate(b, k));
    Pair c = combine(data + 6, data + 2);
    data[2] = multiply31(sub(c, rotate(c, k)), k->cosine2);
    data[3] = combine(data + 7, data + 3);
    butterfly8(data, k);
    butterfly8(data + 4, k);
}

INLINE Pair negative_product(Pair value, Pair cosine, Pair sine, const Constants *k)
{
    // (a*cos-b*sin, b*cos+a*sin), rounding all four products first.
    return sub(multiply31(value, cosine), rotate(multiply31(value, sine), k));
}

INLINE Pair positive_product(Pair value, Pair cosine, Pair sine, const Constants *k)
{
    // (a*cos+b*sin, b*cos-a*sin).
    return add(multiply31(value, cosine), rotate(multiply31(value, sine), k));
}

INLINE void butterfly32(Pair *data, const Constants *k)
{
    data[7] = combine(data + 15, data + 7);
    data[6] = negative_product(combine(data + 14, data + 6), k->cosine1, k->cosine3, k);
    Pair a = combine(data + 13, data + 5);
    data[5] = multiply31(sub(a, rotate(a, k)), k->cosine2);
    data[4] = negative_product(combine(data + 12, data + 4), k->cosine3, k->cosine1, k);
    data[3] = sub(k->zero, rotate(combine(data + 11, data + 3), k));
    Pair b = sub(k->zero, combine(data + 10, data + 2));
    data[2] = positive_product(b, k->cosine3, k->cosine1, k);
    Pair c = sub(k->zero, combine(data + 9, data + 1));
    data[1] = multiply31(add(c, rotate(c, k)), k->cosine2);
    Pair d = sub(k->zero, combine(data + 8, data));
    data[0] = positive_product(d, k->cosine1, k->cosine3, k);
    butterfly16(data, k);
    butterfly16(data + 8, k);
}

VV_VLIW void vv_mdct_butterflies32(int *data, unsigned count)
{
#ifndef __MEP__
    if (((uintptr_t) data & 7) || !count || count % 32)
        abort();
#endif
    // Explicit loads keep constants in coprocessor registers. GCC otherwise
    // rebuilds vector literals through scalar registers inside every butterfly.
    Constants k = {
        load(constants), load(constants + 2), load(constants + 4),
        load(constants + 6), load(constants + 8), load(constants + 10)
    };
    for (unsigned i = 0; i < count; i += 32) {
        // Keep every intermediate butterfly in registers until final output.
        Pair values[16] = {
            load(data + i + 0), load(data + i + 2), load(data + i + 4), load(data + i + 6),
            load(data + i + 8), load(data + i + 10), load(data + i + 12), load(data + i + 14),
            load(data + i + 16), load(data + i + 18), load(data + i + 20), load(data + i + 22),
            load(data + i + 24), load(data + i + 26), load(data + i + 28), load(data + i + 30)
        };
        butterfly32(values, &k);
        store(data + i + 0, values[0]);
        store(data + i + 2, values[1]);
        store(data + i + 4, values[2]);
        store(data + i + 6, values[3]);
        store(data + i + 8, values[4]);
        store(data + i + 10, values[5]);
        store(data + i + 12, values[6]);
        store(data + i + 14, values[7]);
        store(data + i + 16, values[8]);
        store(data + i + 18, values[9]);
        store(data + i + 20, values[10]);
        store(data + i + 22, values[11]);
        store(data + i + 24, values[12]);
        store(data + i + 26, values[13]);
        store(data + i + 28, values[14]);
        store(data + i + 30, values[15]);
    }
}
