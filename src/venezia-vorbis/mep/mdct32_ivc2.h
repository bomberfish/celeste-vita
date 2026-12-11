#ifndef VV_MEP_MDCT32_IVC2_H
#define VV_MEP_MDCT32_IVC2_H

#include "overlap.h"

/* Finish the transform's 32-point stages in one VLIW call per channel.
 * Data is eight-byte aligned; count is a positive multiple of 32. */
VV_VLIW void vv_mdct_butterflies32(int *data, unsigned count);
int vv_mdct32_selftest(void);

#endif
