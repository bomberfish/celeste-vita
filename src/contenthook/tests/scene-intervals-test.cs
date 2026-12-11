using System;
using System.IO;
using System.Reflection;
using System.Runtime.Serialization;
using CelesteVita;

class SceneIntervalsTest
{
    static void Main(string[] args)
    {
        var random = new Random(1609);
        for (int i = 0; i < 100000; i++)
        {
            double value = i % 2 == 0 ? (random.NextDouble() - 0.5) * 5000000000 :
                BitConverter.Int64BitsToDouble(((long) random.Next() << 32) | (uint) random.Next());
            if (i % 3 == 0) value = -value;
            if (BitConverter.DoubleToInt64Bits(SceneIntervals.Floor(value)) !=
                BitConverter.DoubleToInt64Bits(Math.Floor(value)))
                throw new Exception("Floor changed at " + value);
        }
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        if (SceneIntervals.Build().Length != 2)
            throw new Exception("Actual timer did not rebuild");
        SceneIntervals.VerifyReference();
        Type type = game.GetType("Monocle.Scene");
        MethodInfo original = type.GetMethod("OnInterval", new[] { typeof(float), typeof(float) });
        var candidate = (Delegate) typeof(SceneIntervals).GetField("root",
            BindingFlags.Static | BindingFlags.NonPublic).GetValue(null);
        object scene = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(scene);
        FieldInfo time = type.GetField("TimeActive");
        PropertyInfo delta = game.GetType("Monocle.Engine").GetProperty("DeltaTime");
        float[] unusual = { 0f, -0f, float.NaN, float.PositiveInfinity, float.NegativeInfinity,
                            float.Epsilon, -float.Epsilon, float.MaxValue, float.MinValue };
        for (int i = 0; i < 20000; i++)
        {
            float at = i % 3 == 0 ? unusual[i % unusual.Length] : (float) (random.NextDouble() * 100000 - 10);
            float interval = i % 5 == 0 ? unusual[i % unusual.Length] : (float) (random.NextDouble() * 0.25);
            float offset = i % 7 == 0 ? unusual[i % unusual.Length] : (float) (random.NextDouble() - 0.5);
            time.SetValue(scene, at);
            delta.SetValue(null, i % 11 == 0 ? 0f : 1f / 60f, null);
            bool expected = (bool) original.Invoke(scene, new object[] { interval, offset });
            if ((bool) candidate.DynamicInvoke(scene, interval, offset) != expected)
                throw new Exception("Timer firing changed");
        }
        Console.WriteLine("100000 exact double floors and 20000 actual timer comparisons passed, " +
                          "including negative, nonfinite and boundary inputs");
    }
}
