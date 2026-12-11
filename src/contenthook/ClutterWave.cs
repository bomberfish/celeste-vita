// Optional helpers for clutter's decorative bobbing: an exact input cache and
// a bounded sine approximation. Animation timing and collision stay unchanged.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class ClutterWave
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        struct Sample
        {
            public double Angle;
            public double Value;
        }

        // Each game thread owns its cache, so no lock enters the update loop.
        [ThreadStatic] static Sample[] samples;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static object fixture;
        static FieldInfo timer;
        static bool approximate;

        public static double ApproximateSin(double angle)
        {
            if (angle == 0 || !(angle > -1000000 && angle < 1000000))
                return Math.Sin(angle);

            // Reduce to [-pi/2, pi/2], where this degree-13 polynomial has
            // less than 7e-10 absolute error. This only drives decoration.
            const double period = 2 * Math.PI;
            int turns = (int) (angle / period + (angle < 0 ? -0.5 : 0.5));
            double x = angle - turns * period;
            if (x > Math.PI / 2)
                x = Math.PI - x;
            else if (x < -Math.PI / 2)
                x = -Math.PI - x;
            double square = x * x;
            return x + x * square * (-1.0 / 6 + square * (1.0 / 120 +
                square * (-1.0 / 5040 + square * (1.0 / 362880 +
                square * (-1.0 / 39916800 + square / 6227020800)))));
        }

        public static double Sin(double angle)
        {
            // Preserve signed zero and unusual inputs on the library path.
            if (angle == 0 || !(angle > -1000000 && angle < 1000000))
                return Math.Sin(angle);
            if (samples == null)
                samples = new Sample[256];

            // Adjacent columns differ by 1/4 radian. Collisions are harmless:
            // the full input must match before a cached value can be reused.
            int index = (int) (angle * 4) & (samples.Length - 1);
            if (samples[index].Angle == angle)
                return samples[index].Value;
            double value = Math.Sin(angle);
            samples[index].Angle = angle;
            samples[index].Value = value;
            return value;
        }

        public static DynamicMethod Generate(MethodInfo source, bool approximateSine = false)
        {
            using (var sha = SHA256.Create())
            {
                string hash = BitConverter.ToString(sha.ComputeHash(
                    source.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant();
                if (source.DeclaringType.FullName != "Celeste.ClutterBlock" ||
                    source.Name != "get_WaveTarget" ||
                    hash != "2b409fa0d48b48766d5608dc834758720a41d97117f8b41e143d9be3f4690813")
                    throw new NotSupportedException("Unrecognized clutter wave");
            }
            MethodInfo sine = typeof(Math).GetMethod("Sin", new[] { typeof(double) });
            int matches = 0;
            DynamicMethod result = RuntimeIL.Rewrite(source, delegate(MethodInfo call)
            {
                if (call != sine)
                    return null;
                matches++;
                return typeof(ClutterWave).GetMethod(approximateSine ? "ApproximateSin" : "Sin");
            });
            if (matches != 1)
                throw new NotSupportedException("Unexpected clutter sine count");
            return result;
        }

        public static IntPtr[] Build()
        {
            try
            {
                Type type = Assembly.Load("Celeste").GetType("Celeste.ClutterBlock", true);
                original = type.GetProperty("WaveTarget", All).GetGetMethod(true);
                approximate = System.IO.File.Exists("ux0:data/Celeste/clutter-math.txt");
                replacement = Generate(original, approximate);
                root = replacement.CreateDelegate(Expression.GetFuncType(type, typeof(float)));
                fixture = FormatterServices.GetUninitializedObject(type);
                timer = type.GetField("floatTimer", All);
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("clutter-wave: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            // At X=0 the supplied expression has this simple reference value.
            foreach (float time in new[] { -499999f, -100f, 0f, 1f, 1.25f, 100f,
                                          10000f, 499999f, 1f })
            {
                timer.SetValue(fixture, time);
                float expected = (0f - ((float) Math.Sin(time * 2f) + 1f)) / 2f - 1f;
                float actual = patched ? (float) original.Invoke(fixture, null)
                                       : (float) root.DynamicInvoke(fixture);
                if (approximate ? Math.Abs(actual - expected) > 0.000001f : actual != expected)
                    throw new InvalidOperationException("Clutter wave changed");
            }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
