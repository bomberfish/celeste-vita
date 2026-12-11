using System;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.Serialization;
using CelesteVita;

class ClutterWaveTest
{
    static int Bits(float value)
    {
        return BitConverter.ToInt32(BitConverter.GetBytes(value), 0);
    }

    static void Main(string[] args)
    {
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        Type type = game.GetType("Celeste.ClutterBlock");
        var all = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
        MethodInfo original = type.GetProperty("WaveTarget", all).GetGetMethod(true);
        Delegate candidate = ClutterWave.Generate(original).CreateDelegate(
            Expression.GetFuncType(type, typeof(float)));
        object block = FormatterServices.GetUninitializedObject(type);
        FieldInfo position = type.GetField("Position");
        FieldInfo timer = type.GetField("floatTimer", all);
        Type vector = position.FieldType;
        int checks = 0;
        var random = new Random(170926);

        // Sweep columns at shared times, then revisit them after cache collisions.
        for (int frame = 0; frame < 50; frame++)
        for (int repeat = 0; repeat < 3; repeat++)
        for (int column = -150; column < 150; column++)
        {
            float x = column * 16f + (float) random.NextDouble();
            position.SetValue(block, Activator.CreateInstance(vector, x, 0f));
            timer.SetValue(block, frame / 60f);
            float expected = (float) original.Invoke(block, null);
            float actual = (float) candidate.DynamicInvoke(block);
            if (Bits(expected) != Bits(actual))
                throw new Exception("Clutter wave changed at " + x + "/" + frame);
            checks++;
        }

        foreach (double angle in new[] { -0.0, 0.0, -1e12, 1e12,
            double.NaN, double.PositiveInfinity, double.NegativeInfinity })
        {
            if (BitConverter.DoubleToInt64Bits(ClutterWave.Sin(angle)) !=
                BitConverter.DoubleToInt64Bits(Math.Sin(angle)))
                throw new Exception("Special sine input changed");
            if (BitConverter.DoubleToInt64Bits(ClutterWave.ApproximateSin(angle)) !=
                BitConverter.DoubleToInt64Bits(Math.Sin(angle)))
                throw new Exception("Approximation fallback changed");
        }
        double worst = 0;
        for (int sample = 0; sample < 1000000; sample++)
        {
            double angle = (random.NextDouble() * 2 - 1) * 1000000;
            worst = Math.Max(worst, Math.Abs(ClutterWave.ApproximateSin(angle) - Math.Sin(angle)));
        }
        if (worst > 0.000000001)
            throw new Exception("Sine approximation exceeded its error bound: " + worst);
        Delegate approximate = ClutterWave.Generate(original, true).CreateDelegate(
            Expression.GetFuncType(type, typeof(float)));
        for (int sample = 0; sample < 10000; sample++)
        {
            position.SetValue(block, Activator.CreateInstance(vector, (float) random.Next(-100000, 100000), 0f));
            timer.SetValue(block, (float) random.NextDouble() * 500000);
            float expected = (float) original.Invoke(block, null);
            float actual = (float) approximate.DynamicInvoke(block);
            if (Math.Abs(actual - expected) > 0.000001f)
                throw new Exception("Approximate wave moved more than one millionth of a pixel");
        }
        Console.WriteLine("1000000 sine samples within " + worst +
            "; 10000 actual-game bobbing positions within 0.000001 pixels.");
        if (ClutterWave.Build().Length != 2)
            throw new Exception("Clutter wave setup failed");
        ClutterWave.VerifyReference();
        Console.WriteLine(checks + " actual-game clutter waves match bit for bit; special inputs passed.");
    }
}
