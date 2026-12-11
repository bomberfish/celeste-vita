#ifndef VV_MEP_OVERLAP_H
#define VV_MEP_OVERLAP_H

#ifdef __MEP__
#define VV_VLIW __attribute__((vliw, far, aligned(8)))
#else
#define VV_VLIW
#endif

/* Arrays must be eight-byte aligned and disjoint; count is a multiple of two. */
VV_VLIW void vv_overlap_add(int *destination, const int *source, unsigned count);
#endif
