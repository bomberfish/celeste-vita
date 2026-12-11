// Does FastRle.Decode agree with the game's own RunLengthEncoding.Decode?
//
// The port replaces Celeste.RunLengthEncoding.Decode outright with a detour, and
// every string in every map goes through it. A wrong character here is a wrong
// tile, a wrong entity name or a wrong dialogue key somewhere in the game, and
// discovering that on a console over FTP is not a debugging loop worth having.
//
// The oracle is the game's implementation, transliterated exactly from the
// decompiled CIL (ref-celeste-wasm/RunLengthEncoding.cs):
//
//     StringBuilder str = new StringBuilder ();
//     for (int i = 0; i < bytes.Length; i += 2)
//         str.Append ((char) bytes[i + 1], bytes[i]);
//     return str.ToString ();
//
// That is deliberately kept as the slow, obvious version: the point is to compare
// against what the game does, not against a second clever implementation that
// could share a mistake with the first.
//
// Run by src/contenthook/tests/run-host-tests.sh.

using System;
using System.Text;

public static class RleTest
{
    static int checks;
    static int failures;

    static void Fail(string what)
    {
        failures++;
        Console.WriteLine("  FAIL " + what);
    }

    /// The game's implementation, verbatim in behaviour.
    static string Oracle(byte[] bytes)
    {
        StringBuilder str = new StringBuilder();
        for (int i = 0; i + 1 < bytes.Length; i += 2)
        {
            str.Append((char) bytes[i + 1], bytes[i]);
        }
        return str.ToString();
    }

    static void Compare(byte[] input, string label)
    {
        checks++;
        string want = Oracle(input);
        string got = CelesteVita.FastRle.Decode(input);
        if (got != want)
        {
            Fail(label + ": lengths " + got.Length + " vs " + want.Length);
        }
    }

    public static int Main(string[] args)
    {
        Console.WriteLine("FastRle vs the game's decoder");

        // Hand-picked shapes, including the ones a fast path gets wrong.
        Compare(new byte[0], "empty");
        Compare(new byte[] { 1, 65 }, "single run of one");
        Compare(new byte[] { 255, 66 }, "maximum run length");
        Compare(new byte[] { 0, 67 }, "zero-length run");
        Compare(new byte[] { 0, 67, 0, 68 }, "all zero-length runs");
        Compare(new byte[] { 3, 65, 0, 66, 2, 67 }, "zero run in the middle");
        Compare(new byte[] { 1, 0 }, "NUL character");
        Compare(new byte[] { 4, 255 }, "high byte becomes U+00FF");
        // Odd length: the game reads pairs and would run off the end, so both
        // implementations must stop at the last complete pair.
        Compare(new byte[] { 2, 65, 3 }, "odd length, trailing count");

        // Randomised, because the interesting bugs are in the interaction of run
        // lengths and buffer boundaries rather than in any single case.
        Random rng = new Random(20260912);
        for (int t = 0; t < 4000; t++)
        {
            int pairs = rng.Next(0, 64);
            byte[] b = new byte[pairs * 2 + (rng.Next(0, 8) == 0 ? 1 : 0)];
            for (int i = 0; i < b.Length; i++)
            {
                // Bias towards small and zero counts: those are where an
                // exact-size buffer is easiest to get wrong.
                b[i] = (i % 2 == 0) ? (byte) rng.Next(0, 6) : (byte) rng.Next(0, 256);
            }
            Compare(b, "random #" + t);
        }

        // One large input, to exercise the size computation rather than the loop.
        {
            byte[] big = new byte[8192];
            for (int i = 0; i < big.Length; i += 2)
            {
                big[i] = (byte) (200 + (i % 55));
                big[i + 1] = (byte) ('a' + (i % 26));
            }
            Compare(big, "large input");
        }

        Console.WriteLine();
        Console.WriteLine(checks + " checks, " + failures + " failures");
        return failures == 0 ? 0 : 1;
    }
}
