// Alpha of a rectangle of a packaged .cvtx texture, decoded on the CPU.
//
// The compiled crystal outline (src/fasthook/OutlineAtlas.cs) needs the alpha
// of a few dozen small atlas regions once. Reading them back from the GPU would
// close the frame's scene and drain the GPU, so they come from the same
// container the loader uploaded instead: one read of the block rows covering
// all requested rectangles, from the archive (CvtxPak) or the standalone file.
// RGBA8888, BC1 (punch-through alpha) and BC3 (interpolated alpha) are handled.
using System;
using System.IO;
using System.Runtime.InteropServices;

namespace CelesteVita
{
    public static class CvtxAlpha
    {
        // `assetPath` is VirtualTexture.Path; `contentDirectory` Engine.ContentDirectory.
        // Returns the level-0 alpha of rows [y0, y1) at full texture width, or null.
        public static byte[] ReadRows(string assetPath, string contentDirectory, int y0, int y1, out int width)
        {
            width = 0;
            string rel = assetPath.Replace('\\', '/');
            if (rel.EndsWith(".data"))
                rel = rel.Substring(0, rel.Length - 5) + ".cvtx";
            byte[] header = new byte[CvtxImage.HeaderSize];
            bool pak = CvtxPak.Available && CvtxPak.ReadHeader(rel, header, header.Length);
            string file = Path.ChangeExtension(Path.Combine(contentDirectory, assetPath), ".cvtx");
            if (!pak)
            {
                if (!File.Exists(file))
                    return null;
                using (var s = File.OpenRead(file))
                    if (s.Read(header, 0, header.Length) != header.Length)
                        return null;
            }
            if (header[0] != 'C' || header[1] != 'V' || header[2] != 'T' || header[3] != 'X')
                return null;
            var format = (CvtxFormat) BitConverter.ToUInt32(header, 8);
            int w = (int) BitConverter.ToUInt32(header, 16), h = (int) BitConverter.ToUInt32(header, 20);
            int storedW = (int) BitConverter.ToUInt32(header, 24);
            int dataOffset = (int) BitConverter.ToUInt32(header, 36);
            y0 = Math.Max(0, y0); y1 = Math.Min(h, y1);
            if (y1 <= y0)
                return null;
            int rowBytes, firstRow, rowCount, rowsPerUnit;
            if (format == CvtxFormat.Rgba8888) { rowBytes = storedW * 4; rowsPerUnit = 1; }
            else if (format == CvtxFormat.Ubc1) { rowBytes = (storedW / 4) * 8; rowsPerUnit = 4; }
            else if (format == CvtxFormat.Ubc3) { rowBytes = (storedW / 4) * 16; rowsPerUnit = 4; }
            else return null;
            firstRow = y0 / rowsPerUnit;
            rowCount = (y1 + rowsPerUnit - 1) / rowsPerUnit - firstRow;
            int count = rowBytes * rowCount;
            byte[] raw = new byte[count];
            if (pak)
            {
                GCHandle pin = GCHandle.Alloc(raw, GCHandleType.Pinned);
                try
                {
                    if (CvtxPak.ReadEntryPayload(rel, pin.AddrOfPinnedObject(), count, dataOffset + firstRow * rowBytes) != count)
                        return null;
                }
                finally { pin.Free(); }
            }
            else
            {
                using (var s = File.OpenRead(file))
                {
                    s.Seek(dataOffset + (long) firstRow * rowBytes, SeekOrigin.Begin);
                    int got = 0;
                    while (got < count)
                    {
                        int n = s.Read(raw, got, count - got);
                        if (n <= 0) return null;
                        got += n;
                    }
                }
            }
            width = w;
            byte[] alpha = new byte[w * (y1 - y0)];
            int baseY = firstRow * rowsPerUnit;
            if (format == CvtxFormat.Rgba8888)
            {
                for (int y = y0; y < y1; y++)
                    for (int x = 0; x < w; x++)
                        alpha[(y - y0) * w + x] = raw[(y - baseY) * rowBytes + x * 4 + 3];
                return alpha;
            }
            var block = new byte[16];
            for (int by = 0; by < rowCount; by++)
                for (int bx = 0; bx < storedW / 4; bx++)
                {
                    int at = by * rowBytes + bx * (format == CvtxFormat.Ubc3 ? 16 : 8);
                    if (format == CvtxFormat.Ubc3) Bc3Alpha(raw, at, block);
                    else Bc1Alpha(raw, at, block);
                    for (int py = 0; py < 4; py++)
                    {
                        int y = baseY + by * 4 + py;
                        if (y < y0 || y >= y1) continue;
                        for (int px = 0; px < 4; px++)
                        {
                            int x = bx * 4 + px;
                            if (x < w) alpha[(y - y0) * w + x] = block[py * 4 + px];
                        }
                    }
                }
            return alpha;
        }

        // BC3 alpha block: two endpoints and 16 3-bit indices.
        public static void Bc3Alpha(byte[] b, int at, byte[] out16)
        {
            int a0 = b[at], a1 = b[at + 1];
            var levels = new int[8];
            levels[0] = a0; levels[1] = a1;
            if (a0 > a1)
                for (int i = 1; i <= 6; i++) levels[i + 1] = ((7 - i) * a0 + i * a1 + 3) / 7;
            else
            {
                for (int i = 1; i <= 4; i++) levels[i + 1] = ((5 - i) * a0 + i * a1 + 2) / 5;
                levels[6] = 0; levels[7] = 255;
            }
            ulong bits = 0;
            for (int i = 0; i < 6; i++) bits |= (ulong) b[at + 2 + i] << (8 * i);
            for (int p = 0; p < 16; p++)
                out16[p] = (byte) levels[(int) ((bits >> (3 * p)) & 7)];
        }

        // BC1: index 3 is transparent when color0 <= color1, otherwise all opaque.
        public static void Bc1Alpha(byte[] b, int at, byte[] out16)
        {
            int c0 = b[at] | b[at + 1] << 8, c1 = b[at + 2] | b[at + 3] << 8;
            uint bits = BitConverter.ToUInt32(b, at + 4);
            for (int p = 0; p < 16; p++)
                out16[p] = (byte) (c0 <= c1 && ((bits >> (2 * p)) & 3) == 3 ? 0 : 255);
        }
    }
}
