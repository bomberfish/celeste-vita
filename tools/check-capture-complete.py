#!/usr/bin/env python3
"""Return success only for a complete, uncompressed Vita framebuffer BMP."""
from pathlib import Path
import struct
import sys


def complete(data):
    if len(data) < 54 or data[:2] != b'BM':
        return False
    declared, = struct.unpack_from('<I', data, 2)
    offset, = struct.unpack_from('<I', data, 10)
    width, height, planes, bits, compression = struct.unpack_from('<iiHHI', data, 18)
    if width <= 0 or height == 0 or planes != 1 or bits not in (24, 32) or compression != 0:
        return False
    stride = ((width * bits + 31) // 32) * 4
    return declared == len(data) and offset >= 54 and offset + stride * abs(height) <= len(data)


if __name__ == '__main__':
    try:
        raise SystemExit(0 if complete(Path(sys.argv[1]).read_bytes()) else 1)
    except OSError:
        raise SystemExit(1)
