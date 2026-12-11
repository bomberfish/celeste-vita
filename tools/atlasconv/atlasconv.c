/*
 * atlasconv - Celeste ".data" texture -> CVTX (block-compressed) transcoder
 *
 * Part of the celeste-vita packaging pipeline. Runs on the PC (host cc), never
 * on the Vita. Reads a Celeste Content/Graphics/Atlases/<name>.data file that
 * the user already owns, decodes its run-length-encoded pixel stream to
 * RGBA8888, then re-encodes it as UBC1 (DXT1) when fully opaque or UBC3 (DXT5)
 * when it carries alpha, and writes a tiny upload-ready container (CVTX).
 *
 * No game data is embedded in or redistributed with this tool: it is a pure
 * format converter that only ever touches files supplied by the caller, and it
 * only ever opens them for reading.
 *
 * Build:  cc -O2 -o atlasconv atlasconv.c
 * Usage:  atlasconv [options] <input.data> [output.cvtx]
 *
 * ------------------------------------------------------------------------
 * SOURCE FORMAT (authoritative reference)
 * ------------------------------------------------------------------------
 * The decoder below is a transliteration of Monocle.VirtualTexture::Reload as
 * disassembled from the user's own Celeste 1.4.0.0 Celeste.exe (ikdasm).  The
 * relevant CIL is reproduced in tools/atlasconv/refdecode.py, which is a
 * literal Python oracle used to byte-compare this decoder's output.
 *
 * All integers little-endian:
 *   int32   width
 *   int32   height
 *   uint8   hasAlpha        (1 = per-pixel alpha present in the stream)
 *   then, until width*height*4 bytes of RGBA have been produced, a flat
 *   (row-agnostic) run-length stream of records:
 *     uint8 run            pixels this record covers
 *     if hasAlpha:
 *       uint8 a
 *       if a != 0:  uint8 b, uint8 g, uint8 r    -> record is 5 bytes
 *       else:       pixel is (0,0,0,0)           -> record is 2 bytes
 *     else:
 *       uint8 b, uint8 g, uint8 r                -> record is 4 bytes, a = 255
 *
 * The game writes the pixel as R = last byte, G = middle, B = first, i.e. the
 * colour triple is stored B,G,R and the destination is RGBA8888 (FNA
 * SurfaceFormat.Color).  Runs straddle scanline boundaries freely; the stream
 * is one flat pixel array.  The game never bounds-checks the run against the
 * end of the image, and its destination buffer is a fixed 64 MiB
 * (4096*4096*4), so a legitimate atlas is at most 4096x4096.
 *
 * Celeste's atlases are PREMULTIPLIED alpha: the a == 0 case above stores
 * (0,0,0,0), and every real atlas in the shipped game satisfies
 * max(r,g,b) <= a (atlasconv --stats reports violations, and the shipped
 * corpus reports zero).  That matters twice over:
 *   - DXT's independent RGB/alpha compression is well behaved on premultiplied
 *     data, because the RGB of a fading edge already trends to black;
 *   - dilating ("bleeding") RGB outwards into the transparent gutter, the usual
 *     fix for straight-alpha atlases, is WRONG here: it would add light.
 *     Hence --bleed exists but is off and documented as unsafe.
 */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <errno.h>
#include <math.h>

#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#define STB_DXT_IMPLEMENTATION
#define STB_DXT_STATIC
#include "stb_dxt.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

/* ------------------------------------------------------------------ */
/* CVTX container                                                      */
/* ------------------------------------------------------------------ */
/*
 * 64-byte little-endian header, then the payload: mip level 0 first, then each
 * successive level with no padding between them.  Level n covers
 * max(1, width >> n) x max(1, height >> n) logical texels and occupies
 * ceil(lw/4)*ceil(lh/4)*block_bytes bytes for a UBC format, or lw*lh*4 for
 * RGBA8888.  Nothing else has to be looked up: everything is derivable from
 * format, width, height and mip_count.
 *
 * width/height are the LOGICAL dimensions -- exactly the values the game read
 * out of the .data header and exactly what Texture2D.Width/Height must report,
 * because Monocle's atlas metadata and SpriteBatch's UV maths both divide by
 * them.  For a UBC format the payload's last block column/row may extend past
 * the logical edge (a 173-wide image stores 44 blocks = 176 texels); those
 * extra texels are filled by clamping the edge pixel, and UVs in [0,1] never
 * fully reach them.  This is the same contract as
 * glCompressedTexImage2D / D3D11 BC textures, so a loader passes width/height
 * straight through and hands the payload over as-is.  stored_width /
 * stored_height record that block-aligned extent for loaders that need it.
 */

#define CVTX_MAGIC       "CVTX"
#define CVTX_VERSION     1
#define CVTX_HEADER_SIZE 64

/* Format codes, stable across the wire. The Vita loader maps these onto
 * SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR / UBC3_ABGR / U8U8U8U8_ABGR. */
#define CVTX_FMT_RGBA8888 0u
#define CVTX_FMT_UBC1     1u /* DXT1,  8 bytes / 4x4 block, no alpha     */
#define CVTX_FMT_UBC3     3u /* DXT5, 16 bytes / 4x4 block, 8-bit alpha  */

#define CVTX_FLAG_SRC_HAS_ALPHA  (1u << 0) /* .data header said hasAlpha=1   */
#define CVTX_FLAG_EDGE_CLAMPED   (1u << 1) /* last block padded by clamping  */
#define CVTX_FLAG_RGB_BLED       (1u << 2) /* RGB dilated into a==0 pixels    */
#define CVTX_FLAG_PREMULTIPLIED  (1u << 3) /* verified max(r,g,b) <= a        */
#define CVTX_FLAG_MIPS_BOX       (1u << 4) /* mips generated, box filter      */

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static const char *g_prog = "atlasconv";
/* Name of the file currently being decoded, so a warning raised deep in the
 * decoder can say which atlas it is about. package.py runs one atlasconv per
 * file and reprints our stderr, but the name makes a log readable on its own. */
static const char *g_in_name = "(input)";
static int g_verbose = 0;

static void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "%s: error: ", g_prog);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

