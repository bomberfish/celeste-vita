// Reading the port's own texture container, and Celeste's .data format.
//
// This file deliberately contains no FNA or Celeste types. It is the part of
// the content hook that can be compiled and tested on a laptop, which matters
// because the alternative is debugging a byte-level format on a games console
// over FTP. See docs/packaging.md for the container spec and the reason the
// hook exists at all (Monocle's own decoder needs a permanent 64 MiB buffer and
// a full RGBA texture per atlas: 1010 MiB across Celeste's 1065 atlases,
// against roughly 340 MiB of usable RAM).

using System;
using System.IO;
using System.Runtime.InteropServices;

namespace CelesteVita
{
    public enum CvtxFormat
    {
        Rgba8888 = 0,
        Ubc1 = 1,   // DXT1,  8 bytes per 4x4 block, no alpha
        Ubc3 = 3,   // DXT5, 16 bytes per 4x4 block, 8-bit alpha
    }

    /// A decoded CVTX header plus its payload.
    public sealed class CvtxImage
    {
        public CvtxFormat Format;
        public int Width;         // logical, what Texture2D.Width must report
        public int Height;
        public int StoredWidth;   // block-aligned extent
        public int StoredHeight;
        public int MipCount;
        public int BlockBytes;
        public uint Flags;

        /// The pixel payload, in UNMANAGED memory: all mip levels, level 0
        /// first, no padding. Owned by this object; call Free() exactly once.
        ///
        /// Not a byte[], and that is the point. Staging an atlas through a
        /// managed array is what exhausted the heap on hardware -- the run died
        /// in TryLoad with
        ///
        ///     System.OutOfMemoryException
        ///       at (wrapper alloc) System.Object.AllocVector(intptr,intptr)
        ///       at CelesteVita.CvtxImage.TryLoad (System.String path)
        ///
        /// on Gui0.data, after which every later texture failed too. These
        /// buffers are megabytes each, live for the few microseconds between
        /// being read and being handed to the GPU, and are pure churn against a
        /// heap capped at 96 MiB that the game also needs for actual objects.
        /// Unmanaged memory takes them out of that budget entirely and out of
        /// the collector's way; the lifetime is short and explicit, so the usual
        /// argument for letting the GC own it does not apply.
        public IntPtr Payload;
        public int    PayloadLength;   // total, all mip levels
        public int    Level0Length;    // just the base level, which is uploaded

        /// Idempotent. Safe to call on a partially constructed image.
        public void Free()
        {
            if (Payload != IntPtr.Zero)
            {
                Marshal.FreeHGlobal(Payload);
                Payload = IntPtr.Zero;
            }
            PayloadLength = 0;
            Level0Length = 0;
        }

        internal const int HeaderSize = 64;

        static uint U32(byte[] b, int o)
        {
            return (uint) (b[o] | (b[o + 1] << 8) | (b[o + 2] << 16) | (b[o + 3] << 24));
        }

        static ushort U16(byte[] b, int o)
        {
            return (ushort) (b[o] | (b[o + 1] << 8));
        }

        /// Returns null when the file is not a CVTX container this build
        /// understands, rather than throwing: the caller's fallback is to decode
        /// the game's own .data, which is always a valid thing to do.
        public static CvtxImage TryLoad(string path)
        {
            byte[] header = new byte[HeaderSize];
            FileStream fs;
            try
            {
                fs = File.OpenRead(path);
            }
            catch (Exception)
            {
                // Missing or unreadable: the caller falls back to the game's own
                // .data decoder, which is exactly what a null return means. Opening
                // and catching replaces a separate File.Exists probe -- see the
                // caller -- and so halves the directory lookups per texture.
                return null;
            }
            using (fs)
            {
                if (ReadFully(fs, header, 0, HeaderSize) != HeaderSize)
                {
                    return null;
                }
                CvtxImage img = ParseHeader(header);
                if (img == null)
                {
                    return null;
                }
                uint dataSize = (uint) img.PayloadLength;
                {
                }

                img.PayloadLength = (int) dataSize;
                img.Level0Length  = LevelSize(img.Format, img.BlockBytes,
                                              img.Width, img.Height);
                try
                {
                    img.Payload = Marshal.AllocHGlobal((int) dataSize);
                }
                catch (OutOfMemoryException)
                {
                    // The C heap, not the managed one. Returning null lets the
                    // caller fall back to the game's own .data decoder, which is
                    // slower but may still fit; throwing here would take
                    // LoadContent down for one atlas.
                    img.Free();
                    return null;
                }
                if (!ReadInto(fs, img.Payload, (int) dataSize))
                {
                    img.Free();
                    return null;
                }
                return img;
            }
        }

        public static int ExpectedPayloadSize(CvtxImage img)
        {
            int total = 0;
            for (int level = 0; level < img.MipCount; level += 1)
            {
                int lw = img.Width >> level;  if (lw < 1) lw = 1;
                int lh = img.Height >> level; if (lh < 1) lh = 1;
                total += LevelSize(img.Format, img.BlockBytes, lw, lh);
            }
            return total;
        }

        public static int LevelSize(CvtxFormat format, int blockBytes, int w, int h)
        {
            if (format == CvtxFormat.Rgba8888)
            {
                return w * h * 4;
            }
            return ((w + 3) / 4) * ((h + 3) / 4) * blockBytes;
        }

