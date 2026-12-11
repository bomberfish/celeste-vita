#!/usr/bin/env python3
"""Verify a captured Vita frame without looking at the console.

Reads the 24-bit BMP the smoke test writes and reports the centre pixel plus a
whole-image average, optionally asserting an expected colour. This is what makes
the headless loop able to answer "did it actually render" rather than only "did
it not crash".

    scripts/check-frame.py work/crash/frame.bmp --expect 128,38,128 --tolerance 12
"""
from __future__ import annotations

import argparse
import struct
import sys


def read_bmp(path: str):
    data = open(path, "rb").read()
    if data[:2] != b"BM":
        sys.exit(f"{path}: not a BMP")
    pixel_off = struct.unpack_from("<I", data, 10)[0]
    width, height = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    if bpp != 24:
        sys.exit(f"{path}: expected 24bpp, got {bpp}")
    row_bytes = width * 3
    pad = (4 - (row_bytes % 4)) % 4
    rows = []
    for y in range(height):
        off = pixel_off + y * (row_bytes + pad)
        row = []
        for x in range(width):
            b, g, r = data[off + x * 3], data[off + x * 3 + 1], data[off + x * 3 + 2]
            row.append((r, g, b))
        rows.append(row)
    rows.reverse()          # BMP stores bottom-up
    return width, height, rows


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("bmp")
    ap.add_argument("--expect", help="r,g,b in 0-255")
    ap.add_argument("--tolerance", type=int, default=10)
    args = ap.parse_args()

    w, h, rows = read_bmp(args.bmp)
    centre = rows[h // 2][w // 2]
    total = [0, 0, 0]
    distinct = set()
    for row in rows[::16]:
        for px in row[::16]:
            for i in range(3):
                total[i] += px[i]
            distinct.add(px)
    n = len(rows[::16]) * len(rows[0][::16])
    avg = tuple(v // n for v in total)

    print(f"{args.bmp}: {w}x{h}")
    print(f"  centre pixel : rgb{centre}")
    print(f"  average      : rgb{avg}")
    print(f"  distinct (sampled): {len(distinct)}")
    # A histogram beats a single pixel: "the centre is black" and "the whole
    # frame is black" are very different diagnoses.
    counts = {}
    for row in rows[::8]:
        for px in row[::8]:
            counts[px] = counts.get(px, 0) + 1
    total_s = sum(counts.values())
    print("  top colours:")
    for px, n in sorted(counts.items(), key=lambda kv: -kv[1])[:5]:
        print(f"    rgb{px}  {100.0 * n / total_s:5.1f}%")

    if len(distinct) == 1 and centre == (0, 0, 0):
        print("  !! the frame is uniformly black -- nothing was drawn")
        return 1

    if args.expect:
        want = tuple(int(v) for v in args.expect.split(","))
        delta = max(abs(centre[i] - want[i]) for i in range(3))
        if delta <= args.tolerance:
            print(f"  MATCH expected rgb{want} (max channel delta {delta})")
        else:
            print(f"  !! MISMATCH: expected rgb{want}, got rgb{centre} "
                  f"(max channel delta {delta})")
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