static void *xmalloc(size_t n, const char *what) {
    void *p = malloc(n ? n : 1);
    if (!p) die("out of memory allocating %zu bytes for %s", n, what);
    return p;
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void wr16le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

static void wr32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint8_t *read_whole_file(const char *path, size_t *out_size) {
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot open '%s': %s", path, strerror(errno));
    if (fseek(f, 0, SEEK_END) != 0) die("cannot seek '%s'", path);
    long len = ftell(f);
    if (len < 0) die("cannot size '%s'", path);
    rewind(f);
    uint8_t *buf = (uint8_t *)xmalloc((size_t)len, "input file");
    if (len && fread(buf, 1, (size_t)len, f) != (size_t)len)
        die("short read on '%s'", path);
    fclose(f);
    *out_size = (size_t)len;
    return buf;
}

/* ------------------------------------------------------------------ */
/* .data decoder                                                       */
/* ------------------------------------------------------------------ */

/* The game's own destination buffer is exactly 4096*4096*4 bytes, so anything
 * larger than that could not have been produced by Celeste's exporter and
 * could not be loaded by the unmodified game either.  We allow twice the
 * linear dimension for oversized/modded atlases but refuse the absurd. */
#define MAX_DIM         8192
#define MAX_PIXELS      (32u * 1024u * 1024u)
#define GAME_BUFFER_PX  (16u * 1024u * 1024u) /* 4096*4096 */

typedef struct {
    int      width;
    int      height;
    int      src_has_alpha;
    uint8_t *rgba;      /* width*height*4 valid, plus RUN_SLACK writable */
    size_t   rgba_size;
    /* decode statistics */
    uint64_t runs;
    uint64_t opaque_px;        /* a == 255                               */
    uint64_t transparent_px;   /* a == 0                                 */
    uint64_t translucent_px;   /* 0 < a < 255                            */
    uint64_t premul_violations;/* max(r,g,b) > a                         */
    size_t   bytes_consumed;
    size_t   overshoot;        /* bytes the last run ran past the image  */
} atlas_image;

/* Longest single record covers 255 pixels = 1020 bytes; round up. */
#define RUN_SLACK 1024

static void decode_data(const uint8_t *in, size_t in_size, atlas_image *img) {
    memset(img, 0, sizeof(*img));

    if (in_size < 9) die("not a Celeste .data file: only %zu bytes", in_size);

    int32_t w = (int32_t)rd32le(in);
    int32_t h = (int32_t)rd32le(in + 4);
    uint8_t has_alpha_byte = in[8];

    if (w <= 0 || h <= 0 || w > MAX_DIM || h > MAX_DIM)
        die("implausible dimensions %dx%d (file is probably not a .data)", w, h);
    if (has_alpha_byte > 1)
        die("hasAlpha byte is %u, expected 0 or 1 (file is probably not a .data)",
            has_alpha_byte);

    uint64_t npx = (uint64_t)w * (uint64_t)h;
    if (npx > MAX_PIXELS) die("%dx%d is too large to transcode", w, h);
    /* The unmodified game decodes into a fixed 0x4000000-byte buffer, i.e. it
     * physically cannot load more than GAME_BUFFER_PX pixels. An atlas past
     * that transcodes fine but the game will not take it, so this warning is
     * unconditional (it used to be gated on -v, which package.py never passes,
     * so the one case that most needs saying was the one case never said). */
    if (npx > GAME_BUFFER_PX)
        fprintf(stderr,
                "%s: warning: %s is %dx%d = %llu px, which exceeds the %llu px "
                "(0x4000000-byte) buffer the unmodified game allocates; the game "
                "cannot load an atlas this large\n",
                g_prog, g_in_name, w, h, (unsigned long long)npx,
                (unsigned long long)GAME_BUFFER_PX);

    size_t need = (size_t)(npx * 4);
    int has_alpha = has_alpha_byte == 1;

    /* A trailing run may describe more pixels than the image holds; the game
     * simply writes into the tail of its oversized buffer and ignores it.
     * Mirror that with slack so the inner loop needs no bounds check. */
    uint8_t *out = (uint8_t *)xmalloc(need + RUN_SLACK, "decoded RGBA");

    size_t p = 9;
    size_t o = 0;
    uint64_t runs = 0, opaque = 0, transparent = 0, translucent = 0, premul_bad = 0;

    while (o < need) {
        /* record header must be readable */
        if (p >= in_size)
            die("truncated .data: ran out of input %zu/%zu bytes into a "
                "%dx%d image", o, need, w, h);

        unsigned run = in[p];
        if (run == 0)
            die("corrupt .data: zero-length run at offset %zu (the game would "
                "spin here forever)", p);

        uint8_t r, g, b, a;
        if (has_alpha) {
            if (p + 1 >= in_size) die("truncated .data at offset %zu", p);
            a = in[p + 1];
            if (a != 0) {
                if (p + 4 >= in_size) die("truncated .data at offset %zu", p);
                b = in[p + 2];
                g = in[p + 3];
                r = in[p + 4];
                p += 5;
            } else {
                r = g = b = 0;
                p += 2;
            }
        } else {
            if (p + 3 >= in_size) die("truncated .data at offset %zu", p);
            b = in[p + 1];
            g = in[p + 2];
            r = in[p + 3];
            a = 255;
            p += 4;
        }

        if (a == 255)      opaque += run;
        else if (a == 0)   transparent += run;
        else               translucent += run;
        if (a != 255) {
            uint8_t mx = r > g ? r : g;
            if (b > mx) mx = b;
            if (mx > a) premul_bad += run;
        }

        size_t run_bytes = (size_t)run * 4;
        size_t end = o + run_bytes;
        if (end > need + RUN_SLACK) end = need + RUN_SLACK;
        for (size_t k = o; k < end; k += 4) {
            out[k + 0] = r;
            out[k + 1] = g;
            out[k + 2] = b;
            out[k + 3] = a;
        }
        o += run_bytes;
        runs++;
    }

    img->width = w;
    img->height = h;
    img->src_has_alpha = has_alpha;
    img->rgba = out;
    img->rgba_size = need;
    img->runs = runs;
    img->opaque_px = opaque;
    img->transparent_px = transparent;
    img->translucent_px = translucent;
    img->premul_violations = premul_bad;
    img->bytes_consumed = p;
    img->overshoot = o > need ? o - need : 0;
}

/* ------------------------------------------------------------------ */
/* optional RGB dilation into fully transparent pixels                 */
/* ------------------------------------------------------------------ */
/*
 * Only correct for STRAIGHT (non-premultiplied) alpha.  Celeste's atlases are
 * premultiplied, so a transparent pixel MUST stay black or it adds light under
 * the game's BlendState.AlphaBlend.  Kept because a modded atlas could be
 * straight-alpha, off by default, and recorded in the header when used.
 */
static void bleed_rgb(uint8_t *px, int w, int h, int passes) {
    size_t n = (size_t)w * (size_t)h;
    uint8_t *solid = (uint8_t *)xmalloc(n, "bleed mask");
    for (size_t i = 0; i < n; i++) solid[i] = px[i * 4 + 3] != 0;

    for (int pass = 0; pass < passes; pass++) {
        uint8_t *next = (uint8_t *)xmalloc(n, "bleed mask");
        memcpy(next, solid, n);
        int changed = 0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * (size_t)w + (size_t)x;
                if (solid[i]) continue;
                unsigned sr = 0, sg = 0, sb = 0, cnt = 0;
                for (int dy = -1; dy <= 1; dy++) {
                    int ny = y + dy;
                    if (ny < 0 || ny >= h) continue;
                    for (int dx = -1; dx <= 1; dx++) {
                        int nx = x + dx;
                        if (nx < 0 || nx >= w || (!dx && !dy)) continue;
                        size_t j = (size_t)ny * (size_t)w + (size_t)nx;
                        if (!solid[j]) continue;
                        sr += px[j * 4 + 0];
                        sg += px[j * 4 + 1];
                        sb += px[j * 4 + 2];
                        cnt++;
                    }
                }
                if (!cnt) continue;
                px[i * 4 + 0] = (uint8_t)(sr / cnt);
                px[i * 4 + 1] = (uint8_t)(sg / cnt);
                px[i * 4 + 2] = (uint8_t)(sb / cnt);
                /* alpha stays 0 */
                next[i] = 1;
                changed = 1;
            }
        }
        free(solid);
        solid = next;
        if (!changed) break;
    }
    free(solid);
}

