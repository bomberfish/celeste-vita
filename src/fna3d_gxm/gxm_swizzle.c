/* Linear <-> GXM swizzled layout conversion. See gxm_swizzle.h for the layout
 * and for the device probe that established it. */

#include "gxm_swizzle.h"

#include <string.h>

/* Next power of two >= v, for v >= 1. */
static uint32_t NextPow2(uint32_t v)
{
	v -= 1;
	v |= v >> 1;
	v |= v >> 2;
	v |= v >> 4;
	v |= v >> 8;
	v |= v >> 16;
	return v + 1;
}

/* Spread the low 16 bits of x so bit i lands at bit 2i. */
static uint32_t Part1By1(uint32_t x)
{
	x &= 0x0000FFFFu;
	x = (x ^ (x << 8)) & 0x00FF00FFu;
	x = (x ^ (x << 4)) & 0x0F0F0F0Fu;
	x = (x ^ (x << 2)) & 0x33333333u;
	x = (x ^ (x << 1)) & 0x55555555u;
	return x;
}

uint32_t GXM_SwizzleTileSide(uint32_t elemW, uint32_t elemH)
{
	if (elemW == 0 || elemH == 0)
	{
		return 0;
	}
	return NextPow2(elemW < elemH ? elemW : elemH);
}

size_t GXM_SwizzledElemCount(uint32_t elemW, uint32_t elemH)
{
	uint32_t tile, longSide, tiles;
	size_t byTiles, byPow2;

	tile = GXM_SwizzleTileSide(elemW, elemH);
	if (tile == 0)
	{
		return 0;
	}

	/* What the layout actually spans: whole square tiles along the long axis. */
	longSide = (elemW >= elemH) ? elemW : elemH;
	tiles = (longSide + tile - 1) / tile;
	byTiles = (size_t) tiles * (size_t) tile * (size_t) tile;

	/* Both extents rounded up to a power of two, which is what the homebrew GL
	 * driver allocates. For every real texture shape the two agree exactly;
	 * they differ only for a grid one element tall or wide, where byTiles is
	 * smaller. Take the larger of the two: the texture unit may well compute
	 * addresses assuming power-of-two extents, and being wrong about that costs
	 * a GPU read off the end of the allocation, while being generous costs 27
	 * elements in the only cases where they differ. */
	byPow2 = (size_t) NextPow2(elemW) * (size_t) NextPow2(elemH);

	return byTiles > byPow2 ? byTiles : byPow2;
}

size_t GXM_SwizzleOffset(
	uint32_t elemW, uint32_t elemH, uint32_t ex, uint32_t ey, uint32_t elemBytes
) {
	uint32_t tile, tileIndex, within;

	tile = GXM_SwizzleTileSide(elemW, elemH);
	if (tile == 0)
	{
		return 0;
	}

	/* Only the longer axis is ever tiled: the tile side is the next power of
	 * two at or above the shorter side, so the shorter coordinate can never
	 * reach it. */
	if (elemW >= elemH)
	{
		tileIndex = ex / tile;
		ex -= tileIndex * tile;
	}
	else
	{
		tileIndex = ey / tile;
		ey -= tileIndex * tile;
	}

	/* Morton order inside the tile: x on the odd bits, y on the even bits. */
	within = (Part1By1(ex) << 1) | Part1By1(ey);

	return ((size_t) tileIndex * (size_t) tile * (size_t) tile
	        + (size_t) within) * (size_t) elemBytes;
}

/* MEASURED REASON THE FAST PATH BELOW EXISTS.
 *
 * The straightforward version of this function calls GXM_SwizzleOffset once per
 * ELEMENT, and that call does an integer division and a five-step Morton bit
 * interleave, followed by a memcpy of (usually) four bytes. Celeste loads about
 * 93 MB of pixel data -- roughly 23 megapixels -- through here, and the driver's
 * own per-frame accounting caught the cost directly: windows of 750 ms, 1.3 s and
 * 4.9 s spent inside the driver with `finish 0us x0`, so not waiting on the GPU at
 * all, plus 80 ms spikes mid-play when the game streams new sprites.
 *
 * The layout factorises, which is what makes it avoidable. With
 * tile = NextPow2(min(elemW, elemH)) -- always a power of two -- the offset is
 *
 *     (tileIndex * tile*tile + ((Part1By1(exLocal) << 1) | Part1By1(eyLocal)))
 *
 * so for a fixed row Part1By1(eyLocal) is constant, and the x term depends only on
 * exLocal, which ranges over [0, tile). Precompute that term once per call, walk
 * the row in runs that stay inside one tile, and the per-element work becomes a
 * table lookup, an add and a store: no division, no interleave, no call, no memcpy.
 *
 * The generic loop is kept for everything the fast path does not cover, and both
 * are checked against GXM_SwizzleOffset by src/fna3d_gxm/tests/swizzletest.c --
 * the offset function stays the definition of the layout. */
