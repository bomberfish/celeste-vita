// On-device JIT cost probe. Run only when microbench.txt exists; it reports the
// per-operation cost of constructs Celeste's update/render code uses constantly,
// so runtime-level fixes can be ranked by measurement instead of by guess.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Text;

namespace CelesteVita
{
    public static class Microbench
    {
        struct V2
        {
            public float X, Y;
            public V2(float x, float y) { X = x; Y = y; }
            public static V2 operator +(V2 a, V2 b) { return new V2(a.X + b.X, a.Y + b.Y); }
            public static V2 operator *(V2 a, float s) { return new V2(a.X * s, a.Y * s); }
        }

        class Base { public float Value; public virtual float Get() { return Value; } }
        sealed class Derived : Base { public override float Get() { return Value + 1f; } }
        interface IGet { float Get(); }
        sealed class Impl : IGet { public float Value; public float Get() { return Value; } }
        static class Holder<T> { public static int Count; }

        static float sink;
        static double dsink;
        const int N = 1000000;

        static double Ns(Stopwatch sw, int n) { return sw.Elapsed.TotalMilliseconds * 1e6 / n; }

        public static string Run()
        {
            var sb = new StringBuilder();
            // Warm up every method once so JIT time is excluded.
            sink = Kernels();
            for (int pass = 0; pass < 2; pass++)
            {
                sb.Length = 0;
                Measure(sb);
            }
            return sb.ToString();
        }