/* ------------------------------------------------------------------ */
/* mip chain (box filter, premultiplied-safe)                          */
/* ------------------------------------------------------------------ */
/*
 * Averaging premultiplied RGBA componentwise is correct (premultiplied colour
 * is linear in coverage), which is the whole reason this is a plain box filter
 * and not a divide-by-alpha resample.  Celeste itself never asks for mips --
 * Monocle samples PointClamp/LinearClamp with no LOD -- so this is off by
 * default and only useful for the Mountain model textures.
 */
/* Levels halve with floor and stop at 1, matching the GL/D3D convention that
 * the CVTX spec documents. For an odd dimension that drops the last row or
 * column from the average rather than weighting three samples; acceptable
 * because mips are opt-in and Celeste never samples them. */
static uint8_t *downsample_box(const uint8_t *src, int sw, int sh, int *dw,
                               int *dh) {
    int nw = sw > 1 ? sw / 2 : 1;
    int nh = sh > 1 ? sh / 2 : 1;
    uint8_t *dst = (uint8_t *)xmalloc((size_t)nw * (size_t)nh * 4, "mip level");
    for (int y = 0; y < nh; y++) {
        int y0 = y * 2, y1 = (y * 2 + 1 < sh) ? y * 2 + 1 : y0;
        for (int x = 0; x < nw; x++) {
            int x0 = x * 2, x1 = (x * 2 + 1 < sw) ? x * 2 + 1 : x0;
            const uint8_t *a = src + ((size_t)y0 * sw + x0) * 4;
            const uint8_t *b = src + ((size_t)y0 * sw + x1) * 4;
            const uint8_t *c = src + ((size_t)y1 * sw + x0) * 4;
            const uint8_t *d = src + ((size_t)y1 * sw + x1) * 4;
            uint8_t *o = dst + ((size_t)y * nw + x) * 4;
            for (int k = 0; k < 4; k++)
                o[k] = (uint8_t)((a[k] + b[k] + c[k] + d[k] + 2) / 4);
        }
    }
    *dw = nw;
    *dh = nh;
    return dst;
}

static int mip_levels_for(int w, int h) {
    int n = 1;
    while (w > 1 || h > 1) {
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
        n++;
    }
    return n;
}

/* ------------------------------------------------------------------ */
/* BC encode / decode                                                  */
/* ------------------------------------------------------------------ */

static size_t bc_level_size(int w, int h, size_t block_bytes) {
    size_t bw = (size_t)((w + 3) / 4);
    size_t bh = (size_t)((h + 3) / 4);
    return bw * bh * block_bytes;
}

/* Gather one 4x4 block, clamping at the right/bottom edge rather than padding
 * with black: a black pad would drag the block's colour endpoints and darken
 * the last texel column of the image. */
static void gather_block(const uint8_t *rgba, int w, int h, int bx, int by,
                         uint8_t block[64]) {
    for (int j = 0; j < 4; j++) {
        int sy = by * 4 + j;
        if (sy >= h) sy = h - 1;
        const uint8_t *row = rgba + (size_t)sy * (size_t)w * 4;
        for (int i = 0; i < 4; i++) {
            int sx = bx * 4 + i;
            if (sx >= w) sx = w - 1;
            memcpy(block + ((size_t)j * 4 + i) * 4, row + (size_t)sx * 4, 4);
        }
    }
}

static void compress_bc(const uint8_t *rgba, int w, int h, int with_alpha,
                        int highqual, uint8_t *dst) {
    int bw = (w + 3) / 4;
    int bh = (h + 3) / 4;
    size_t block_bytes = with_alpha ? 16u : 8u;
    int mode = highqual ? STB_DXT_HIGHQUAL : STB_DXT_NORMAL;
    uint8_t block[64];
    for (int by = 0; by < bh; by++) {
        for (int bx = 0; bx < bw; bx++) {
            gather_block(rgba, w, h, bx, by, block);
            stb_compress_dxt_block(dst, block, with_alpha, mode);
            dst += block_bytes;
        }
    }
}

/* --- BC decode, used only by --verify. Straight from the BC1/BC3 spec. --- */

static void unpack565(uint16_t c, uint8_t out[3]) {
    unsigned r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
    out[0] = (uint8_t)((r << 3) | (r >> 2));
    out[1] = (uint8_t)((g << 2) | (g >> 4));
    out[2] = (uint8_t)((b << 3) | (b >> 2));
}

