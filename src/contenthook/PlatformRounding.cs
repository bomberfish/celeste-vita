// Pixel movement uses round-to-even. Avoid native math calls for small values;
// the original movement, lift speed and virtual collision callbacks stay intact.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class PlatformRounding
    {
        public static double Round(double value)
        {
            if (value >= int.MinValue + 1.0 && value <= int.MaxValue - 1.0)
            {
                int integer = (int) value;
                double fraction = value - integer;
                if (fraction > 0.5 || (fraction == 0.5 && (integer & 1) != 0))
                    return integer + 1.0;
                if (fraction < -0.5 || (fraction == -0.5 && (integer & 1) != 0))
                    return integer - 1.0;
                // Math.Round retains the sign of a result rounded to zero.
                return integer == 0 ? value * 0.0 : integer;
            }
            return Math.Round(value);
        }

        public static string SourceHash(Assembly game)
        {
            var bytes = new List<byte>();
            Type platform = game.GetType("Celeste.Platform", true);
            foreach (string name in new[] { "MoveH", "MoveV" })
            {
                byte[] body = platform.GetMethod(name, new[] { typeof(float) })
                    .GetMethodBody().GetILAsByteArray();
                bytes.AddRange(BitConverter.GetBytes(body.Length));
                bytes.AddRange(body);
            }
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(bytes.ToArray())).Replace("-", "").ToLowerInvariant();
        }

        public static DynamicMethod Generate(MethodInfo source)
        {
            MethodInfo round = typeof(Math).GetMethod("Round", new[] { typeof(double) });
            int matches = 0;
            DynamicMethod result = RuntimeIL.Rewrite(source, delegate(MethodInfo call)
            {
                if (call != round)
                    return null;
                matches++;
                return typeof(PlatformRounding).GetMethod("Round");
            });
            if (matches != 1)
                throw new NotSupportedException("Unexpected platform round count: " + matches);
            return result;
        }

        internal sealed class Entry
        {
            readonly string name;
            MethodInfo original;
            DynamicMethod replacement;
            MethodInfo compiled;
            Delegate root;
            Type concrete;
            FieldInfo remainder, speed;
            readonly float[] amounts = { -0.25f, 0f, 0.25f };
            readonly List<object[]> expected = new List<object[]>();

            internal Entry(string name) { this.name = name; }

            internal IntPtr[] Build()
            {
                try
                {
                    Assembly game = Assembly.Load("Celeste");
                    if (SourceHash(game) != "136a8fa987662a69012789d5bf78b7d9130e315784a452ac182eb837a3decd10")
                        throw new NotSupportedException("Unrecognized platform movement");
                    Type platform = game.GetType("Celeste.Platform", true);
                    original = platform.GetMethod(name, new[] { typeof(float) });
                    replacement = Generate(original);
                    root = replacement.CreateDelegate(Expression.GetActionType(platform, typeof(float)));
                    // The compiled equivalent (src/fasthook/PlatformFast.cs), when installed;
                    // SourceHash above has checked both game bodies.
                    Type fast = CompiledHooks.Type("CelesteVita.Fast.PlatformFast");
                    if (fast != null)
                    {
                        compiled = fast.GetMethod(name);
                        Console.WriteLine("platform-round: compiled " + name);
                    }
                    concrete = game.GetType("Celeste.FloatySpaceBlock", true);
                    remainder = platform.GetField("movementCounter", BindingFlags.Instance | BindingFlags.NonPublic);
                    speed = platform.GetField("LiftSpeed");
                    expected.Clear();
                    foreach (float amount in amounts)
                    {
                        object instance = FormatterServices.GetUninitializedObject(concrete);
                        GC.SuppressFinalize(instance);
                        original.Invoke(instance, new object[] { amount });
                        expected.Add(new[] { remainder.GetValue(instance), speed.GetValue(instance) });
                    }
                    return new[] { original.MethodHandle.Value,
                                   compiled != null ? compiled.MethodHandle.Value : replacement.MethodHandle.Value };
                }
                catch (Exception error)
                {
                    Console.WriteLine("platform-round: setup failed; original retained: " + error);
                    return new IntPtr[0];
                }
            }

            internal void Verify(bool patched)
            {
                foreach (double value in new[] { -0.0, 0.0, -0.1, 0.1, -0.5, 0.5, -1.5, 1.5,
                                                 -2.5, 2.5, -2147483648.5, 2147483647.5,
                                                 double.NaN, double.PositiveInfinity, double.NegativeInfinity })
                    if (BitConverter.DoubleToInt64Bits(Round(value)) !=
                        BitConverter.DoubleToInt64Bits(Math.Round(value)))
                        throw new InvalidOperationException("Pixel rounding changed");

                for (int i = 0; i < amounts.Length; i++)
                {
                    // Subpixel checks exercise movement state without requiring a scene.
                    object actual = FormatterServices.GetUninitializedObject(concrete);
                    GC.SuppressFinalize(actual);
                    if (patched) original.Invoke(actual, new object[] { amounts[i] });
                    else if (compiled != null) compiled.Invoke(null, new object[] { actual, amounts[i] });
                    else root.DynamicInvoke(actual, amounts[i]);
                    if (!Equals(remainder.GetValue(actual), expected[i][0]) ||
                        !Equals(speed.GetValue(actual), expected[i][1]))
                        throw new InvalidOperationException("Platform movement state changed");
                }
                GC.KeepAlive(root);
            }
        }
    }

    public static class PlatformRoundH
    {
        static readonly PlatformRounding.Entry entry = new PlatformRounding.Entry("MoveH");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }

    public static class PlatformRoundV
    {
        static readonly PlatformRounding.Entry entry = new PlatformRounding.Entry("MoveV");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }
}
