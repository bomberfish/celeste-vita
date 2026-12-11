#!/usr/bin/env python3
"""
cvtxdecode.py -- an independent reader for the CVTX container.

atlasconv's own --verify decodes the blocks it just wrote with the same source
file that wrote them, so an ordering or layout mistake would cancel out.  This
module is a second, deliberately separate implementation, written from the
format spec in docs/packaging.md and the published BC1/BC3 block layout rather
than from atlasconv.c.  With --compare it decodes a CVTX back to RGBA and
measures the error against refdecode.py -- the transliteration of the game's own
decoder -- so the whole chain

    .data --(atlasconv C decoder)--> RGBA --(stb_dxt)--> CVTX
          --(this file)--> RGBA  vs  .data --(IL oracle)--> RGBA

is checked end to end by code that shares nothing but the file format.

It is also the reference the Vita loader can be read against: mip level n starts
at header_size + sum of the sizes of levels 0..n-1, each level is
ceil(w/4) * ceil(h/4) blocks in row-major order, and w/h halve (floor, min 1)
per level.

usage: cvtxdecode.py <file.cvtx> [--rgba OUT] [--compare SOURCE.data]
exit status: 0 ok, 1 problem
"""

import os
import struct
import sys

HEADER_SIZE = 64
FMT_RGBA8888, FMT_UBC1, FMT_UBC3 = 0, 1, 3
BLOCK_BYTES = {FMT_RGBA8888: 4, FMT_UBC1: 8, FMT_UBC3: 16}


def _c565(v):
    r = (v >> 11) & 0x1F
    g = (v >> 5) & 0x3F
    b = v & 0x1F
    return ((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2))


