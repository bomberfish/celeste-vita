// Celeste's own .data texture format.
//
// A transliteration of Monocle.VirtualTexture::Reload's decode loop, which the
// hook has to reproduce because it replaces that method outright and must still
// work on an install packaged with --keep-data (or one where a single atlas has
// no .cvtx beside it).
//
// tools/atlasconv/refdecode.py is the oracle: it is a line-by-line
// transliteration of the same CIL, and src/contenthook/tests checks this
// implementation against it byte for byte over the real atlases.
//
// Two differences from the game's version, both deliberate:
//   * the output buffer is supplied by the caller instead of a static 64 MiB
//     field, because that field is exactly the allocation this port cannot
//     afford;
//   * the 512 KiB sliding read window is replaced by reading the whole file,
//     since we are not trying to reproduce the game's memory profile, only its
//     output.

using System;
using System.IO;

namespace CelesteVita
{
    public static class DataImage
    {
        /// Decodes path into RGBA8888 (memory order R,G,B,A) -- exactly the
        /// bytes the game hands to Texture2D.SetData for a SurfaceFormat.Color
        /// texture. Returns the buffer, and reports the dimensions.
        public static byte[] Decode(string path, out int width, out int height)
        {
            byte[] src = File.ReadAllBytes(path);
            return Decode(src, out width, out height);
        }

        public static byte[] Decode(byte[] src, out int width, out int height)
        {
            if (src == null || src.Length < 9)
            {
                throw new InvalidDataException("truncated .data header");
            }

            int pos = 0;
            int w = src[0] | (src[1] << 8) | (src[2] << 16) | (src[3] << 24);
            int h = src[4] | (src[5] << 8) | (src[6] << 16) | (src[7] << 24);
            bool hasAlpha = src[8] == 1;
            pos = 9;

            if (w <= 0 || h <= 0 || w > 8192 || h > 8192)
            {
                throw new InvalidDataException("implausible .data dimensions " + w + "x" + h);
            }

            width = w;
            height = h;
            int total = w * h * 4;
            byte[] buffer = new byte[total];

            int o = 0;
            while (o < total)
            {
                // A run length of 0 would not advance, and the game would spin
                // forever on a corrupt file; refuse instead.
                int runBytes = src[pos] * 4;
                if (runBytes <= 0)
                {
                    throw new InvalidDataException("zero-length run in .data at " + pos);
                }

                if (hasAlpha)
                {
                    byte a = src[pos + 1];
                    if (a > 0)
                    {
                        buffer[o + 0] = src[pos + 4];   // R
                        buffer[o + 1] = src[pos + 3];   // G
                        buffer[o + 2] = src[pos + 2];   // B
                        buffer[o + 3] = a;              // A
                        pos += 5;
                    }
                    else
                    {
                        buffer[o + 0] = 0; buffer[o + 1] = 0;
                        buffer[o + 2] = 0; buffer[o + 3] = 0;
                        pos += 2;
                    }
                }
                else
                {
                    buffer[o + 0] = src[pos + 3];       // R
                    buffer[o + 1] = src[pos + 2];       // G
                    buffer[o + 2] = src[pos + 1];       // B
                    buffer[o + 3] = 255;                // A
                    pos += 4;
                }

                if (runBytes > 4)
                {
                    int end = o + runBytes;
                    if (end > total) end = total;
                    for (int i = o + 4; i < end; i += 4)
                    {
                        buffer[i + 0] = buffer[o + 0];
                        buffer[i + 1] = buffer[o + 1];
                        buffer[i + 2] = buffer[o + 2];
                        buffer[i + 3] = buffer[o + 3];
                    }
                }
                o += runBytes;
            }

            return buffer;
        }
    }
}
