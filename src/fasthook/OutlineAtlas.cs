// One-pixel black silhouettes of the crystal spinner artwork, so the spinner
// outline is one sprite per image instead of four.
//
// Border draws each image four times in black, offset by one pixel up, down,
// left and right. With premultiplied alpha blending each pass scales the
// destination by (1 - a), so the four together scale it by the product over the
// four shifted copies. A texture whose alpha is 1 - that product, one texel
// larger on every side, drawn once at the same position gives the same result:
// exactly where the artwork alpha is 0 or 1, and to within 8-bit rounding at
// partially transparent texels. A quarter turn or a flip maps the four offsets
// onto themselves, so rotated connector images are covered too; other rotations
// and scales keep the four draws.
//
// Built once, on first use, for every crystal texture in every colour, into a
// texture the GPU has never sampled (uploading into one it may be sampling
// would stall the frame). Alpha comes from the packaged atlas on disk
// (CelesteVita.CvtxAlpha), never from the GPU.
using System;
using System.Collections.Generic;
using Celeste;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

namespace CelesteVita.Fast
{
    public static class OutlineAtlas
    {
        static bool tried;
        static VirtualTexture page;
        static Texture2D texture;
        static Dictionary<long, Rectangle> cells;

        // Open-addressing copy of `cells`, so the per-image lookup is a few
        // integer compares rather than a generic dictionary with comparer calls.
        static long[] slotKeys;
        static Rectangle[] slotCells;

        static void BuildSlots()
        {
            int size = 16;
            while (size < cells.Count * 4) size *= 2;
            slotKeys = new long[size];
            slotCells = new Rectangle[size];
            for (int i = 0; i < size; i++) slotKeys[i] = -1;
            foreach (var kv in cells)
            {
                int h = Slot(kv.Key, size);
                while (slotKeys[h] != -1) h = (h + 1) & (size - 1);
                slotKeys[h] = kv.Key;
                slotCells[h] = kv.Value;
            }
        }

        static int Slot(long key, int size)
        {
            ulong k = (ulong) key * 0x9E3779B97F4A7C15UL;
            return (int) (k >> 40) & (size - 1);
        }

        static bool Find(long key, out Rectangle cell)
        {
            long[] keys = slotKeys;
            int mask = keys.Length - 1, h = Slot(key, keys.Length);
            while (true)
            {
                long k = keys[h];
                if (k == key) { cell = slotCells[h]; return true; }
                if (k == -1) { cell = default(Rectangle); return false; }
                h = (h + 1) & mask;
            }
        }

        static long Key(Rectangle r)
        {
            ulong k = (ulong) (ushort) r.X << 48 | (ulong) (ushort) r.Y << 32 |
                      (ulong) (ushort) r.Width << 16 | (ushort) r.Height;
            return (long) k;
        }

        // The silhouette cell for this artwork, or false to keep the four draws.
        public static bool TryGet(MTexture source, out Texture2D atlas, out Rectangle cell)
        {
            atlas = null;
            cell = default(Rectangle);
            if (!tried)
                Build();
            if (texture == null || source.Texture != page)
                return false;
            if (!Find(Key(source.ClipRect), out cell))
                return false;
            atlas = texture;
            return true;
        }

