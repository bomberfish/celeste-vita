// Randomized comparison of the compiled Scene.OnInterval with the game's.
using System;
using System.Reflection;
using System.Runtime.Serialization;

class CheckInterval
{
    static int Main()
    {
        Assembly game = Assembly.Load("Celeste");
        Type scene = game.GetType("Monocle.Scene", true), engine = game.GetType("Monocle.Engine", true);
        MethodInfo original = scene.GetMethod("OnInterval", new[] { typeof(float), typeof(float) });
        MethodInfo fast = Assembly.Load("CelesteVitaFast").GetType("CelesteVita.Fast.SceneFast", true).GetMethod("OnInterval");
        MethodInfo setDelta = engine.GetProperty("DeltaTime").GetSetMethod(true);
        object s = FormatterServices.GetUninitializedObject(scene);
        FieldInfo time = scene.GetField("TimeActive");
        var rng = new Random(5);
        float[] intervals = { 0.05f, 0.08f, 0.1f, 0.25f, 0.5f, 1f, 2f, 0.016666668f };
        int n = 400000, hits = 0;
        for (int i = 0; i < n; i++)
        {
            float interval = intervals[rng.Next(intervals.Length)];
            float t = rng.Next(5) == 0 ? interval * rng.Next(0, 4000) : (float) (rng.NextDouble() * 600);   // exact multiples too
            float offset = rng.Next(3) == 0 ? 0f : (float) rng.NextDouble();
            setDelta.Invoke(null, new object[] { rng.Next(10) == 0 ? 0f : 1f / 60f });
            time.SetValue(s, t);
            bool want = (bool) original.Invoke(s, new object[] { interval, offset });
            bool got = (bool) fast.Invoke(null, new object[] { s, interval, offset });
            if (want != got) { Console.WriteLine("interval mismatch at " + t + " / " + interval + " offset " + offset); return 1; }
            if (want) hits++;
        }
        Console.WriteLine(n + " interval queries match (" + hits + " true)");
        return 0;
    }
}
