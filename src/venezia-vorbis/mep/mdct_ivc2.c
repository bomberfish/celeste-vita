/* Paired complex rotations for Tremor's generic MDCT butterfly stages.
 * Round each product before addition, exactly as the scalar transform does. */
#include "mdct_ivc2.h"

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

static inline __attribute__((always_inline)) void store_pair(int *memory, Pair value)
{
    __asm__("smcp %1,(%2)" : "=m"(*(Pair *) memory)
            : "em"(value), "r"(memory));
}

static inline __attribute__((always_inline)) Pair swap_pair(Pair value)
{
    cp_data_bus_int bits = (cp_data_bus_int) value;
    /* A four-byte funnel shift of identical operands exchanges the lanes. */
    return (Pair) mep_cpfsftbi(bits, bits, 4);
}

static inline __attribute__((always_inline)) Pair join_lanes(Pair low, Pair high)
{
    Pair shifted = (Pair) mep_cdsrli3((cp_data_bus_int) high, 32);
    /* IVC2 takes the low output lane from the second unpack operand. */
    return mep_cpunpackl_w(shifted, low);
}

static inline __attribute__((always_inline)) Pair multiply31(Pair a, Pair b)
{
    mep_cpmulla1_w(a, b);
    return mep_cpslli3_w(mep_cpmovhla1_w(), 1);
}

static inline __attribute__((always_inline)) void butterfly_pair(int *upper, int *lower,
                                                                const int *trig,
                                                                unsigned quadrant)
{
    const Pair zero = {0, 0};
    Pair a = load_pair(upper), b = load_pair(lower);
    Pair difference = mep_cpsub3_w(a, b);
    store_pair(upper, mep_cpadd3_w(a, b));
    if (quadrant == 0 || quadrant == 3) {
        /* The first/last quadrants rotate (d0,d1) into (-d1,d0). */
        difference = swap_pair(difference);
        difference = join_lanes(mep_cpsub3_w(zero, difference), difference);
    } else if (quadrant == 2) {
        difference = mep_cpsub3_w(zero, difference);
    }
    Pair weights = load_pair(trig);
    Pair t = mep_cpunpackl_w(weights, weights);
    Pair v = (Pair) mep_cpunpacku_w((cp_v2usi) weights, (cp_v2usi) weights);
    Pair direct = multiply31(difference, t);
    Pair cross = multiply31(swap_pair(difference), v);
    Pair sum = mep_cpadd3_w(direct, cross);
    Pair delta = mep_cpsub3_w(direct, cross);
    store_pair(lower, (quadrant & 1) ? join_lanes(delta, sum) : join_lanes(sum, delta));
}

static inline __attribute__((always_inline)) void butterfly_quadrant(int *data,
    unsigned points, unsigned step, const int *trig, unsigned quadrant)
{
    unsigned offset = points / 2 - quadrant * (points / 8);
    const int *weights = trig + ((quadrant & 1) ? 1024 : 0);
    int stride = (quadrant & 1) ? -(int) step : (int) step;
    for (unsigned i = 0; i < points / 16; ++i) {
        offset -= 2;
        butterfly_pair(data + points / 2 + offset, data + offset, weights, quadrant);
        weights += stride;
    }
}

VV_VLIW void vv_mdct_butterfly(int *data, unsigned points, unsigned step, const int *trig)
{
    /* Constant quadrants remove sign/rotation branches from the inner loops. */
    butterfly_quadrant(data, points, step, trig, 0);
    butterfly_quadrant(data, points, step, trig, 1);
    butterfly_quadrant(data, points, step, trig, 2);
    butterfly_quadrant(data, points, step, trig, 3);
}
#else
#include <stdint.h>
#include <stdlib.h>

static int multiply31(int a, int b)
{
    return (int) ((uint32_t) (((int64_t) a * b) >> 32) << 1);
}

void vv_mdct_butterfly(int *data, unsigned points, unsigned step, const int *trig)
{
    if ((((uintptr_t) data | (uintptr_t) trig) & 7) || points < 64 ||
        (points & (points - 1)) || !step || (step & 1) || 16384 / step != points)
        abort();
    unsigned offset = points / 2;
    for (unsigned quadrant = 0; quadrant < 4; ++quadrant) {
        unsigned count = 1024 / step;
        const int *weights = trig + ((quadrant & 1) ? 1024 : 0);
        int stride = (quadrant & 1) ? -(int) step : (int) step;
        for (unsigned i = 0; i < count; ++i) {
            offset -= 2;
            int *upper = data + points / 2 + offset;
            int *lower = data + offset;
            int a = (int) ((unsigned) upper[0] - (unsigned) lower[0]);
            int b = (int) ((unsigned) upper[1] - (unsigned) lower[1]);
            upper[0] = (int) ((unsigned) upper[0] + (unsigned) lower[0]);
            upper[1] = (int) ((unsigned) upper[1] + (unsigned) lower[1]);
            if (quadrant == 0 || quadrant == 3) {
                int previous = a;
                a = (int) (0u - (unsigned) b);
                b = previous;
            } else if (quadrant == 2) {
                a = (int) (0u - (unsigned) a);
                b = (int) (0u - (unsigned) b);
            }
            unsigned direct_a = (unsigned) multiply31(a, weights[0]);
            unsigned direct_b = (unsigned) multiply31(b, weights[0]);
            unsigned cross_a = (unsigned) multiply31(b, weights[1]);
            unsigned cross_b = (unsigned) multiply31(a, weights[1]);
            lower[0] = (int) ((quadrant & 1) ? direct_a - cross_a : direct_a + cross_a);
            lower[1] = (int) ((quadrant & 1) ? direct_b + cross_b : direct_b - cross_b);
            weights += stride;
        }
    }
}
#endif