        static void Build()
        {
            tried = true;
            try
            {
                var sources = new List<MTexture>();
                foreach (string color in new[] { "blue", "red", "purple", "white" })
                {
                    foreach (MTexture fg in GFX.Game.GetAtlasSubtextures("danger/crystal/fg_" + color))
                    {
                        // The four quadrants CrystalStaticSpinner.CreateSprites cuts.
                        sources.Add(fg.GetSubtexture(0, 0, 14, 14));
                        sources.Add(fg.GetSubtexture(10, 0, 14, 14));
                        sources.Add(fg.GetSubtexture(10, 10, 14, 14));
                        sources.Add(fg.GetSubtexture(0, 10, 14, 14));
                    }
                    sources.AddRange(GFX.Game.GetAtlasSubtextures("danger/crystal/bg_" + color));
                }
                if (sources.Count == 0)
                    return;
                VirtualTexture p = sources[0].Texture;
                var unique = new Dictionary<long, Rectangle>();
                foreach (MTexture m in sources)
                {
                    if (m.Texture != p)
                    {
                        Console.WriteLine("crystal-outline: crystal art spans atlas pages; four-pass outline kept");
                        return;
                    }
                    Rectangle r = m.ClipRect;
                    if (r.Width <= 0 || r.Height <= 0)
                        continue;
                    unique[Key(r)] = r;
                }
                // Read the atlas alpha in bands of nearby rows: the crystal art sits
                // in a few clusters, far apart in the atlas.
                var sorted = new List<Rectangle>(unique.Values);
                sorted.Sort((a, b) => a.Y.CompareTo(b.Y));
                var bands = new List<int[]>();       // {y0, y1}
                foreach (Rectangle r in sorted)
                {
                    if (bands.Count > 0 && r.Y <= bands[bands.Count - 1][1] + 32)
                        bands[bands.Count - 1][1] = Math.Max(bands[bands.Count - 1][1], r.Bottom);
                    else
                        bands.Add(new[] { r.Y, r.Bottom });
                }
                var bandAlpha = new List<byte[]>();
                int width = 0;
                foreach (int[] band in bands)
                {
                    byte[] a = CelesteVita.CvtxAlpha.ReadRows(p.Path, Engine.ContentDirectory, band[0], band[1], out width);
                    if (a == null)
                    {
                        Console.WriteLine("crystal-outline: atlas alpha unavailable for " + p.Path + "; four-pass outline kept");
                        return;
                    }
                    bandAlpha.Add(a);
                }
                // Shelf-pack the (w + 2) x (h + 2) cells, one empty texel between.
                const int AtlasWidth = 256;
                var placed = new Dictionary<long, Rectangle>();
                int x = 0, y = 0, shelf = 0;
                foreach (var kv in unique)
                {
                    int cw = kv.Value.Width + 2, ch = kv.Value.Height + 2;
                    if (cw + 1 > AtlasWidth)
                        return;
                    if (x + cw + 1 > AtlasWidth) { x = 0; y += shelf + 1; shelf = 0; }
                    placed[kv.Key] = new Rectangle(x, y, cw, ch);
                    x += cw + 1;
                    shelf = Math.Max(shelf, ch);
                }
                int height = 1;
                while (height < y + shelf + 1) height *= 2;
                var pixels = new Color[AtlasWidth * height];
                foreach (var kv in placed)
                {
                    Rectangle src = unique[kv.Key], dst = kv.Value;
                    int bi = 0;
                    while (src.Y >= bands[bi][1]) bi++;
                    byte[] alpha = bandAlpha[bi];
                    int minY = bands[bi][0];
                    for (int cy = 0; cy < dst.Height; cy++)
                        for (int cx = 0; cx < dst.Width; cx++)
                        {
                            // Cell texel (cx, cy) is source texel (cx - 1, cy - 1); its
                            // silhouette is the union of the four neighbours.
                            float keep = 1f;
                            keep *= 1f - Alpha(alpha, width, src, minY, cx - 1, cy - 2) / 255f;
                            keep *= 1f - Alpha(alpha, width, src, minY, cx - 1, cy) / 255f;
                            keep *= 1f - Alpha(alpha, width, src, minY, cx - 2, cy - 1) / 255f;
                            keep *= 1f - Alpha(alpha, width, src, minY, cx, cy - 1) / 255f;
                            int a = (int) Math.Round((1f - keep) * 255f);
                            pixels[(dst.Y + cy) * AtlasWidth + dst.X + cx] = new Color(0, 0, 0, a);
                        }
                }
                var t = new Texture2D(Engine.Graphics.GraphicsDevice, AtlasWidth, height);
                t.SetData(pixels);
                page = p;
                cells = placed;
                BuildSlots();
                texture = t;
                Console.WriteLine("crystal-outline: " + placed.Count + " silhouettes in a " + AtlasWidth + "x" + height + " texture");
            }
            catch (Exception e)
            {
                Console.WriteLine("crystal-outline: build failed; four-pass outline kept: " + e.Message);
                texture = null;
            }
        }

        static int Alpha(byte[] alpha, int width, Rectangle src, int minY, int sx, int sy)
        {
            if (sx < 0 || sy < 0 || sx >= src.Width || sy >= src.Height)
                return 0;
            return alpha[(src.Y + sy - minY) * width + src.X + sx];
        }
    }
}
