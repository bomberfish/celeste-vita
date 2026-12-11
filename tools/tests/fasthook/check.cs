// Desktop check of the compiled SpriteBatch.Draw replacements against FNA's own
// Draw (publicized copy, so desktop Mono's access checks pass) using the same
// reference cases the device runs. Usage: run.sh
using System;
using System.Reflection;
using CelesteVita;

class Check
{
    static int Main()
    {
        Assembly fna = Assembly.Load("FNA");
        Type compiled = Assembly.Load("CelesteVitaFast").GetType("CelesteVita.Fast.SpriteBatchFast", true);
        foreach (MethodInfo original in SpriteFastPath.FindMethods(fna))
        {
            bool scalar = original.GetParameters()[6].ParameterType == typeof(float);
            MethodInfo replacement = compiled.GetMethod(scalar ? "DrawScalar" : "DrawVector");
            SpriteFastPath.Verify(original, replacement, 4096);
            SpriteFastPath.Verify(original, replacement, 4096, SpriteFastPath.Generate(original, true), true);
            Console.WriteLine((scalar ? "scalar" : "vector") + ": 8192 cases match");
        }
        return 0;
    }
}