        static void Measure(StringBuilder sb)
        {
            var sw = new Stopwatch();
            double d = 0.5; float f = 0.5f; int acc = 0;

            sw.Restart(); for (int i = 0; i < N; i++) { f += 0.25f; } sw.Stop(); sink = f;
            sb.AppendFormat("empty-float-loop {0:F1}ns; ", Ns(sw, N));

            sw.Restart(); for (int i = 0; i < N; i++) { d = Math.Floor(d + 0.7); } sw.Stop(); dsink = d;
            sb.AppendFormat("Math.Floor {0:F1}ns; ", Ns(sw, N));

            d = 2.0;
            sw.Restart(); for (int i = 0; i < N; i++) { d = Math.Sqrt(d + 3.0); } sw.Stop(); dsink = d;
            sb.AppendFormat("Math.Sqrt {0:F1}ns; ", Ns(sw, N));

            f = -1f;
            sw.Restart(); for (int i = 0; i < N; i++) { f = -Math.Abs(f) - 0.5f; } sw.Stop(); sink = f;
            sb.AppendFormat("Math.Abs(float) {0:F1}ns; ", Ns(sw, N));

            f = 1f;
            sw.Restart(); for (int i = 0; i < N; i++) { f = Math.Min(f, 2f) + 0.001f; } sw.Stop(); sink = f;
            sb.AppendFormat("Math.Min(float) {0:F1}ns; ", Ns(sw, N));

            f = 1f;
            sw.Restart(); for (int i = 0; i < N; i++) { acc += Math.Sign(f); f = -f; } sw.Stop();
            sb.AppendFormat("Math.Sign(float) {0:F1}ns; ", Ns(sw, N));

            d = 0.3;
            sw.Restart(); for (int i = 0; i < N; i++) { d = Math.Round(d + 0.7); } sw.Stop(); dsink = d;
            sb.AppendFormat("Math.Round {0:F1}ns; ", Ns(sw, N));

            d = 0.3;
            sw.Restart(); for (int i = 0; i < N; i++) { d = Math.Sin(d) + 0.1; } sw.Stop(); dsink = d;
            sb.AppendFormat("Math.Sin {0:F1}ns; ", Ns(sw, N));

            d = 0.3;
            sw.Restart(); for (int i = 0; i < N; i++) { d = Math.Atan2(d, 1.5); } sw.Stop(); dsink = d;
            sb.AppendFormat("Math.Atan2 {0:F1}ns; ", Ns(sw, N));

            f = 0.3f;
            sw.Restart(); for (int i = 0; i < N; i++) { acc += (int) f; f += 1.1f; } sw.Stop();
            sb.AppendFormat("conv.i4.r4 {0:F1}ns; ", Ns(sw, N));

            var v = new V2(1, 2); var w = new V2(0.5f, 0.25f);
            sw.Restart(); for (int i = 0; i < N; i++) { v = v + w * 0.5f; } sw.Stop(); sink = v.X + v.Y;
            sb.AppendFormat("V2 a+b*s {0:F1}ns; ", Ns(sw, N));

            Base b = new Derived();
            sw.Restart(); for (int i = 0; i < N; i++) { f += b.Get(); } sw.Stop(); sink = f;
            sb.AppendFormat("virtual call {0:F1}ns; ", Ns(sw, N));

            IGet ig = new Impl();
            sw.Restart(); for (int i = 0; i < N; i++) { f += ig.Get(); } sw.Stop(); sink = f;
            sb.AppendFormat("interface call {0:F1}ns; ", Ns(sw, N));

            Func<float> del = b.Get;
            sw.Restart(); for (int i = 0; i < N; i++) { f += del(); } sw.Stop(); sink = f;
            sb.AppendFormat("delegate call {0:F1}ns; ", Ns(sw, N));

            var list = new List<Base>();
            for (int i = 0; i < 1000; i++) list.Add(i % 2 == 0 ? new Base() : new Derived());
            int reps = N / 1000;
            sw.Restart();
            for (int r = 0; r < reps; r++) foreach (Base e in list) f += e.Value;
            sw.Stop(); sink = f;
            sb.AppendFormat("List<T> foreach/elem {0:F1}ns; ", Ns(sw, N));

            sw.Restart();
            for (int r = 0; r < reps; r++) for (int i = 0; i < list.Count; i++) f += list[i].Value;
            sw.Stop(); sink = f;
            sb.AppendFormat("List<T> index/elem {0:F1}ns; ", Ns(sw, N));

            Base[] arr = list.ToArray();
            sw.Restart();
            for (int r = 0; r < reps; r++) for (int i = 0; i < arr.Length; i++) f += arr[i].Value;
            sw.Stop(); sink = f;
            sb.AppendFormat("array/elem {0:F1}ns; ", Ns(sw, N));

            object o = new Derived();
            sw.Restart(); for (int i = 0; i < N; i++) { if (o is Derived) acc++; } sw.Stop();
            sb.AppendFormat("isinst sealed {0:F1}ns; ", Ns(sw, N));
            sw.Restart(); for (int i = 0; i < N; i++) { if (o is Base) acc++; } sw.Stop();
            sb.AppendFormat("isinst base {0:F1}ns; ", Ns(sw, N));

            sw.Restart(); for (int i = 0; i < N; i++) { Holder<Base>.Count++; } sw.Stop();
            sb.AppendFormat("generic static {0:F1}ns; ", Ns(sw, N));

            sw.Restart(); for (int i = 0; i < N / 10; i++) { var x = new Base(); x.Value = i; f += x.Value; } sw.Stop(); sink = f;
            sb.AppendFormat("alloc small {0:F1}ns; ", Ns(sw, N / 10));

            sw.Restart(); for (int i = 0; i < N; i++) { acc += Call(i); } sw.Stop();
            sb.AppendFormat("static call {0:F1}ns; ", Ns(sw, N));

            var dict = new Dictionary<int, Base>();
            for (int i = 0; i < 64; i++) dict[i] = list[i];
            sw.Restart(); for (int i = 0; i < N / 10; i++) { f += dict[i & 63].Value; } sw.Stop(); sink = f;
            sb.AppendFormat("Dictionary<int> get {0:F1}ns; ", Ns(sw, N / 10));

            var tdict = new Dictionary<Type, int>();
            tdict[typeof(Base)] = 1; tdict[typeof(Derived)] = 2;
            sw.Restart(); for (int i = 0; i < N / 10; i++) { acc += tdict[o.GetType()]; } sw.Stop();
            sb.AppendFormat("Dictionary<Type> GetType get {0:F1}ns; ", Ns(sw, N / 10));

            sb.AppendFormat("acc={0}", acc & 1);
        }

        [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
        static int Call(int x) { return x & 1; }

        // Small kernels for jitdump.txt; also exercised once by Run so they are compiled.
        public static float KFloat(int n) { float f = 0; for (int i = 0; i < n; i++) f += 0.25f; return f; }
        public static float KV2(int n)
        {
            var v = new V2(1, 2); var w = new V2(0.5f, 0.25f);
            for (int i = 0; i < n; i++) v = v + w * 0.5f;
            return v.X + v.Y;
        }
        static float KList(List<Base> list) { float f = 0; foreach (Base e in list) f += e.Value; return f; }
        static float KVirt(Base b, int n) { float f = 0; for (int i = 0; i < n; i++) f += b.Get(); return f; }
        static float KField(Base b, int n) { for (int i = 0; i < n; i++) b.Value += 1f; return b.Value; }
        public static float Kernels()
        {
            var l = new List<Base> { new Base(), new Derived() };
            return KFloat(10) + KV2(10) + KList(l) + KVirt(l[1], 10) + KField(l[0], 10);
        }
    }
}