/* opaque_mode: 1 = block is known opaque (BC1 inside BC3, or BC1 used for an
 * image with no alpha) so the c0<=c1 case still yields 4 colours with no
 * punch-through. atlasconv never emits BC1 punch-through, and stb_dxt never
 * produces the c0<=c1 ordering, but decode both cases for completeness. */
static void decode_bc1_block(const uint8_t *src, uint8_t out[64],
                             int opaque_mode) {
    uint16_t c0 = (uint16_t)(src[0] | (src[1] << 8));
    uint16_t c1 = (uint16_t)(src[2] | (src[3] << 8));
    uint8_t p[4][4];
    unpack565(c0, p[0]);
    unpack565(c1, p[1]);
    p[0][3] = p[1][3] = 255;
    if (c0 > c1 || opaque_mode) {
        for (int k = 0; k < 3; k++) {
            p[2][k] = (uint8_t)((2 * p[0][k] + p[1][k] + 1) / 3);
            p[3][k] = (uint8_t)((p[0][k] + 2 * p[1][k] + 1) / 3);
        }
        p[2][3] = p[3][3] = 255;
    } else {
        for (int k = 0; k < 3; k++) {
            p[2][k] = (uint8_t)((p[0][k] + p[1][k] + 1) / 2);
            p[3][k] = 0;
        }
        p[2][3] = 255;
        p[3][3] = 0;
    }
    uint32_t bits = (uint32_t)src[4] | ((uint32_t)src[5] << 8) |
                    ((uint32_t)src[6] << 16) | ((uint32_t)src[7] << 24);
    for (int i = 0; i < 16; i++)
        memcpy(out + i * 4, p[(bits >> (i * 2)) & 3], 4);
}

static void decode_bc3_block(const uint8_t *src, uint8_t out[64]) {
    decode_bc1_block(src + 8, out, 1);
    uint8_t a0 = src[0], a1 = src[1];
    uint8_t tab[8];
    tab[0] = a0;
    tab[1] = a1;
    if (a0 > a1) {
        for (int i = 1; i <= 6; i++)
            tab[i + 1] = (uint8_t)(((7 - i) * a0 + i * a1 + 3) / 7);
    } else {
        for (int i = 1; i <= 4; i++)
            tab[i + 1] = (uint8_t)(((5 - i) * a0 + i * a1 + 2) / 5);
        tab[6] = 0;
        tab[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)src[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++)
        out[i * 4 + 3] = tab[(bits >> (i * 3)) & 7];
}

typedef struct {
    uint64_t pixels;
    uint64_t exact;          /* all four channels identical            */
    uint64_t within8;        /* every channel within +-8               */
    unsigned max_err[4];
    double   sq_err[4];
    uint64_t alpha_exact;
    uint64_t alpha_class_ok; /* transparent stays transparent, opaque opaque */
    /* Premultiplied-alpha specific damage. Under BlendState.AlphaBlend the
     * blend is dst = src.rgb + dst*(1 - src.a), so any RGB the compressor
     * leaves behind at a texel whose source alpha was 0 is added light: a halo.
     * Likewise max(rgb) > a after compression is an impossible premultiplied
     * colour and brightens the edge. Both are measured, not assumed away. */
    uint64_t src_transparent;   /* source a == 0                            */
    uint64_t leak_px;           /* source a == 0 and decoded rgb != 0        */
    unsigned leak_max;          /* worst decoded channel at such a texel     */
    double   leak_sum;          /* sum of max-channel leak, for a mean       */
    uint64_t premul_broken_px;  /* decoded max(rgb) > decoded a             */
    unsigned premul_broken_max; /* worst max(rgb) - a                        */
} verify_stats;

/* One texel's worth of damage, accumulated into vs.
 *
 * nchan == 3 means the stored encoding carries no alpha of its own (BC1), so
 * the source itself must already be opaque; nchan == 4 means alpha is stored
 * (BC3, or RGBA8888 kept verbatim) and the premultiplied-alpha statistics
 * apply. Shared by every verify path so they cannot drift apart in what they
 * measure or how they weight it. */
static void accum_texel(const uint8_t *a, const uint8_t *b, int nchan,
                        verify_stats *vs) {
    int all_exact = 1, all_near = 1;
    for (int k = 0; k < nchan; k++) {
        int d = (int)a[k] - (int)b[k];
        unsigned ad = (unsigned)(d < 0 ? -d : d);
        if (ad > vs->max_err[k]) vs->max_err[k] = ad;
        vs->sq_err[k] += (double)d * (double)d;
        if (ad) all_exact = 0;
        if (ad > 8) all_near = 0;
    }
    if (nchan < 4) {
        /* alpha is implicit 255; the source must agree */
        if (a[3] != 255) all_exact = all_near = 0;
    } else {
        unsigned gmx = b[0] > b[1] ? b[0] : b[1];
        if (b[2] > gmx) gmx = b[2];
        if (a[3] == 0) {
            vs->src_transparent++;
            if (gmx) {
                vs->leak_px++;
                vs->leak_sum += (double)gmx;
                if (gmx > vs->leak_max) vs->leak_max = gmx;
            }
        }
        if (gmx > b[3]) {
            vs->premul_broken_px++;
            unsigned over = gmx - b[3];
            if (over > vs->premul_broken_max) vs->premul_broken_max = over;
        }
        if (a[3] == b[3]) vs->alpha_exact++;
        /* "class" = transparent / translucent / opaque. A class change is what
         * actually shows: a hole that fills in, or a solid edge that goes
         * see-through. */
        int refc = a[3] == 0 ? 0 : (a[3] == 255 ? 2 : 1);
        int gotc = b[3] == 0 ? 0 : (b[3] == 255 ? 2 : 1);
        if (refc == gotc) vs->alpha_class_ok++;
    }
    vs->exact += (unsigned)all_exact;
    vs->within8 += (unsigned)all_near;
    vs->pixels++;
}

static void verify_level(const uint8_t *ref, int w, int h, uint32_t format,
                         const uint8_t *enc, verify_stats *vs) {
    int bw = (w + 3) / 4, bh = (h + 3) / 4;
    size_t block_bytes = format == CVTX_FMT_UBC3 ? 16u : 8u;
    int nchan = format == CVTX_FMT_UBC3 ? 4 : 3;
    uint8_t blk[64];
    for (int by = 0; by < bh; by++) {
        for (int bx = 0; bx < bw; bx++) {
            const uint8_t *src = enc + ((size_t)by * bw + bx) * block_bytes;
            if (format == CVTX_FMT_UBC3) decode_bc3_block(src, blk);
            else                         decode_bc1_block(src, blk, 1);
            for (int j = 0; j < 4; j++) {
                int y = by * 4 + j;
                if (y >= h) continue;
                for (int i = 0; i < 4; i++) {
                    int x = bx * 4 + i;
                    if (x >= w) continue;
                    accum_texel(ref + ((size_t)y * (size_t)w + (size_t)x) * 4,
                                blk + ((size_t)j * 4 + (size_t)i) * 4,
                                nchan, vs);
                }
            }
        }
    }
}

/* CVTX_FMT_RGBA8888 keeps each level verbatim, but --verify has to MEASURE that
 * rather than assert it. This walks the bytes that were actually placed in the
 * payload and compares them, texel by texel, against the reference buffer the
 * encoder was handed for that level -- two distinct allocations -- filling the
 * same stats the BC paths fill. A sound copy reports every texel exact and RMSE
 * 0; a wrong level size or offset reports the mismatch instead of hiding it. */
static void verify_level_raw(const uint8_t *ref, int w, int h,
                             const uint8_t *enc, verify_stats *vs) {
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4;
            accum_texel(ref + o, enc + o, 4, vs);
        }
    }
}

