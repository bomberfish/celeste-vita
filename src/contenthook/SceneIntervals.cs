// Hazard timers need integer floors of small quotients. Use a managed numeric
// path in that range, preserving the supplied timer's arithmetic and boundaries.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class SceneIntervals
    {
        static MethodInfo original;
        static DynamicMethod replacement;
        static MethodInfo compiled;
        static Delegate root;
        static object scene;
        static FieldInfo time;
        static readonly List<object[]> cases = new List<object[]>();
        static readonly List<bool> expected = new List<bool>();

        public static double Floor(double value)
        {
            // Keep signed zero and unusual values on the original path.
            if (value != 0 && value >= int.MinValue && value < int.MaxValue)
            {
                int integer = (int) value;
                return value < integer ? (double) integer - 1 : integer;
            }
            return Math.Floor(value);
        }

        public static IntPtr[] Build()
        {
            try
            {
                Type type = Assembly.Load("Celeste").GetType("Monocle.Scene", true);
                original = type.GetMethod("OnInterval", new[] { typeof(float), typeof(float) });
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != "0c096be5a55ac580caeb7b4f8981119dce037b8870cfee3a9c6ab66651f752f0")
                        throw new NotSupportedException("Unrecognized scene timer");
                }
                MethodInfo floor = typeof(Math).GetMethod("Floor", new[] { typeof(double) });
                int matches = 0;
                replacement = RuntimeIL.Rewrite(original, delegate(MethodInfo call)
                {
                    if (call != floor)
                        return null;
                    matches++;
                    return typeof(SceneIntervals).GetMethod("Floor");
                });
                if (matches != 2)
                    throw new NotSupportedException("Unexpected interval floor count: " + matches);
                root = replacement.CreateDelegate(Expression.GetFuncType(type, typeof(float), typeof(float), typeof(bool)));
                scene = FormatterServices.GetUninitializedObject(type);
                GC.SuppressFinalize(scene);
                time = type.GetField("TimeActive");
                cases.Clear();
                expected.Clear();
                foreach (float at in new[] { -100f, -1f, 0f, 0.01666667f, 1f, 1.25f, 1234.5f })
                foreach (float interval in new[] { 0.05f, 0.25f, 1f })
                foreach (float offset in new[] { 0f, 0.123f, -0.25f })
                {
                    time.SetValue(scene, at);
                    cases.Add(new object[] { at, interval, offset });
                    expected.Add((bool) original.Invoke(scene, new object[] { interval, offset }));
                }
                // The compiled equivalent (src/fasthook/SceneFast.cs), when installed.
                Type fast = CompiledHooks.Type("CelesteVita.Fast.SceneFast");
                if (fast != null)
                {
                    compiled = fast.GetMethod("OnInterval");
                    Console.WriteLine("scene-intervals: compiled OnInterval");
                }
                return new[] { original.MethodHandle.Value,
                               compiled != null ? compiled.MethodHandle.Value : replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("scene-intervals: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            foreach (double value in new[] { -0.0, 0, -0.1, 0.9, -2147483648.5, 2147483647.5,
                                             double.NaN, double.PositiveInfinity, double.NegativeInfinity })
                if (BitConverter.DoubleToInt64Bits(Floor(value)) != BitConverter.DoubleToInt64Bits(Math.Floor(value)))
                    throw new InvalidOperationException("Interval floor changed");
            for (int i = 0; i < cases.Count; i++)
            {
                time.SetValue(scene, cases[i][0]);
                object[] args = { cases[i][1], cases[i][2] };
                bool actual = patched ? (bool) original.Invoke(scene, args)
                            : compiled != null ? (bool) compiled.Invoke(null, new[] { scene, args[0], args[1] })
                            : (bool) root.DynamicInvoke(scene, args[0], args[1]);
                if (actual != expected[i])
                    throw new InvalidOperationException("Interval boundary changed");
            }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
