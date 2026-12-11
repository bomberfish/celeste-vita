using System;
using System.Reflection;

class FlagTest
{
    static void Main(string[] args)
    {
        Assembly.LoadFrom(args[0]);
        Assembly game = Assembly.LoadFrom(args[1]);
        MethodInfo source = game.GetType("Celeste.CliffsideWindFlag", true)
            .GetMethod("Update", Type.EmptyTypes);
        CelesteVita.FlagFast.Verify(source, CelesteVita.FlagFast.Generate(source), 32);
        Console.WriteLine("PASS: exact flag offsets, sine, sign and component updates across wind changes");
    }
}
