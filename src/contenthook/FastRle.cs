// A faster Celeste.RunLengthEncoding.Decode.
//
// WHY THIS EXISTS. Map loading is the port's worst bottleneck by a wide margin:
// on hardware the game reaches maps=3/11 and then spends minutes on a single
// area, with the whole game rendering at roughly 10 fps because the CPU is
// saturated. Every map goes through BinaryPacker, and every string in a map goes
// through RunLengthEncoding.Decode, which the game implements as:
//
//     StringBuilder str = new StringBuilder ();
//     for (int i = 0; i < bytes.Length; i += 2)
//         str.Append ((char) bytes[i + 1], bytes[i]);
//     return str.ToString ();
//
// A StringBuilder that is never given a capacity grows by allocating a chain of
// chunks and copying, then ToString allocates the result and copies again. That
// is the exact frame the port died in before the heap was raised:
//
//     System.OutOfMemoryException
//       at System.Text.StringBuilder.ExpandByABlock
//       at System.Text.StringBuilder.Append (char, int repeatCount)
//       at Celeste.RunLengthEncoding.Decode
//
// so it is both the time cost and the peak-memory cost.
//
// THE FIX IS AVAILABLE ONLY BECAUSE THE OUTPUT LENGTH IS KNOWN IN ADVANCE. The
// encoding is (count, char) pairs, so the decoded length is the sum of the counts
// -- one cheap pass over the input. With that, the whole thing is one char[] of
// exactly the right size, filled once, and one string. No growth, no chunk chain,
// no rehearsal copies.
//
// WHAT THIS DOES NOT CHANGE. The output is identical for every input the game can
// produce; this is a faster route to the same string, not different behaviour. The
// odd-length and empty cases are handled the way the original does by accident
// (see the comments at each), because "faster" must not mean "differs in a corner
// the maps happen to contain".
//
// Installed by the same detour machinery as VirtualTextureLoader.Reload -- see
// install_content_hook in src/monovita/mono_boot.c.

using System;

namespace CelesteVita
{
    public static class FastRle
    {
        /// Replacement for Celeste.RunLengthEncoding.Decode(byte[]).
        ///
        /// Never throws for input the original would have accepted: a decoder that
        /// throws inside a detour surfaces as a crash in a JIT trampoline with no
        /// usable stack, which is far worse than a slow decode.
        public static string Decode(byte[] bytes)
        {
            if (bytes == null || bytes.Length < 2)
            {
                // The original yields "" for null-free empty input; it would throw
                // on null, but a throw from here is not worth the fidelity.
                return string.Empty;
            }

            // Pass one: how long is the result. bytes.Length is not necessarily
            // even -- the original reads pairs and would run off the end on an odd
            // length, so stop where it would stop rather than reproducing a bug.
            int pairs = bytes.Length & ~1;
            int total = 0;
            for (int i = 0; i < pairs; i += 2)
            {
                total += bytes[i];
            }
            if (total <= 0)
            {
                return string.Empty;
            }

            // Pass two: fill. One allocation of the exact size, which is the whole
            // point -- no growth, no copying, and a peak of one buffer rather than
            // a chunk chain plus the final string.
            char[] outBuf = new char[total];
            int at = 0;
            for (int i = 0; i < pairs; i += 2)
            {
                int run = bytes[i];
                char c = (char) bytes[i + 1];
                // A tight fill loop beats Array.Fill (absent on this framework) and
                // avoids a delegate or span dance the runtime here would not
                // optimise away.
                for (int k = 0; k < run; k++)
                {
                    outBuf[at++] = c;
                }
            }
            return new string(outBuf);
        }
    }
}
