#ifndef VV_MEP_PCM_IVC2_H
#define VV_MEP_PCM_IVC2_H

#include <stdint.h>
#include "overlap.h"

/* Disjoint, eight-byte aligned arrays; count is an even number of frames. */
VV_VLIW void vv_pcm16_stereo(int16_t *output, const int *left,
                            const int *right, unsigned count);

/* Native probes exercise clipping and lane order before decoding a fixture. */
int vv_pcm16_selftest(void);

#endif
