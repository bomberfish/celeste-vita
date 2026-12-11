// One archive instead of 1065 file opens.
//
// MEASURED REASON THIS EXISTS. Texture loading is the port's largest startup cost
// and it is dominated by per-file overhead, not by bytes. On hardware, timing the
// phases separately gave, at 600 textures:
//
//     read+decode 17898ms      GPU upload 3571ms
//
// about 30 ms per file for files averaging 25 KiB. A directory lookup and open on
// the memory card is expensive, and the port paid it 868 times before the first
// frame -- GFX LOAD is 28 s of the 42 s to first frame.
//
// So the packager concatenates every container into Content/cvtx.pak with an index,
// and this reads slices out of one already-open handle. 868 opens become one open
// and 868 seeks.
//
// FALLBACK IS DELIBERATE. If the archive is absent, unreadable, or does not contain
// the asset, callers fall back to the individual .cvtx file, which is still staged.
// A missing optimisation should never be a missing texture, and an older archive
// paired with newer content must degrade rather than fail.
//
// Format (little-endian), written by stage_cvtx_pak in tools/package.py:
//     "CVPK", version u16 = 1, pad u16, count u32,
//     count x { pathLen u16, path utf8, offset u32, length u32 },
//     payloads, 4-byte aligned, in index order.

using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace CelesteVita
{
    public static class CvtxPak
    {
        struct Slice
        {
            public long Offset;
            public int Length;
        }

        static Dictionary<string, Slice> index;
        static FileStream stream;
        static bool tried;
        static readonly object gate = new object();

        /// True once an archive is open and indexed.
        public static bool Available
        {
            get
            {
                Open();
                return index != null && stream != null;
            }
        }

        public static int Count
        {
            get { Open(); return index == null ? 0 : index.Count; }
        }

        /// Open and index the archive once. Never throws.
        static void Open()
        {
            lock (gate)
            {
                if (tried)
                {
                    return;
                }
                tried = true;
                try
                {
                    string path = "ux0:data/Celeste/Content/cvtx.pak";
                    if (!File.Exists(path))
                    {
                        return;
                    }
                    FileStream f = File.OpenRead(path);
                    BinaryReader r = new BinaryReader(f, Encoding.UTF8);

                    if (r.ReadByte() != (byte) 'C' || r.ReadByte() != (byte) 'V' ||
                        r.ReadByte() != (byte) 'P' || r.ReadByte() != (byte) 'K')
                    {
                        f.Dispose();
                        return;
                    }
                    ushort version = r.ReadUInt16();
                    r.ReadUInt16();                       // pad
                    if (version != 1)
                    {
                        // A newer archive than this runtime understands: fall back
                        // rather than guess at its layout.
                        Console.WriteLine("[cvtx] cvtx.pak version " + version
                                          + " is newer than this build; ignoring it");
                        f.Dispose();
                        return;
                    }
                    uint count = r.ReadUInt32();
                    if (count == 0 || count > 100000)
                    {
                        f.Dispose();
                        return;
                    }

                    Dictionary<string, Slice> map =
                        new Dictionary<string, Slice>((int) count);
                    for (uint i = 0; i < count; i++)
                    {
                        int n = r.ReadUInt16();
                        byte[] raw = r.ReadBytes(n);
                        if (raw.Length != n)
                        {
                            f.Dispose();
                            return;                       // truncated index
                        }
                        Slice s;
                        s.Offset = r.ReadUInt32();
                        s.Length = (int) r.ReadUInt32();
                        map[Encoding.UTF8.GetString(raw)] = s;
                    }

                    index = map;
                    stream = f;
                    Console.WriteLine("[cvtx] cvtx.pak: " + map.Count
                                      + " container(s) indexed; texture loads will use"
                                      + " one file handle instead of one open each");
                }
                catch (Exception e)
                {
                    Console.WriteLine("[cvtx] cvtx.pak unusable (" + e.GetType().Name
                                      + "); falling back to individual files");
                    index = null;
                    if (stream != null)
                    {
                        try { stream.Dispose(); } catch (Exception) { }
                        stream = null;
                    }
                }
            }
        }

        /// Copy the container at `contentRelative` into unmanaged memory.
        ///
        /// Returns the byte count, or -1 when the archive does not have it -- in
        /// which case the caller reads the standalone file. `dst` must have room for
        /// the entry's full length, which Length(contentRelative) reports.
        public static int Read(string contentRelative, IntPtr dst, int dstLength)
        {
            Open();
            if (index == null || stream == null || dst == IntPtr.Zero)
            {
                return -1;
            }
            Slice s;
            if (!index.TryGetValue(contentRelative, out s))
            {
                return -1;
            }
            if (s.Length > dstLength)
            {
                return -1;
            }
            // One handle shared by whichever thread is loading content, so the seek
            // and the read have to be atomic with respect to each other. Celeste
            // loads textures from more than one thread.
            lock (gate)
            {
                try
                {
                    stream.Seek(s.Offset, SeekOrigin.Begin);
                    return CvtxImage.ReadIntoFrom(stream, dst, s.Length) ? s.Length : -1;
                }
                catch (Exception)
                {
                    return -1;
                }
            }
        }

        /// Copy an entry's bytes into unmanaged memory, skipping `skip` leading
        /// bytes (the container header, which the caller has already parsed).
        public static int ReadEntryPayload(string contentRelative, IntPtr dst,
                                           int count, int skip)
        {
            Open();
            if (index == null || stream == null || dst == IntPtr.Zero)
            {
                return -1;
            }
            Slice s;
            if (!index.TryGetValue(contentRelative, out s))
            {
                return -1;
            }
            if (skip + count > s.Length)
            {
                return -1;
            }
            lock (gate)
            {
                try
                {
                    stream.Seek(s.Offset + skip, SeekOrigin.Begin);
                    return CvtxImage.ReadIntoFrom(stream, dst, count) ? count : -1;
                }
                catch (Exception)
                {
                    return -1;
                }
            }
        }

        /// Byte length of an entry, or -1 if the archive does not have it.
        public static int Length(string contentRelative)
        {
            Open();
            if (index == null)
            {
                return -1;
            }
            Slice s;
            return index.TryGetValue(contentRelative, out s) ? s.Length : -1;
        }

        /// Read an entry's first `count` bytes into a managed buffer (the header).
        public static bool ReadHeader(string contentRelative, byte[] buf, int count)
        {
            Open();
            if (index == null || stream == null)
            {
                return false;
            }
            Slice s;
            if (!index.TryGetValue(contentRelative, out s) || s.Length < count)
            {
                return false;
            }
            lock (gate)
            {
                try
                {
                    stream.Seek(s.Offset, SeekOrigin.Begin);
                    int got = 0;
                    while (got < count)
                    {
                        int n = stream.Read(buf, got, count - got);
                        if (n <= 0) { return false; }
                        got += n;
                    }
                    return true;
                }
                catch (Exception)
                {
                    return false;
                }
            }
        }
    }
}