/* ------------------------------------------------------------------ */
/* minimal PNG writer (debug aid; stored deflate, no zlib dependency)  */
/* ------------------------------------------------------------------ */

static uint32_t crc_table[256];
static int crc_table_ready = 0;

static void crc_init(void) {
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
    crc_table_ready = 1;
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len) {
    if (!crc_table_ready) crc_init();
    crc ^= 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++)
        crc = crc_table[(crc ^ buf[i]) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

static uint32_t adler32_of(const uint8_t *buf, size_t len) {
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < len; i++) {
        s1 += buf[i];
        if (s1 >= 65521) s1 -= 65521;
        s2 += s1;
        if (s2 >= 65521) s2 -= 65521;
    }
    return (s2 << 16) | s1;
}

static void put32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void png_chunk(FILE *f, const char *type, const uint8_t *data, size_t len) {
    uint8_t hdr[8];
    put32be(hdr, (uint32_t)len);
    memcpy(hdr + 4, type, 4);
    fwrite(hdr, 1, 8, f);
    if (len) fwrite(data, 1, len, f);
    uint32_t crc = crc32_update(0, (const uint8_t *)type, 4);
    if (len) crc = crc32_update(crc, data, len);
    uint8_t tail[4];
    put32be(tail, crc);
    fwrite(tail, 1, 4, f);
}

static void write_png(const char *path, const uint8_t *rgba, int w, int h) {
    FILE *f = fopen(path, "wb");
    if (!f) die("cannot write PNG '%s': %s", path, strerror(errno));

    static const uint8_t sig[8] = {137, 'P', 'N', 'G', '\r', '\n', 26, '\n'};
    fwrite(sig, 1, 8, f);

    uint8_t ihdr[13];
    put32be(ihdr, (uint32_t)w);
    put32be(ihdr + 4, (uint32_t)h);
    ihdr[8] = 8;  /* bit depth    */
    ihdr[9] = 6;  /* RGBA         */
    ihdr[10] = 0; /* deflate      */
    ihdr[11] = 0; /* filter       */
    ihdr[12] = 0; /* no interlace */
    png_chunk(f, "IHDR", ihdr, sizeof ihdr);

    size_t raw_len = (size_t)h * (1 + (size_t)w * 4);
    uint8_t *raw = (uint8_t *)xmalloc(raw_len, "PNG scanlines");
    uint8_t *q = raw;
    for (int y = 0; y < h; y++) {
        *q++ = 0;
        memcpy(q, rgba + (size_t)y * (size_t)w * 4, (size_t)w * 4);
        q += (size_t)w * 4;
    }

    /* zlib stream of stored (uncompressed) deflate blocks */
    size_t nblocks = raw_len / 65535 + 1;
    size_t zlen = 2 + nblocks * 5 + raw_len + 4;
    uint8_t *z = (uint8_t *)xmalloc(zlen, "PNG zlib stream");
    size_t zi = 0;
    z[zi++] = 0x78;
    z[zi++] = 0x01;
    size_t left = raw_len, off = 0;
    do {
        size_t chunk = left > 65535 ? 65535 : left;
        int final = (left - chunk) == 0;
        z[zi++] = (uint8_t)(final ? 1 : 0);
        z[zi++] = (uint8_t)(chunk & 0xFF);
        z[zi++] = (uint8_t)(chunk >> 8);
        z[zi++] = (uint8_t)(~chunk & 0xFF);
        z[zi++] = (uint8_t)((~chunk >> 8) & 0xFF);
        memcpy(z + zi, raw + off, chunk);
        zi += chunk;
        off += chunk;
        left -= chunk;
    } while (left);
    uint32_t s1 = 1, s2 = 0;
    for (size_t i = 0; i < raw_len; i++) {
        s1 = (s1 + raw[i]) % 65521;
        s2 = (s2 + s1) % 65521;
    }
    put32be(z + zi, (s2 << 16) | s1);
    zi += 4;

    png_chunk(f, "IDAT", z, zi);
    png_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
}

/* ------------------------------------------------------------------ */
/* main                                                               */
/* ------------------------------------------------------------------ */

static void usage(FILE *f) {
    fprintf(f,
        "usage: %s [options] <input.data> [output.cvtx]\n"
        "\n"
        "Transcode a Celeste atlas .data texture into the Vita CVTX container.\n"
        "Reads only; never writes to the input.\n"
        "\n"
        "options:\n"
        "  --stats            decode and report only; write no output\n"
        "  --raw              store RGBA8888 uncompressed (no block compression)\n"
        "  --force-dxt5       use UBC3 even when the image is fully opaque\n"
        "  --hq               stb_dxt high-quality mode (~35%% slower, better)\n"
        "  --mips             generate a full box-filtered mip chain\n"
        "  --verify           decode the encoded blocks back and report error\n"
        "  --digest           print '<crc32><adler32> <w>x<h> hasAlpha=<n> <bytes>'\n"
        "                     for the decoded RGBA and exit (regression test)\n"
        "  --min-psnr <db>    with --verify, exit 3 if RGBA PSNR is below <db>\n"
        "  --bleed[=N]        dilate RGB into a==0 pixels N passes (default 4).\n"
        "                     UNSAFE for Celeste: its atlases are premultiplied\n"
        "  --png <file>       also write the decoded RGBA as a PNG (debug)\n"
        "  --rgba <file>      also write the raw decoded RGBA bytes (debug)\n"
        "  -v, --verbose      print a one-line report on success\n"
        "  -h, --help         this text\n"
        "\n"
        "exit status: 0 ok, 1 error, 2 usage, 3 --min-psnr not met,\n"
        "             4 --verify readback of the written file did not match\n",
        g_prog);
}

