#!/usr/bin/env python3
"""
refdecode.py -- reference implementation of Celeste's own .data decoder.

This is a line-by-line transliteration of the CIL of
``Monocle.VirtualTexture::Reload`` as it appears in Celeste 1.4.0.0's
Celeste.exe (disassembled with ikdasm).  It exists purely as an oracle for
verifying tools/atlasconv/atlasconv.c -- it is deliberately literal and slow,
including the game's 512 KiB sliding read window, so that any behavioural
divergence in the fast C decoder shows up as a byte difference.

It contains no game data; it only reads a file the caller supplies.

The decoded output is RGBA8888 in memory order R,G,B,A -- exactly the bytes the
game hands to Texture2D.SetData<byte>() for a SurfaceFormat.Color texture.

Reference CIL (Monocle.VirtualTexture):
    static readonly byte[] buffer = new byte[0x4000000];  // 4096*4096*4
    static readonly byte[] bytes  = new byte[0x80000];    // 512 KiB window
    const int ByteArraySize      = 0x80000;
    const int ByteArrayCheckSize = 0x7FFE0;

    stream.Read(bytes, 0, 0x80000);
    int pos = 0;
    int w = BitConverter.ToInt32(bytes, pos);
    int h = BitConverter.ToInt32(bytes, pos + 4);
    bool hasAlpha = bytes[pos + 8] == 1;
    pos += 9;
    int total = w * h * 4;
    int o = 0;
    while (o < total) {
        int runBytes = bytes[pos] * 4;
        if (hasAlpha) {
            byte a = bytes[pos + 1];
            if (a > 0) {
                buffer[o+0] = bytes[pos+4];   // R
                buffer[o+1] = bytes[pos+3];   // G
                buffer[o+2] = bytes[pos+2];   // B
                buffer[o+3] = a;              // A
                pos += 5;
            } else {
                buffer[o+0] = buffer[o+1] = buffer[o+2] = buffer[o+3] = 0;
                pos += 2;
            }
        } else {
            buffer[o+0] = bytes[pos+3];       // R
            buffer[o+1] = bytes[pos+2];       // G
            buffer[o+2] = bytes[pos+1];       // B
            buffer[o+3] = 255;                // A
            pos += 4;
        }
        if (runBytes > 4)
            for (int i = o + 4; i < o + runBytes; i += 4) {
                buffer[i+0] = buffer[o+0]; buffer[i+1] = buffer[o+1];
                buffer[i+2] = buffer[o+2]; buffer[i+3] = buffer[o+3];
            }
        o += runBytes;
        if (pos > 0x7FFE0) {
            int remaining = 0x80000 - pos;
            for (int i = 0; i < remaining; i++) bytes[i] = bytes[pos + i];
            stream.Read(bytes, remaining, 0x80000 - remaining);
            pos = 0;
        }
    }
    Texture = new Texture2D(gd, w, h);
    Texture.SetData<byte>(buffer, 0, total);
"""

import struct
import sys

BYTE_ARRAY_SIZE = 0x80000
BYTE_ARRAY_CHECK_SIZE = 0x7FFE0
BUFFER_SIZE = 0x4000000


def decode(path):
    """Return (width, height, hasAlpha, bytearray of w*h*4 RGBA bytes)."""
    with open(path, "rb") as stream:
        window = bytearray(BYTE_ARRAY_SIZE)
        n = stream.readinto(memoryview(window)[0:BYTE_ARRAY_SIZE])
        if n is None or n < 9:
            raise ValueError("%s: short read (%r bytes)" % (path, n))

        pos = 0
        w, h = struct.unpack_from("<ii", window, pos)
        has_alpha = window[pos + 8] == 1
        pos += 9

        total = w * h * 4
        if total < 0 or total > BUFFER_SIZE:
            raise ValueError(
                "%s: %dx%d needs %d bytes, the game's buffer is %d"
                % (path, w, h, total, BUFFER_SIZE)
            )
        buf = bytearray(BUFFER_SIZE)

        o = 0
        while o < total:
            run_bytes = window[pos] * 4
            if has_alpha:
                a = window[pos + 1]
                if a > 0:
                    buf[o + 0] = window[pos + 4]
                    buf[o + 1] = window[pos + 3]
                    buf[o + 2] = window[pos + 2]
                    buf[o + 3] = a
                    pos += 5
                else:
                    buf[o + 0] = 0
                    buf[o + 1] = 0
                    buf[o + 2] = 0
                    buf[o + 3] = 0
                    pos += 2
            else:
                buf[o + 0] = window[pos + 3]
                buf[o + 1] = window[pos + 2]
                buf[o + 2] = window[pos + 1]
                buf[o + 3] = 255
                pos += 4

            if run_bytes > 4:
                px = bytes(buf[o : o + 4])
                buf[o + 4 : o + run_bytes] = px * (run_bytes // 4 - 1)

            o += run_bytes

            if pos > BYTE_ARRAY_CHECK_SIZE:
                remaining = BYTE_ARRAY_SIZE - pos
                window[0:remaining] = window[pos : pos + remaining]
                stream.readinto(
                    memoryview(window)[remaining:BYTE_ARRAY_SIZE]
                )
                pos = 0

        return w, h, has_alpha, buf[0:total]


USAGE = ("usage: refdecode.py <input.data> [output.rgba]\n"
         "       prints w h hasAlpha and, with an output path, writes raw RGBA\n")


def main(argv):
    if len(argv) > 1 and argv[1] in ("-h", "--help"):
        sys.stdout.write(__doc__ + "\n" + USAGE)
        return 0
    if len(argv) < 2:
        sys.stderr.write(USAGE)
        return 2
    w, h, has_alpha, rgba = decode(argv[1])
    sys.stderr.write(
        "%s: %dx%d hasAlpha=%d -> %d bytes RGBA\n"
        % (argv[1], w, h, int(has_alpha), len(rgba))
    )
    if len(argv) > 2:
        with open(argv[2], "wb") as f:
            f.write(rgba)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
