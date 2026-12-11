/* Host tests for the GXM swizzled-layout conversion.
 *
 * Three properties matter, in descending order of how much damage getting them
 * wrong would do:
 *
 *   1. No offset may fall outside GXM_SwizzledElemCount, and no two elements
 *      may share one. The driver allocates from that count and then swizzles
 *      into it, so a formula that overruns is a silent heap corruption on a
 *      device with no MMU to catch it.
 *   2. Offsets must match the mask-increment algorithm the homebrew GL driver
 *      uses. That is derived completely differently -- masked-counter
 *      arithmetic rather than divide-and-Morton -- so agreement across every
 *      element of many grid shapes is real evidence, not a restatement.
 *   3. Swizzle then unswizzle must be the identity, including on sub-rects.
 */

#include "../gxm_swizzle.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
static int checks = 0;

static void fail(const char *what, const char *detail)
{
	printf("  FAIL %s: %s\n", what, detail);
	failures += 1;
}

/* --- the independent reference: masked-counter arithmetic ----------------- */

static uint32_t Part1By1Ref(uint32_t x)
{
	x &= 0x0000FFFFu;
	x = (x ^ (x << 8)) & 0x00FF00FFu;
	x = (x ^ (x << 4)) & 0x0F0F0F0Fu;
	x = (x ^ (x << 2)) & 0x33333333u;
	x = (x ^ (x << 1)) & 0x55555555u;
	return x;
}

/* Walks the grid the way the mask-increment swizzler does, filling out[] with
 * the destination element index for every (x, y). */
static void reference_offsets(uint32_t w, uint32_t h, uint32_t tile, uint32_t *out)
{
	uint32_t area = tile * tile;
	uint32_t xMask = 0xAAAAAAAAu | ~(area - 1);
	uint32_t yMask = 0x55555555u | ~(area - 1);
	uint32_t xOrigin = Part1By1Ref(0) << 1;
	uint32_t yTwiddle = Part1By1Ref(0);
	uint32_t x, y;

	for (y = 0; y < h; y += 1)
	{
		uint32_t xTwiddle = xOrigin;
		for (x = 0; x < w; x += 1)
		{
			out[y * w + x] = xTwiddle + yTwiddle;
			xTwiddle = (xTwiddle - xMask) & xMask;
		}
		yTwiddle = (yTwiddle - yMask) & yMask;
	}
}

/* --- property checks ------------------------------------------------------ */

static void check_grid(const char *label, uint32_t w, uint32_t h)
{
	size_t count = GXM_SwizzledElemCount(w, h);
	uint32_t tile = GXM_SwizzleTileSide(w, h);
	uint32_t *ref = malloc((size_t) w * h * sizeof(uint32_t));
	unsigned char *seen = calloc(count ? count : 1, 1);
	uint32_t x, y;
	int bounds = 0, dup = 0, mismatch = 0;
	char detail[256];

	checks += 1;
	reference_offsets(w, h, tile, ref);

	for (y = 0; y < h; y += 1)
	{
		for (x = 0; x < w; x += 1)
		{
			size_t off = GXM_SwizzleOffset(w, h, x, y, 1);

			if (off >= count)
			{
				if (!bounds)
				{
					snprintf(detail, sizeof(detail),
					         "(%u,%u) -> %zu but only %zu elements allocated",
					         x, y, off, count);
				}
				bounds += 1;
				continue;
			}
			if (seen[off])
			{
				if (!dup)
				{
					snprintf(detail, sizeof(detail),
					         "(%u,%u) collides at offset %zu", x, y, off);
				}
				dup += 1;
			}
			seen[off] = 1;

			if (off != (size_t) ref[y * w + x])
			{
				if (!mismatch)
				{
					snprintf(detail, sizeof(detail),
					         "(%u,%u): mine %zu, mask-increment %u",
					         x, y, off, ref[y * w + x]);
				}
				mismatch += 1;
			}
		}
	}

	if (bounds)        fail(label, detail);
	else if (dup)      fail(label, detail);
	else if (mismatch) fail(label, detail);
	else
	{
		printf("  ok   %-22s %5ux%-5u tile %-5u %zu elements stored"
		       " (%.2fx linear)\n",
		       label, w, h, tile, count, (double) count / ((double) w * h));
	}

	free(ref);
	free(seen);
}

static void check_roundtrip(const char *label, uint32_t w, uint32_t h,
                            uint32_t elemBytes,
                            uint32_t rx, uint32_t ry, uint32_t rw, uint32_t rh)
{
	size_t count = GXM_SwizzledElemCount(w, h);
	unsigned char *swz = calloc(count * elemBytes, 1);
	unsigned char *lin = malloc((size_t) rw * rh * elemBytes);
	unsigned char *back = calloc((size_t) rw * rh * elemBytes, 1);
	size_t i;
	char detail[160];

	checks += 1;
	for (i = 0; i < (size_t) rw * rh * elemBytes; i += 1)
	{
		lin[i] = (unsigned char) (i * 7 + 13);
	}

	GXM_SwizzleRect(swz, lin, w, h, rx, ry, rw, rh, rw, elemBytes);
	GXM_UnswizzleRect(back, swz, w, h, rx, ry, rw, rh, rw, elemBytes);

	if (memcmp(lin, back, (size_t) rw * rh * elemBytes) != 0)
	{
		snprintf(detail, sizeof(detail),
		         "%ux%u rect (%u,%u,%u,%u) at %u bytes/elem did not survive",
		         w, h, rx, ry, rw, rh, elemBytes);
		fail(label, detail);
	}
	else
	{
		printf("  ok   %-22s %ux%u rect (%u,%u %ux%u) %u B/elem\n",
		       label, w, h, rx, ry, rw, rh, elemBytes);
	}
	free(swz); free(lin); free(back);
}