int main(int argc, char **argv) {
    const char *in_path = NULL, *out_path = NULL;
    const char *png_path = NULL, *rgba_path = NULL;
    int stats_only = 0, want_raw = 0, force_dxt5 = 0, hq = 0, bleed_passes = 0;
    int want_mips = 0, want_verify = 0, want_digest = 0;
    int halvings = 0;
    double min_psnr = -1.0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if      (!strcmp(a, "-h") || !strcmp(a, "--help")) { usage(stdout); return 0; }
        else if (!strcmp(a, "--stats"))      stats_only = 1;
        else if (!strcmp(a, "--raw"))        want_raw = 1;
        else if (!strcmp(a, "--force-dxt5")) force_dxt5 = 1;
        else if (!strcmp(a, "--hq"))         hq = 1;
        else if (!strcmp(a, "--mips"))       want_mips = 1;
        else if (!strcmp(a, "--verify"))     want_verify = 1;
        else if (!strcmp(a, "--digest"))     want_digest = 1;
        else if (!strcmp(a, "--half"))       halvings = 1;
        else if (!strncmp(a, "--half=", 7))  halvings = atoi(a + 7);
        else if (!strcmp(a, "--bleed"))      bleed_passes = 4;
        else if (!strncmp(a, "--bleed=", 8)) bleed_passes = atoi(a + 8);
        else if (!strcmp(a, "-v") || !strcmp(a, "--verbose")) g_verbose = 1;
        else if (!strcmp(a, "--min-psnr")) {
            if (++i >= argc) { usage(stderr); return 2; }
            min_psnr = atof(argv[i]);
            want_verify = 1;
        }
        else if (!strcmp(a, "--png"))  { if (++i >= argc) { usage(stderr); return 2; } png_path = argv[i]; }
        else if (!strcmp(a, "--rgba")) { if (++i >= argc) { usage(stderr); return 2; } rgba_path = argv[i]; }
        else if (a[0] == '-' && a[1]) {
            fprintf(stderr, "%s: unknown option '%s'\n", g_prog, a);
            usage(stderr);
            return 2;
        }
        else if (!in_path)  in_path = a;
        else if (!out_path) out_path = a;
        else { fprintf(stderr, "%s: too many arguments\n", g_prog); usage(stderr); return 2; }
    }
    if (!in_path) { usage(stderr); return 2; }
    if (!out_path && !stats_only && !png_path && !rgba_path && !want_digest &&
        !want_verify) {
        usage(stderr);
        return 2;
    }

    size_t in_size = 0;
    uint8_t *in = read_whole_file(in_path, &in_size);

    atlas_image img;
    g_in_name = in_path;
    decode_data(in, in_size, &img);
    free(in);

    /* --half: store the image at half resolution (or a quarter, with --half=2).
     *
     * WHY. The device runs out of GPU memory before Celeste finishes loading:
     * 207 MiB of atlases against ~112 MiB of CDRAM plus a contended main
     * partition (docs/mono-port.md). The high-resolution painted groups --
     * Portraits at 30 MiB, TheFall at 27, Mountain at 21 -- are drawn far
     * smaller than they are stored, so halving them is nearly free visually and
     * quarters their footprint.
     *
     * WHAT THIS MUST NOT BE USED ON. Celeste renders internally at 320x180, and
     * Gameplay0/Gui0 are pixel art 1:1 with that buffer. Halving those destroys
     * the art rather than saving memory invisibly. The caller decides which
     * groups get this, and tools/package.py holds that list.
     *
     * A CALLER OBLIGATION for anything drawn at a size derived from its own
     * texture. Textbox.cs computes portraitScale = 240 / AttrInt("size", 160),
     * so a portrait draws at its texture size times that scale, and
     * Portraits.xml sets size on no sprite -- every one uses the default 160.
     * Halving the pixels therefore halves it on screen unless the staged
     * Portraits.xml also carries size="80", which doubles the scale and cancels
     * exactly. The packager does that; a hand-run of this tool would not.
     *
     * Placed before bleeding and compression so the block compressor sees final
     * pixels and any mip chain is built from the reduced base. */
    for (int hi = 0; hi < halvings; hi++) {
        int nw = 0, nh = 0;
        uint8_t *small;

        if (img.width <= 1 && img.height <= 1)
            break;
        small = downsample_box(img.rgba, img.width, img.height, &nw, &nh);
        free(img.rgba);
        img.rgba = small;
        img.width = nw;
        img.height = nh;
        img.rgba_size = (size_t)nw * (size_t)nh * 4;
        if (g_verbose)
            fprintf(stderr, "%s: halved to %dx%d\n", g_prog, nw, nh);
    }

    int opaque = img.transparent_px == 0 && img.translucent_px == 0;

    if (want_digest) {
        /* CRC-32 (the zlib/PNG polynomial) concatenated with Adler-32: 64 bits
         * total, and both are one C-speed call away in Python's zlib, so
         * verify_corpus.py can hash a gigabyte of decoded pixels per run
         * without a Python-level byte loop. */
        printf("%08x%08x %dx%d hasAlpha=%d %zu\n",
               crc32_update(0, img.rgba, img.rgba_size),
               adler32_of(img.rgba, img.rgba_size), img.width, img.height,
               img.src_has_alpha, img.rgba_size);
        if (!stats_only && !out_path && !png_path && !rgba_path) {
            free(img.rgba);
            return 0;
        }
    }

    if (stats_only) {
        double npx = (double)img.width * (double)img.height;
        printf("%s\n", in_path);
        printf("  dims            %dx%d (%.2f Mpx)\n", img.width, img.height,
               npx / 1048576.0);
        printf("  hasAlpha byte   %d\n", img.src_has_alpha);
        printf("  file bytes      %zu (consumed %zu, %zu trailing)\n", in_size,
               img.bytes_consumed, in_size - img.bytes_consumed);
        printf("  decoded bytes   %zu (%.2f MiB)\n", img.rgba_size,
               (double)img.rgba_size / 1048576.0);
        printf("  runs            %llu (avg %.2f px/run)\n",
               (unsigned long long)img.runs,
               img.runs ? npx / (double)img.runs : 0.0);
        printf("  a==255 px       %llu (%.1f%%)\n",
               (unsigned long long)img.opaque_px, 100.0 * (double)img.opaque_px / npx);
        printf("  a==0 px         %llu (%.1f%%)\n",
               (unsigned long long)img.transparent_px,
               100.0 * (double)img.transparent_px / npx);
        printf("  0<a<255 px      %llu (%.3f%%)\n",
               (unsigned long long)img.translucent_px,
               100.0 * (double)img.translucent_px / npx);
        printf("  premul breaks   %llu (max(r,g,b) > a)\n",
               (unsigned long long)img.premul_violations);
        printf("  overshoot       %zu bytes past the image\n", img.overshoot);
        printf("  fully opaque    %s -> would store %s\n", opaque ? "yes" : "no",
               want_raw ? "RGBA8888" : (opaque && !force_dxt5 ? "UBC1" : "UBC3"));
    }

    if (png_path)  write_png(png_path, img.rgba, img.width, img.height);
    if (rgba_path) {
        FILE *f = fopen(rgba_path, "wb");
        if (!f) die("cannot write '%s': %s", rgba_path, strerror(errno));
        if (fwrite(img.rgba, 1, img.rgba_size, f) != img.rgba_size)
            die("short write on '%s'", rgba_path);
        fclose(f);
    }

    /* --verify on its own encodes into memory and reports, writing nothing. */
    if (!out_path && !want_verify) { free(img.rgba); return 0; }

    if (bleed_passes > 0 && !opaque)
        bleed_rgb(img.rgba, img.width, img.height, bleed_passes);

    uint32_t format;
    size_t block_bytes;
    if (want_raw) {
        format = CVTX_FMT_RGBA8888;
        block_bytes = 4; /* bytes per pixel in this case */
    } else if (!opaque || force_dxt5) {
        format = CVTX_FMT_UBC3;
        block_bytes = 16;
    } else {
        format = CVTX_FMT_UBC1;
        block_bytes = 8;
    }

    int mip_count = want_mips ? mip_levels_for(img.width, img.height) : 1;

    /* Build the payload one level at a time. */
    size_t payload_cap = 0;
    {
        int lw = img.width, lh = img.height;
        for (int l = 0; l < mip_count; l++) {
            payload_cap += format == CVTX_FMT_RGBA8888
                               ? (size_t)lw * (size_t)lh * 4
                               : bc_level_size(lw, lh, block_bytes);
            lw = lw > 1 ? lw / 2 : 1;
            lh = lh > 1 ? lh / 2 : 1;
        }
    }
    uint8_t *payload = (uint8_t *)xmalloc(payload_cap, "CVTX payload");

    verify_stats vs;
    memset(&vs, 0, sizeof vs);

    size_t poff = 0;
    uint8_t *level = img.rgba;   /* level 0 is the decoded image */
    int lw = img.width, lh = img.height;
    size_t level0_size = 0;
    for (int l = 0; l < mip_count; l++) {
        size_t lsize = format == CVTX_FMT_RGBA8888
                           ? (size_t)lw * (size_t)lh * 4
                           : bc_level_size(lw, lh, block_bytes);
        if (format == CVTX_FMT_RGBA8888)
            memcpy(payload + poff, level, lsize);
        else
            compress_bc(level, lw, lh, format == CVTX_FMT_UBC3, hq,
                        payload + poff);
        if (want_verify) {
            if (format == CVTX_FMT_RGBA8888)
                verify_level_raw(level, lw, lh, payload + poff, &vs);
            else
                verify_level(level, lw, lh, format, payload + poff, &vs);
        }
        if (l == 0) level0_size = lsize;
        poff += lsize;

        if (l + 1 < mip_count) {
            int nw, nh;
            uint8_t *next = downsample_box(level, lw, lh, &nw, &nh);
            if (level != img.rgba) free(level);
            level = next;
            lw = nw;
            lh = nh;
        }
    }
    if (level != img.rgba) free(level);

    int stored_w = format == CVTX_FMT_RGBA8888 ? img.width  : ((img.width + 3) / 4) * 4;
    int stored_h = format == CVTX_FMT_RGBA8888 ? img.height : ((img.height + 3) / 4) * 4;

    uint32_t flags = 0;
    if (img.src_has_alpha)                 flags |= CVTX_FLAG_SRC_HAS_ALPHA;
    if (format != CVTX_FMT_RGBA8888 &&
        (stored_w != img.width || stored_h != img.height))
        flags |= CVTX_FLAG_EDGE_CLAMPED;
    if (bleed_passes > 0 && !opaque)       flags |= CVTX_FLAG_RGB_BLED;
    if (img.premul_violations == 0)        flags |= CVTX_FLAG_PREMULTIPLIED;
    if (mip_count > 1)                     flags |= CVTX_FLAG_MIPS_BOX;

    if (poff > 0xFFFFFFFFu) die("payload of %zu bytes does not fit the header", poff);

    /* Header written field by field, little-endian, so the on-disk layout does
     * not depend on the host compiler's struct packing. */
    uint8_t hdr[CVTX_HEADER_SIZE];
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr + 0, CVTX_MAGIC, 4);
    wr16le(hdr + 4, CVTX_VERSION);
    wr16le(hdr + 6, CVTX_HEADER_SIZE);
    wr32le(hdr + 8,  format);
    wr32le(hdr + 12, flags);
    wr32le(hdr + 16, (uint32_t)img.width);
    wr32le(hdr + 20, (uint32_t)img.height);
    wr32le(hdr + 24, (uint32_t)stored_w);
    wr32le(hdr + 28, (uint32_t)stored_h);
    wr32le(hdr + 32, (uint32_t)mip_count);
    wr32le(hdr + 36, CVTX_HEADER_SIZE);          /* data_offset */
    wr32le(hdr + 40, (uint32_t)poff);            /* data_size, all levels */
    wr32le(hdr + 44, (uint32_t)level0_size);
    wr32le(hdr + 48, (uint32_t)block_bytes);
    /* hdr + 52 .. 63 reserved, zero */

    /* Write to a temp file then rename, so an interrupted run never leaves a
     * half-written texture that a resumed run would trust. */
    if (out_path) {
        size_t tmp_len = strlen(out_path) + 8;
        char *tmp_path = (char *)xmalloc(tmp_len, "temp path");
        snprintf(tmp_path, tmp_len, "%s.tmp", out_path);

        FILE *f = fopen(tmp_path, "wb");
        if (!f) die("cannot write '%s': %s", tmp_path, strerror(errno));
        if (fwrite(hdr, 1, sizeof hdr, f) != sizeof hdr ||
            (poff && fwrite(payload, 1, poff, f) != poff)) {
            fclose(f);
            remove(tmp_path);
            die("short write on '%s'", tmp_path);
        }
        if (fclose(f) != 0) { remove(tmp_path); die("error closing '%s'", tmp_path); }
        if (rename(tmp_path, out_path) != 0) {
            remove(tmp_path);
            die("cannot rename '%s' -> '%s': %s", tmp_path, out_path, strerror(errno));
        }
        free(tmp_path);
    }

    int rc = 0;

    /* --verify with an output path also reads the file back off disk and
     * compares it with the bytes we meant to write. This is what turns "stored
     * verbatim" into a measurement instead of an assertion, and it is the only
     * check that can see a short write, a wrong data_offset/data_size in the
     * header, or a rename that landed somewhere unexpected. */
    if (want_verify && out_path) {
        size_t got_size = 0;
        uint8_t *got = read_whole_file(out_path, &got_size);
        size_t want_size = sizeof hdr + poff;
        int bad = 0;
        if (got_size != want_size) {
            fprintf(stderr, "%s: %s: readback is %zu bytes, expected %zu\n",
                    g_prog, out_path, got_size, want_size);
            bad = 1;
        } else if (memcmp(got, hdr, sizeof hdr) != 0) {
            fprintf(stderr, "%s: %s: readback header differs from the header "
                            "written\n", g_prog, out_path);
            bad = 1;
        } else if (poff && memcmp(got + sizeof hdr, payload, poff) != 0) {
            fprintf(stderr, "%s: %s: readback payload differs from the payload "
                            "written\n", g_prog, out_path);
            bad = 1;
        }
        free(got);
        if (bad) rc = 4;
        else
            printf("readback %s: %zu bytes on disk byte-identical to the "
                   "%zu-byte header + %zu-byte payload written\n",
                   out_path, got_size, sizeof hdr, poff);
    }

    if (want_verify) {
        const char *label = out_path ? out_path : in_path;
        if (vs.pixels == 0) {
            printf("verify %s: no pixels compared\n", label);
        } else {
            int nchan = format == CVTX_FMT_UBC1 ? 3 : 4;
            double mse = 0.0;
            for (int k = 0; k < nchan; k++) mse += vs.sq_err[k];
            mse /= (double)vs.pixels * (double)nchan;
            double psnr = mse > 0.0 ? 10.0 * log10(255.0 * 255.0 / mse) : 1e9;
            printf("verify %s: %s %dx%d over %llu px%s\n", label,
                   format == CVTX_FMT_UBC3     ? "UBC3"
                   : format == CVTX_FMT_UBC1   ? "UBC1"
                                               : "RGBA8888",
                   img.width, img.height, (unsigned long long)vs.pixels,
                   mip_count > 1 ? " (all mip levels)" : "");
            printf("  exact px       %llu (%.2f%%)\n",
                   (unsigned long long)vs.exact,
                   100.0 * (double)vs.exact / (double)vs.pixels);
            printf("  within +-8     %llu (%.2f%%)\n",
                   (unsigned long long)vs.within8,
                   100.0 * (double)vs.within8 / (double)vs.pixels);
            printf("  max err R/G/B/A %u/%u/%u/%u\n", vs.max_err[0],
                   vs.max_err[1], vs.max_err[2],
                   nchan == 4 ? vs.max_err[3] : 0u);
            printf("  rmse           %.3f\n", sqrt(mse));
            if (mse > 0.0) printf("  psnr           %.2f dB\n", psnr);
            else           printf("  psnr           inf (measured bit-exact: "
                                  "every compared texel matched)\n");
            if (nchan == 4) {
                printf("  alpha exact    %llu (%.2f%%), class preserved %llu "
                       "(%.2f%%)\n",
                       (unsigned long long)vs.alpha_exact,
                       100.0 * (double)vs.alpha_exact / (double)vs.pixels,
                       (unsigned long long)vs.alpha_class_ok,
                       100.0 * (double)vs.alpha_class_ok / (double)vs.pixels);
                printf("  premul leak    %llu of %llu a==0 px (%.3f%%), "
                       "max %u, mean %.2f\n",
                       (unsigned long long)vs.leak_px,
                       (unsigned long long)vs.src_transparent,
                       vs.src_transparent
                           ? 100.0 * (double)vs.leak_px / (double)vs.src_transparent
                           : 0.0,
                       vs.leak_max,
                       vs.leak_px ? vs.leak_sum / (double)vs.leak_px : 0.0);
                printf("  premul broken  %llu px (%.3f%%), worst rgb-a = %u\n",
                       (unsigned long long)vs.premul_broken_px,
                       100.0 * (double)vs.premul_broken_px / (double)vs.pixels,
                       vs.premul_broken_max);
            }
            if (min_psnr > 0.0 && psnr < min_psnr) {
                fprintf(stderr,
                        "%s: %s: PSNR %.2f dB is below the required %.2f dB\n",
                        g_prog, label, psnr, min_psnr);
                if (rc == 0) rc = 3;   /* a readback failure outranks this */
            }
        }
    }

    if (g_verbose) {
        const char *fname = format == CVTX_FMT_UBC1   ? "UBC1"
                            : format == CVTX_FMT_UBC3 ? "UBC3"
                                                      : "RGBA8888";
        printf("%s: %dx%d %s mips=%d  src %zu -> out %zu bytes "
               "(%.2fx smaller than decoded RGBA)\n",
               out_path ? out_path : in_path, img.width, img.height, fname,
               mip_count, in_size,
               poff + sizeof hdr,
               (double)img.rgba_size / (double)(poff + sizeof hdr));
    }

    free(payload);
    free(img.rgba);
    return rc;
}
