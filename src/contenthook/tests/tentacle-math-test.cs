using System;
using System.IO;
using System.Reflection;
using CelesteVita;

class TentacleMathTest
{
    static void Main(string[] args)
    {
        TentacleMath.VerifyNumbers();
        var random = new Random(42);
        for (int i = 0; i < 10000; i++)
        {
            double basis = i % 2 == 0 ? (double) 1.1f : random.NextDouble() * 4 - 2;
            double exponent = i % 3 == 0 ? random.Next(1, 11) : random.NextDouble() * 20 - 10;
            long original = BitConverter.DoubleToInt64Bits(Math.Pow(basis, exponent));
            long cached = BitConverter.DoubleToInt64Bits(TentacleMath.Pow(basis, exponent));
            if (original != cached) throw new Exception("Power bits changed");
        }
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly.LoadFrom(Path.GetFullPath(args[1]));
        if (TentacleMath.Build().Length != 2)
            throw new Exception("Actual tentacle geometry did not rebuild");
        TentacleMath.VerifyReference();
        Console.WriteLine("10000 power comparisons, boundary cases and actual game geometry entry passed");
    }
}
