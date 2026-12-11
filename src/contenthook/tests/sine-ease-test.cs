using System;
using System.IO;
using System.Reflection;
using CelesteVita;

class SineEaseTest
{
    static void Main(string[] args)
    {
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        FieldInfo field = game.GetType("Monocle.Ease").GetField("SineInOut");
        var original = (Delegate) field.GetValue(null);
        if (!SineEase.Install())
            throw new Exception("Actual game easing delegate did not install");
        var candidate = (Delegate) field.GetValue(null);
        var random = new Random(507);
        int checks = 0;
        for (int i = 0; i < 20000; i++)
        {
            float input = i % 3 == 0 ? (float) random.NextDouble() :
                BitConverter.ToSingle(BitConverter.GetBytes(random.Next() | (i % 2 == 0 ? int.MinValue : 0)), 0);
            float expected = (float) original.DynamicInvoke(input);
            float actual = (float) candidate.DynamicInvoke(input);
            if (BitConverter.ToInt32(BitConverter.GetBytes(expected), 0) !=
                BitConverter.ToInt32(BitConverter.GetBytes(actual), 0))
                throw new Exception("Easing result changed at " + input);
            checks++;
        }
        Console.WriteLine(checks + " exact float comparisons passed, including nonfinite and out-of-range inputs");
    }
}