def _bc1_colors(block, off, opaque):
    c0, c1 = struct.unpack_from("<HH", block, off)
    p0, p1 = _c565(c0), _c565(c1)
    if c0 > c1 or opaque:
        p2 = tuple((2 * p0[k] + p1[k] + 1) // 3 for k in range(3))
        p3 = tuple((p0[k] + 2 * p1[k] + 1) // 3 for k in range(3))
        a = (255, 255, 255, 255)
    else:
        p2 = tuple((p0[k] + p1[k] + 1) // 2 for k in range(3))
        p3 = (0, 0, 0)
        a = (255, 255, 255, 0)
    pal = [p0 + (a[0],), p1 + (a[1],), p2 + (a[2],), p3 + (a[3],)]
    bits = struct.unpack_from("<I", block, off + 4)[0]
    return [pal[(bits >> (2 * i)) & 3] for i in range(16)]


def _bc3_alpha(block, off):
    a0, a1 = block[off], block[off + 1]
    tab = [a0, a1]
    if a0 > a1:
        tab += [((7 - i) * a0 + i * a1 + 3) // 7 for i in range(1, 7)]
    else:
        tab += [((5 - i) * a0 + i * a1 + 2) // 5 for i in range(1, 5)]
        tab += [0, 255]
    bits = 0
    for i in range(6):
        bits |= block[off + 2 + i] << (8 * i)
    return [tab[(bits >> (3 * i)) & 7] for i in range(16)]


def read_header(path):
    with open(path, "rb") as f:
        raw = f.read(HEADER_SIZE)
    if len(raw) < HEADER_SIZE or raw[0:4] != b"CVTX":
        raise ValueError("%s: not a CVTX file" % path)
    h = {}
    h["version"], h["header_size"] = struct.unpack_from("<HH", raw, 4)
    (h["format"], h["flags"], h["width"], h["height"], h["stored_width"],
     h["stored_height"], h["mip_count"], h["data_offset"], h["data_size"],
     h["level0_size"], h["block_bytes"]) = struct.unpack_from("<11I", raw, 8)
    return h


def decode(path, level=0):
    """Return (w, h, bytearray RGBA) for one mip level."""
    h = read_header(path)
    with open(path, "rb") as f:
        f.seek(h["data_offset"])
        payload = f.read(h["data_size"])

    fmt = h["format"]
    bb = BLOCK_BYTES[fmt]
    w, hh = h["width"], h["height"]
    off = 0
    for _ in range(level):
        off += (w * hh * 4 if fmt == FMT_RGBA8888
                else ((w + 3) // 4) * ((hh + 3) // 4) * bb)
        w = w // 2 if w > 1 else 1
        hh = hh // 2 if hh > 1 else 1

    if fmt == FMT_RGBA8888:
        return w, hh, bytearray(payload[off:off + w * hh * 4])

    out = bytearray(w * hh * 4)
    bw, bh = (w + 3) // 4, (hh + 3) // 4
    for by in range(bh):
        for bx in range(bw):
            p = off + (by * bw + bx) * bb
            if fmt == FMT_UBC3:
                px = _bc1_colors(payload, p + 8, True)
                al = _bc3_alpha(payload, p)
            else:
                px = _bc1_colors(payload, p, True)
                al = [255] * 16
            for j in range(4):
                y = by * 4 + j
                if y >= hh:
                    break
                row = (y * w) * 4
                for i in range(4):
                    x = bx * 4 + i
                    if x >= w:
                        break
                    c = px[j * 4 + i]
                    o = row + x * 4
                    out[o] = c[0]
                    out[o + 1] = c[1]
                    out[o + 2] = c[2]
                    out[o + 3] = al[j * 4 + i]
    return w, hh, out


def main(argv):
    if "-h" in argv[1:] or "--help" in argv[1:]:
        sys.stdout.write(__doc__)
        return 0
    args = [a for a in argv[1:] if not a.startswith("--")]
    if not args:
        sys.stderr.write(__doc__)
        return 1
    path = args[0]
    rgba_out = compare = None
    for i, a in enumerate(argv):
        if a == "--rgba":
            rgba_out = argv[i + 1]
        if a == "--compare":
            compare = argv[i + 1]

    h = read_header(path)
    name = {FMT_RGBA8888: "RGBA8888", FMT_UBC1: "UBC1", FMT_UBC3: "UBC3"}
    print("%s: %s %dx%d stored %dx%d mips=%d flags=0x%x payload=%d file=%d"
          % (path, name.get(h["format"], "?%d" % h["format"]), h["width"],
             h["height"], h["stored_width"], h["stored_height"],
             h["mip_count"], h["flags"], h["data_size"], os.path.getsize(path)))

    w, hh, rgba = decode(path, 0)
    if rgba_out:
        with open(rgba_out, "wb") as f:
            f.write(rgba)
        print("  wrote %d bytes of RGBA to %s" % (len(rgba), rgba_out))

    if compare:
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import refdecode
        sw, sh, _ha, src = refdecode.decode(compare)
        if (sw, sh) != (w, hh):
            print("  MISMATCH: source is %dx%d, container is %dx%d"
                  % (sw, sh, w, hh))
            return 1
        n = w * hh
        nchan = 4 if h["format"] == FMT_UBC3 else 3
        sq = 0
        mx = 0
        exact = 0
        near = 0
        for i in range(n):
            o = i * 4
            ok_e = True
            ok_n = True
            for k in range(nchan):
                d = src[o + k] - rgba[o + k]
                sq += d * d
                ad = abs(d)
                if ad > mx:
                    mx = ad
                if ad:
                    ok_e = False
                if ad > 8:
                    ok_n = False
            exact += ok_e
            near += ok_n
        mse = sq / float(n * nchan)
        import math
        psnr = 10.0 * math.log10(255.0 * 255.0 / mse) if mse else float("inf")
        print("  vs %s (game's own decoder):" % os.path.basename(compare))
        print("    exact px   %d (%.2f%%)" % (exact, 100.0 * exact / n))
        print("    within +-8 %d (%.2f%%)" % (near, 100.0 * near / n))
        print("    max err    %d" % mx)
        print("    rmse       %.3f" % math.sqrt(mse))
        print("    psnr       %.2f dB" % psnr)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