/* Does GXM_SwizzleRect place every element exactly where GXM_SwizzleOffset says?
 *
 * The offset function is the definition of the layout, so this checks the rect
 * copy -- including its table-driven fast path -- against that definition rather
 * than against a second copy of the same reasoning. Run over sizes and sub-rects
 * that hit both paths: 4-byte elements tiled along x take the fast path, the
 * others fall through to the generic loop. */
static void CheckRectMatchesOffsets(
	uint32_t w, uint32_t h, uint32_t rx, uint32_t ry, uint32_t rw, uint32_t rh,
	uint32_t elemBytes, const char *what
) {
	size_t count = GXM_SwizzledElemCount(w, h);
	uint8_t *dst = (uint8_t*) calloc(count ? count : 1, elemBytes);
	uint8_t *src = (uint8_t*) malloc((size_t) rw * rh * elemBytes);
	uint32_t x, y, b;
	int bad = 0;

	if (dst == NULL || src == NULL) { free(dst); free(src); return; }

	for (y = 0; y < rh; y += 1)
		for (x = 0; x < rw; x += 1)
			for (b = 0; b < elemBytes; b += 1)
				src[((size_t) y * rw + x) * elemBytes + b] =
					(uint8_t) (x * 7u + y * 31u + b * 101u + 1u);

	GXM_SwizzleRect(dst, src, w, h, rx, ry, rw, rh, rw, elemBytes);

	for (y = 0; y < rh && !bad; y += 1)
	{
		for (x = 0; x < rw && !bad; x += 1)
		{
			size_t off = GXM_SwizzleOffset(w, h, rx + x, ry + y, elemBytes);
			for (b = 0; b < elemBytes; b += 1)
			{
				if (dst[off + b] != src[((size_t) y * rw + x) * elemBytes + b])
				{
					char detail[128];
					snprintf(detail, sizeof(detail),
					         "element (%u,%u) byte %u wrong", x, y, b);
					fail(what, detail);
					bad = 1;
					break;
				}
			}
		}
	}
	if (!bad)
	{
		printf("  ok   %-22s %5ux%-5u rect (%u,%u %ux%u) %u B/elem [placement]\n",
		       what, w, h, rx, ry, rw, rh, elemBytes);
		checks += 1;
	}
	free(dst);
	free(src);
}

int main(void)
{
	/* Block grids for the real atlases, plus the awkward shapes. Celeste's
	 * dimensions divided by 4, since UBC works in 4x4 blocks. */
	printf("offset bijectivity + agreement with the mask-increment algorithm:\n");
	check_grid("POT square",        64,   64);
	check_grid("POT square large", 1024, 1024);  /* Gameplay0: 4096/4    */
	check_grid("POT wide",         1024,  512);  /* FileSelect0          */
	check_grid("POT tall",          512, 1024);  /* Journal0             */
	check_grid("skybox_2",         1024,  205);  /* 4096x820             */
	check_grid("01b backdrop",      534,  306);  /* 2136x1224            */
	check_grid("02 backdrop",       524,  325);  /* 2094x1300            */
	check_grid("NPOT tiny",           3,    2);
	check_grid("single row",         37,    1);
	check_grid("single column",       1,   37);
	check_grid("single element",      1,    1);
	check_grid("off-by-one wide",    65,   64);
	check_grid("off-by-one tall",    64,   65);

	printf("\nswizzle/unswizzle round trip:\n");
	check_roundtrip("full UBC3 image",  64,  64, 16, 0, 0, 64, 64);
	check_roundtrip("full UBC1 image",  64,  64,  8, 0, 0, 64, 64);
	check_roundtrip("NPOT full",       534, 306, 16, 0, 0, 534, 306);
	check_roundtrip("sub-rect",         64,  64, 16, 8, 12, 16, 20);
	check_roundtrip("sub-rect NPOT",   534, 306, 16, 33, 71, 40, 9);
	check_roundtrip("RGBA texel grid",  60,  36,  4, 0, 0, 60, 36);

	/* Placement checks: the fast path (4 B/elem, tiled along x) and the generic
	 * fallback, over full rects and sub-rects. */
	CheckRectMatchesOffsets(64, 64, 0, 0, 64, 64, 4, "fast path square");
	CheckRectMatchesOffsets(1024, 512, 0, 0, 1024, 512, 4, "fast path wide");
	CheckRectMatchesOffsets(534, 306, 0, 0, 534, 306, 4, "fast path NPOT");
	CheckRectMatchesOffsets(1024, 512, 33, 71, 200, 90, 4, "fast path sub-rect");
	CheckRectMatchesOffsets(512, 512, 7, 3, 500, 500, 4, "fast path offset rect");
	CheckRectMatchesOffsets(64, 256, 0, 0, 64, 256, 4, "tall fast path");
	CheckRectMatchesOffsets(256, 1024, 0, 0, 256, 1024, 8, "tall 8 B/elem");
	CheckRectMatchesOffsets(128, 512, 11, 37, 60, 200, 16, "tall 16 B sub-rect");
	CheckRectMatchesOffsets(300, 700, 0, 0, 300, 700, 4, "tall NPOT");
	CheckRectMatchesOffsets(128, 128, 0, 0, 128, 128, 16, "16 B/elem (generic)");
	CheckRectMatchesOffsets(96, 64, 5, 9, 40, 20, 1, "1 B/elem sub-rect");

	printf("\n%d checks, %d failures\n", checks, failures);
	return failures != 0;
}