        /// Stream a file into unmanaged memory through a small fixed staging
        /// buffer, so the peak managed allocation is the buffer rather than the
        /// whole image. 64 KiB is well under the large-object threshold and is
        /// reused for every chunk, so a 6 MiB atlas costs the heap nothing that
        /// survives the call.
        /// One staging buffer per thread, allocated once and reused forever.
        ///
        /// It was a local at first, and on hardware that allocation itself became
        /// the thing that threw: by the time the Portraits atlases load, the
        /// managed heap is tight enough that even 64 KiB fails, so a per-image
        /// buffer turned "the heap is nearly full" into "no texture can load".
        /// Per-thread rather than shared because Reload runs on whichever thread
        /// is loading content, and a shared buffer would corrupt images rather
        /// than merely be slow.
        [ThreadStatic]
        static byte[] stageBuffer;

        /// Validate a 64-byte header and return a partially filled image, or null.
        ///
        /// Shared by the standalone-file and archive paths so both apply exactly the
        /// same checks: an archive is no more trustworthy than a file, and a
        /// container that disagrees with itself would otherwise be uploaded at
        /// whatever length it happened to be -- which makes the GPU read past the
        /// end of the allocation.
        static CvtxImage ParseHeader(byte[] header)
        {
            if (header == null || header.Length < HeaderSize)
            {
                return null;
            }
            if (header[0] != (byte) 'C' || header[1] != (byte) 'V' ||
                header[2] != (byte) 'T' || header[3] != (byte) 'X')
            {
                return null;
            }
            if (U16(header, 4) != 1 || U16(header, 6) != HeaderSize)
            {
                return null;
            }

            CvtxImage img = new CvtxImage();
            img.Format       = (CvtxFormat) U32(header, 8);
            img.Flags        = U32(header, 12);
            img.Width        = (int) U32(header, 16);
            img.Height       = (int) U32(header, 20);
            img.StoredWidth  = (int) U32(header, 24);
            img.StoredHeight = (int) U32(header, 28);
            img.MipCount     = (int) U32(header, 32);
            uint dataOffset  = U32(header, 36);
            uint dataSize    = U32(header, 40);
            img.BlockBytes   = (int) U32(header, 48);

            if (img.Format != CvtxFormat.Rgba8888 &&
                img.Format != CvtxFormat.Ubc1 &&
                img.Format != CvtxFormat.Ubc3)
            {
                return null;
            }
            if (img.Width <= 0 || img.Height <= 0 || img.MipCount <= 0 ||
                dataOffset != HeaderSize || dataSize == 0)
            {
                return null;
            }
            if (dataSize != (uint) ExpectedPayloadSize(img))
            {
                return null;
            }
            img.PayloadLength = (int) dataSize;
            img.Level0Length  = LevelSize(img.Format, img.BlockBytes,
                                          img.Width, img.Height);
            return img;
        }

        /// Public face of ReadInto, so CvtxPak can stream from its own handle.
        internal static bool ReadIntoFrom(Stream s, IntPtr dst, int count)
        {
            return ReadInto(s, dst, count);
        }

        /// Parse a container whose bytes come from the archive rather than a file.
        ///
        /// Same validation as TryLoad -- the header must agree with itself and with
        /// the payload size -- because an archive is no more trustworthy than a
        /// file, and a short upload to the GPU reads past the allocation either way.
        public static CvtxImage TryLoadFromPak(string contentRelative)
        {
            byte[] header = new byte[HeaderSize];
            if (!CvtxPak.ReadHeader(contentRelative, header, HeaderSize))
            {
                return null;
            }
            CvtxImage img = ParseHeader(header);
            if (img == null)
            {
                return null;
            }
            int total = CvtxPak.Length(contentRelative);
            if (total != HeaderSize + img.PayloadLength)
            {
                return null;
            }
            try
            {
                img.Payload = Marshal.AllocHGlobal(img.PayloadLength);
            }
            catch (OutOfMemoryException)
            {
                img.Free();
                return null;
            }
            // The archive read starts at the entry, so skip the header by reading it
            // into the payload buffer's place -- simpler: read the whole entry and
            // offset. Read header+payload in one go into a buffer sized for both.
            int got = CvtxPak.ReadEntryPayload(contentRelative, img.Payload,
                                               img.PayloadLength, HeaderSize);
            if (got != img.PayloadLength)
            {
                img.Free();
                return null;
            }
            return img;
        }

        static bool ReadInto(Stream s, IntPtr dst, int count)
        {
            byte[] stage = stageBuffer;
            if (stage == null)
            {
                stage = new byte[64 * 1024];
                stageBuffer = stage;
            }
            int done = 0;
            while (done < count)
            {
                int want = count - done;
                if (want > stage.Length)
                {
                    want = stage.Length;
                }
                int n = s.Read(stage, 0, want);
                if (n <= 0)
                {
                    return false;
                }
                Marshal.Copy(stage, 0, (IntPtr) (dst.ToInt64() + done), n);
                done += n;
            }
            return true;
        }

        static int ReadFully(Stream s, byte[] buf, int offset, int count)
        {
            int got = 0;
            while (got < count)
            {
                int n = s.Read(buf, offset + got, count - got);
                if (n <= 0) break;
                got += n;
            }
            return got;
        }
    }
}
