using System;
using System.Reflection;

class SpriteDrawTest
{
    static void Main(string[] args)
    {
        Assembly fna = Assembly.LoadFrom(args[0]);
        foreach (MethodInfo method in CelesteVita.SpriteFastPath.FindMethods(fna))
        {
            foreach (bool queue in new[] {false, true})
            foreach (bool cardinalAngles in new[] {false, true})
                CelesteVita.SpriteFastPath.Verify(method,
                    CelesteVita.SpriteFastPath.Generate(method, queue, cardinalAngles), 4096);
            foreach (bool queue in new[] { false, true })
                CelesteVita.SpriteFastPath.Verify(method,
                    CelesteVita.SpriteFastPath.Generate(method, queue, true), 4096,
                    CelesteVita.SpriteFastPath.Generate(method, queue), true);
        }
        Console.WriteLine("PASS: 32768 FNA reference cases and 16384 bit-exact cached/uncached cases, including adjacent and nonfinite rotations");
    }
}
