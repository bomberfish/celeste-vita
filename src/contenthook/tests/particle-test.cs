using System;
using System.Reflection;
class ParticleTest
{
    static void Main(string[] args)
    {
        Assembly.LoadFrom(args[0]); Assembly game=Assembly.LoadFrom(args[1]);
        MethodInfo original=game.GetType("Monocle.ParticleSystem",true).GetMethod("Render",Type.EmptyTypes);
        CelesteVita.ParticleFast.Verify(original,CelesteVita.ParticleFast.Generate(original),16);
        Console.WriteLine("PASS: empty, inactive, mixed and full particle systems preserve vertices, texture order and particle state");
    }
}
