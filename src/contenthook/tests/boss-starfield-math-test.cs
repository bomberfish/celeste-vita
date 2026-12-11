using System;
using System.Diagnostics;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using CelesteVita;

class BossStarfieldMathTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Static | BindingFlags.Instance;
    static Assembly game, fna;
    static Type backdrop, particle, level;
    static FieldInfo particles;
    public static int Width = 320, Height = 180, BaseCalls = 0;
    public static float DeltaTime = 1f / 60f;

    static object Blank(Type type)
    {
        object value = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(value);
        return value;
    }

    static DynamicMethod Bounds()
    {
        Type rectangle = fna.GetType("Microsoft.Xna.Framework.Rectangle");
        var method = new DynamicMethod("BoundsFixture", rectangle, new[] { level });
        ILGenerator il = method.GetILGenerator();
        il.Emit(OpCodes.Ldc_I4_0);
        il.Emit(OpCodes.Ldc_I4_0);
        il.Emit(OpCodes.Ldsfld, typeof(BossStarfieldMathTest).GetField("Width"));
        il.Emit(OpCodes.Ldsfld, typeof(BossStarfieldMathTest).GetField("Height"));
        il.Emit(OpCodes.Newobj, rectangle.GetConstructor(new[] { typeof(int), typeof(int), typeof(int), typeof(int) }));
        il.Emit(OpCodes.Ret);
        return method;
    }

    static DynamicMethod BaseUpdate()
    {
        var method = new DynamicMethod("BaseUpdateFixture", typeof(void),
            new[] { backdrop.BaseType, game.GetType("Monocle.Scene") });
        ILGenerator il = method.GetILGenerator();
        FieldInfo calls = typeof(BossStarfieldMathTest).GetField("BaseCalls");
        il.Emit(OpCodes.Ldsfld, calls);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Add);
        il.Emit(OpCodes.Stsfld, calls);
        il.Emit(OpCodes.Ret);
        return method;
    }

    public static float Step() { return DeltaTime; }

    static Action<object, object> Wrap(DynamicMethod method)
    {
        Type scene = game.GetType("Monocle.Scene");
        Delegate body = method.CreateDelegate(Expression.GetActionType(backdrop, scene));
        var value = Expression.Parameter(typeof(object), "backdrop");
        var where = Expression.Parameter(typeof(object), "scene");
        return Expression.Lambda<Action<object, object>>(Expression.Invoke(Expression.Constant(body),
            Expression.Convert(value, backdrop), Expression.Convert(where, scene)), value, where).Compile();
    }

    static object Fixture(int seed)
    {
        object result = Blank(backdrop);
        var random = new Random(seed);
        Array data = Array.CreateInstance(particle, 200);
        Type vector = fna.GetType("Microsoft.Xna.Framework.Vector2");
        for (int i = 0; i < data.Length; i++)
        {
            object star = Activator.CreateInstance(particle);
            particle.GetField("Position").SetValue(star,
                Activator.CreateInstance(vector, (float) random.NextDouble() * 384f, (float) random.NextDouble() * 244f));
            float angle = (float) (random.NextDouble() * Math.PI * 2);
            particle.GetField("Direction").SetValue(star,
                Activator.CreateInstance(vector, (float) Math.Cos(angle), (float) Math.Sin(angle)));
            particle.GetField("Speed").SetValue(star, 500f + (float) random.NextDouble() * 700f);
            particle.GetField("DirectionApproach").SetValue(star, 0.25f + (float) random.NextDouble() * 3.75f);
            data.SetValue(star, i);
        }
        particles.SetValue(result, data);
        backdrop.GetField("Visible").SetValue(result, true);
        backdrop.GetField("Alpha").SetValue(result, 1f);
        return result;
    }

    static byte[] Bytes(object value)
    {
        Array data = (Array) particles.GetValue(value);
        byte[] bytes = new byte[data.Length * Marshal.SizeOf(particle)];
        GCHandle handle = GCHandle.Alloc(data, GCHandleType.Pinned);
        try { Marshal.Copy(handle.AddrOfPinnedObject(), bytes, 0, bytes.Length); }
        finally { handle.Free(); }
        return bytes;
    }

    static void Equal(object expected, object actual)
    {
        byte[] a = Bytes(expected), b = Bytes(actual);
        for (int i = 0; i < a.Length; i++)
            if (a[i] != b[i])
                throw new Exception("Particle state changed at byte " + i);
    }

    static double Measure(Action<object, object> update, object stars, object scene)
    {
        var watch = Stopwatch.StartNew();
        for (int i = 0; i < 5000; i++)
            update(stars, scene);
        return watch.Elapsed.TotalMilliseconds;
    }

    static void Main(string[] args)
    {
        fna = Assembly.LoadFrom(Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        backdrop = game.GetType("Celeste.FinalBossStarfield");
        particle = backdrop.GetNestedType("Particle", All);
        particles = backdrop.GetField("particles", All);
        level = game.GetType("Celeste.Level");
        if (BossStarfieldMath.Build().Length != 2)
            throw new Exception("Starfield wrapper did not build");
        BossStarfieldMath.VerifyReference();
        MethodInfo original = backdrop.GetMethod("Update");
        DynamicMethod bounds = Bounds(), baseUpdate = BaseUpdate();
        Func<MethodInfo, MethodInfo> fixture = call => call.Name == "get_Bounds" ? bounds :
            call.Name == "get_DeltaTime" ? typeof(BossStarfieldMathTest).GetMethod("Step") :
            call.DeclaringType == backdrop.BaseType && call.Name == "Update" ? baseUpdate : null;
        Action<object, object> baseline = Wrap(RuntimeIL.Rewrite(original, fixture));
        Action<object, object> candidate = Wrap(BossStarfieldMath.Generate(original, fixture));
        object expected = Fixture(73), actual = Fixture(73), scene = Blank(level);
        for (int frame = 0; frame < 2400; frame++)
        {
            Width = frame % 300 < 150 ? 640 : 320;
            Height = frame % 300 < 150 ? 180 : 832;
            DeltaTime = frame % 101 == 0 ? -1f / 60f : frame % 13 == 0 ? 0 :
                frame % 19 == 0 ? 1f / 30f : 1f / 60f;
            bool visible = frame % 17 != 0;
            float alpha = frame % 23 == 0 ? 0 : 1;
            backdrop.GetField("Visible").SetValue(expected, visible);
            backdrop.GetField("Visible").SetValue(actual, visible);
            backdrop.GetField("Alpha").SetValue(expected, alpha);
            backdrop.GetField("Alpha").SetValue(actual, alpha);
            baseline(expected, scene);
            candidate(actual, scene);
            Equal(expected, actual);
        }
        if (BaseCalls != 4800)
            throw new Exception("Base visibility update was skipped");
        Console.WriteLine("PASS: 2400 exact particle-state comparisons, turns, hide/show, zero alpha and negative/zero steps");
        Width = 640;
        Height = 180;
        DeltaTime = 1f / 60f;
        for (int i = 0; i < 1000; i++)
        {
            baseline(expected, scene);
            candidate(actual, scene);
        }
        for (int round = 0; round < 3; round++)
            Console.WriteLine("Host update only: original {0:F1} ms, settled-heading {1:F1} ms",
                Measure(baseline, expected, scene), Measure(candidate, actual, scene));
    }
}
