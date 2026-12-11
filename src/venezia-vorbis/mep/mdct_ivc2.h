#ifndef VV_MEP_MDCT_IVC2_H
#define VV_MEP_MDCT_IVC2_H

#include "overlap.h"

/* One generic butterfly stage. Data and the sine/cosine table are aligned
 * to eight bytes; points and step are the powers of two chosen by Tremor. */
VV_VLIW void vv_mdct_butterfly(int *data, unsigned points, unsigned step,
                              const int *trig);

#endif
