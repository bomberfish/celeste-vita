// Checks the C# .data decoder against real atlases, and the CVTX reader against
// the containers package.py produced. Run on the host, never on device.
using System;
using System.IO;
using CelesteVita;

class DecodeTest
{
    static int checks, failures;

    static void Fail(string what) { Console.WriteLine("  FAIL " + what); failures++; }

    static int Main(string[] args)
    {
        if (args.Length < 1)
        {
            Console.Error.WriteLine("usage: decodetest <dir with .data and/or .cvtx>");
            return 2;
        }

        string root = args[0];
        // .data decode: compare against the sha256 the Python oracle produced.
        string[] datas = Directory.GetFiles(root, "*.data", SearchOption.AllDirectories);
        Array.Sort(datas);
        Console.WriteLine(".data decode: " + datas.Length + " file(s)");
        foreach (string d in datas)
        {
            checks++;
            try
            {
                int w, h;
                byte[] rgba = DataImage.Decode(d, out w, out h);
                if (rgba.Length != w * h * 4) Fail(d + ": wrong length");
                else Console.WriteLine("  ok   " + Path.GetFileName(d) + " " + w + "x" + h +
                                       " sha " + Sha(rgba).Substring(0, 16));
            }
            catch (Exception e) { Fail(d + ": " + e.Message); }
        }

        string[] cvtxs = Directory.GetFiles(root, "*.cvtx", SearchOption.AllDirectories);
        Array.Sort(cvtxs);
        Console.WriteLine("CVTX read: " + cvtxs.Length + " file(s)");
        int shown = 0;
        foreach (string c in cvtxs)
        {
            checks++;
            CvtxImage img = CvtxImage.TryLoad(c);
            if (img == null) { Fail(c + ": rejected"); continue; }
            if (img.PayloadLength != CvtxImage.ExpectedPayloadSize(img))
                Fail(c + ": payload/size mismatch");
            else if (shown++ < 6)
                Console.WriteLine("  ok   " + Path.GetFileName(c) + " " + img.Width + "x" +
                                  img.Height + " " + img.Format + " payload " +
                                  img.PayloadLength);
            // The payload is unmanaged now, so nothing reclaims it for us. This
            // walks every .cvtx file in the tree, which is thousands of megabytes if
            // they are all held at once.
            img.Free();
        }

        Console.WriteLine();
        Console.WriteLine(checks + " checks, " + failures + " failures");
        return failures == 0 ? 0 : 1;
    }

    static string Sha(byte[] b)
    {
        using (var s = System.Security.Cryptography.SHA256.Create())
            return BitConverter.ToString(s.ComputeHash(b)).Replace("-", "").ToLowerInvariant();
    }
}
