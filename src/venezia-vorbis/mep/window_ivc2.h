#ifndef VV_MEP_WINDOW_IVC2_H
#define VV_MEP_WINDOW_IVC2_H

#include "overlap.h"

/* Aligned, disjoint arrays and an even count. Reverse reads the same window
 * from its end; the result preserves Tremor's high-product-then-shift rounding. */
VV_VLIW void vv_window_multiply(int *destination, const int *window,
                               unsigned count, int reverse);

#endif