/* Covers every tile side this hardware produces: the tile is
 * NextPow2(min(elemW, elemH)) and GXM's maximum texture side is 4096.
 *
 * MEASURED REASON IT IS 4096 AND NOT SMALLER. It was 2048 first, and the driver's
 * texture accounting showed the swizzle still costing 2541 ms across a load -- the
 * fast path was being skipped for exactly the textures that carry the pixels.
 * Celeste's atlases are 4096x4096, so their tile side is 4096, so every one of
 * them fell through to the generic per-element loop while the small textures took
 * the quick route. A cap that excludes the big cases is not a fast path.
 *
 * The table holds Part1By1(i) << 1, which does not depend on the tile side at all
 * -- only how much of the table gets read does -- so one static table filled once
 * serves every texture, and there is no per-call setup left to pay. Filled
 * lazily; two threads racing to fill it write identical values. */
#define GXM_SWZ_TABLE_MAX 4096

static uint32_t g_swzXTerm[GXM_SWZ_TABLE_MAX];
static int g_swzXTermReady;

/* Which path the remaining swizzle cost is in. After the fast path started
 * covering block formats the total fell to ~950 ms a load, and the next question
 * is whether that is the generic fallback still handling a meaningful share or
 * simply the fast path's own scattered writes -- Morton order has poor locality,
 * and 95 MB of it has a floor. Guessing which cost a build last time. */
uint64_t GXM_SwizzleFastBytes, GXM_SwizzleSlowBytes;

