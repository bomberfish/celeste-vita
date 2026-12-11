/* Linear <-> GXM swizzled texture layout conversion.
 *
 * GXM will not sample a block-compressed texture stored linearly. The device
 * probe (smoketest mode 5) is unambiguous:
 *
 *   linear   + UBC1/UBC3, any size   -> REJECTED 0x805B0009
 *   swizzled + UBC, power-of-two only -> REJECTED 0x805B0005 on non-POT
 *   swizzled-arbitrary + UBC          -> accepted at every size tried
 *
 * A rejected sceGxmTextureInit* leaves the SceGxmTexture zeroed, and a zeroed
 * texture samples as transparent black rather than faulting, which is why this
 * first showed up as a silently black quad.
 *
 * So UBC data must be swizzled, and since 1049 of Celeste's 1065 atlases are
 * non-power-of-two, it must be the arbitrary variant. Its layout is:
 *
 *   - work in *elements*: one 4x4 block for a compressed format, one texel
 *     otherwise, so this code is generic over element size;
 *   - tile side T = the next power of two >= the shorter side of the element
 *     grid;
 *   - within a T x T tile, elements are in Morton order, x on the odd bits and
 *     y on the even bits;
 *   - tiles run linearly along the longer axis.
 *
 * The Morton bit-interleave and the mask-increment trick behind it are the
 * standard ones described at
 * https://fgiesen.wordpress.com/2011/01/17/texture-tiling-and-swizzling/ .
 *
 * Because a tile is square and padded to a power of two, the stored image is
 * larger than the linear one -- for Celeste's atlases, 384MB against 207MB. The
 * port therefore keeps the *packaged* data linear and swizzles on upload, so
 * only textures actually resident in VRAM pay for the padding. The always-
 * resident giants (Gameplay0 and Gui0, both 4096x4096) are already powers of
 * two and pay nothing.
 */

#ifndef GXM_SWIZZLE_H
#define GXM_SWIZZLE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tile side, in elements, for an elemW x elemH element grid. Always a power of
 * two. Zero if either extent is zero. */
uint32_t GXM_SwizzleTileSide(uint32_t elemW, uint32_t elemH);

/* Number of elements the swizzled form occupies, including tile padding. This
 * is what a swizzled texture must be allocated to hold -- it is generally more
 * than elemW * elemH, so sizing an allocation from the linear extent and then
 * swizzling into it writes out of bounds. */
size_t GXM_SwizzledElemCount(uint32_t elemW, uint32_t elemH);

/* Byte offset of element (ex, ey) within the swizzled image. */
size_t GXM_SwizzleOffset(
	uint32_t elemW, uint32_t elemH, uint32_t ex, uint32_t ey, uint32_t elemBytes
);

/* Copy a rect of elements from linear `src` into swizzled `dst`.
 *
 * The rect is (rx, ry, rw, rh) in the destination's element grid, which is
 * elemW x elemH. `srcStride` is src's row pitch in elements. A partial rect is
 * supported because FNA3D lets a caller update a sub-region of a texture. */
void GXM_SwizzleRect(
	void *dst, const void *src,
	uint32_t elemW, uint32_t elemH,
	uint32_t rx, uint32_t ry, uint32_t rw, uint32_t rh,
	uint32_t srcStride, uint32_t elemBytes
);

/* The inverse, for FNA3D_GetTextureData2D. */
void GXM_UnswizzleRect(
	void *dst, const void *src,
	uint32_t elemW, uint32_t elemH,
	uint32_t rx, uint32_t ry, uint32_t rw, uint32_t rh,
	uint32_t dstStride, uint32_t elemBytes
);

#ifdef __cplusplus
}
#endif

#endif /* GXM_SWIZZLE_H */