void GXM_SwizzleRect(
	void *dst, const void *src,
	uint32_t elemW, uint32_t elemH,
	uint32_t rx, uint32_t ry, uint32_t rw, uint32_t rh,
	uint32_t srcStride, uint32_t elemBytes
) {
	const uint8_t *s = (const uint8_t*) src;
	uint8_t *d = (uint8_t*) dst;
	uint32_t xx, yy;
	uint32_t tile = GXM_SwizzleTileSide(elemW, elemH);

	/* Fast path: tiled along x, tile within the table, and an element size the
	 * loop below can store directly.
	 *
	 * MEASURED REASON IT IS NOT JUST 4. The first version required elemBytes == 4,
	 * and the driver's texture counters showed the swizzle unchanged at ~2.9 s
	 * across a load afterwards -- because this driver swizzles *blocks*, not
	 * texels. The call site passes block dimensions and bytes-per-block, so a
	 * compressed atlas arrives here with elemBytes of 8 or 16, and Celeste's
	 * atlases are compressed. A 4-byte-only fast path therefore ran on almost none
	 * of the pixel data, which is why raising the tile cap changed nothing either.
	 *
	 * 4, 8 and 16 cover uncompressed RGBA and both block formats in use. */
	if (tile != 0 && tile <= GXM_SWZ_TABLE_MAX &&
	    (elemBytes == 4 || elemBytes == 8 || elemBytes == 16))
	{
		const uint32_t *xterm = g_swzXTerm;
		uint32_t *d32 = (uint32_t*) dst;
		size_t tileSq = (size_t) tile * (size_t) tile;
		uint32_t mask = tile - 1u;
		uint32_t i;

		if (!g_swzXTermReady)
		{
			for (i = 0; i < GXM_SWZ_TABLE_MAX; i += 1)
			{
				g_swzXTerm[i] = Part1By1(i) << 1;
			}
			g_swzXTermReady = 1;
		}

		GXM_SwizzleFastBytes += (uint64_t) rw * rh * elemBytes;

		/* TILED ALONG Y, which is the simpler half and was being left to the
		 * generic loop.
		 *
		 * MEASURED REASON FOR ADDING IT. With only the wide axis covered, the
		 * driver's path accounting read `fast 62837 KiB, generic 10843 KiB`: 15%
		 * of the bytes were still going through the per-element offset call, and
		 * at roughly ten times the cost per byte that minority accounted for most
		 * of the remaining ~1 s.
		 *
		 * When the tile runs along y, a whole row shares one tileIndex and one
		 * y term, so the base is constant for the row and x is not tiled at all --
		 * no run splitting, just a table lookup and a store. The table covers it
		 * because tile = NextPow2(min(elemW, elemH)) = NextPow2(elemW) here, so
		 * every x stays below the tile side. */
		if (elemW < elemH)
		{
			for (yy = 0; yy < rh; yy += 1)
			{
				const uint8_t *row = s + (size_t) yy * srcStride * elemBytes;
				uint32_t ey = ry + yy;
				size_t base = (size_t) (ey / tile) * tileSq
				              + Part1By1(ey & mask);

				if (elemBytes == 4)
				{
					const uint32_t *r32 = (const uint32_t*) row;
					for (i = 0; i < rw; i += 1)
					{
						d32[base + xterm[rx + i]] = r32[i];
					}
				}
				else if (elemBytes == 8)
				{
					const uint64_t *r64 = (const uint64_t*) row;
					uint64_t *d64 = (uint64_t*) dst;
					for (i = 0; i < rw; i += 1)
					{
						d64[base + xterm[rx + i]] = r64[i];
					}
				}
				else /* 16 */
				{
					const uint64_t *r64 = (const uint64_t*) row;
					uint64_t *d64 = (uint64_t*) dst;
					for (i = 0; i < rw; i += 1)
					{
						size_t di = (base + xterm[rx + i]) * 2u;
						d64[di] = r64[(size_t) i * 2u];
						d64[di + 1] = r64[(size_t) i * 2u + 1u];
					}
				}
			}
			return;
		}

		for (yy = 0; yy < rh; yy += 1)
		{
			const uint8_t *row = s + (size_t) yy * srcStride * elemBytes;
			uint32_t yterm = Part1By1(ry + yy);
			uint32_t x = 0;

			while (x < rw)
			{
				uint32_t ex = rx + x;
				uint32_t exLocal = ex & mask;
				uint32_t room = tile - exLocal;      /* to the next tile edge */
				uint32_t run = (rw - x < room) ? (rw - x) : room;
				size_t base = (size_t) (ex / tile) * tileSq + yterm;

				if (elemBytes == 4)
				{
					const uint32_t *r32 = (const uint32_t*) row;
					for (i = 0; i < run; i += 1)
					{
						d32[base + xterm[exLocal + i]] = r32[x + i];
					}
				}
				else if (elemBytes == 8)
				{
					const uint64_t *r64 = (const uint64_t*) row;
					uint64_t *d64 = (uint64_t*) dst;
					for (i = 0; i < run; i += 1)
					{
						d64[base + xterm[exLocal + i]] = r64[x + i];
					}
				}
				else /* 16 */
				{
					const uint64_t *r64 = (const uint64_t*) row;
					uint64_t *d64 = (uint64_t*) dst;
					for (i = 0; i < run; i += 1)
					{
						size_t di = (base + xterm[exLocal + i]) * 2u;
						size_t si = (size_t) (x + i) * 2u;
						d64[di] = r64[si];
						d64[di + 1] = r64[si + 1];
					}
				}
				x += run;
			}
		}
		return;
	}

	GXM_SwizzleSlowBytes += (uint64_t) rw * rh * elemBytes;
	for (yy = 0; yy < rh; yy += 1)
	{
		const uint8_t *row = s + (size_t) yy * srcStride * elemBytes;
		for (xx = 0; xx < rw; xx += 1)
		{
			memcpy(
				d + GXM_SwizzleOffset(elemW, elemH, rx + xx, ry + yy, elemBytes),
				row + (size_t) xx * elemBytes,
				elemBytes
			);
		}
	}
}

void GXM_UnswizzleRect(
	void *dst, const void *src,
	uint32_t elemW, uint32_t elemH,
	uint32_t rx, uint32_t ry, uint32_t rw, uint32_t rh,
	uint32_t dstStride, uint32_t elemBytes
) {
	const uint8_t *s = (const uint8_t*) src;
	uint8_t *d = (uint8_t*) dst;
	uint32_t xx, yy;

	for (yy = 0; yy < rh; yy += 1)
	{
		uint8_t *row = d + (size_t) yy * dstStride * elemBytes;
		for (xx = 0; xx < rw; xx += 1)
		{
			memcpy(
				row + (size_t) xx * elemBytes,
				s + GXM_SwizzleOffset(elemW, elemH, rx + xx, ry + yy, elemBytes),
				elemBytes
			);
		}
	}
}
