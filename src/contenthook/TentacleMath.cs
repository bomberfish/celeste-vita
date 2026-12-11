// Tentacle geometry repeats the same ten powers for every arm and update.
// Cache those values using the device's own Math.Pow; all other inputs retain
// the original implementation and every mesh segment is still generated.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;

namespace CelesteVita
{
    public static class TentacleMath
    {
        static readonly double[] powers = MakePowers();
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static bool verifying;
        static int verifiedEntries;

        static double[] MakePowers()
        {
            var values = new double[11];
            for (int i = 1; i <= 10; i++)
                values[i] = Math.Pow((double) 1.1f, i);
            return values;
        }

        public static double Pow(double basis, double exponent)
        {
            if (basis == (double) 1.1f && exponent >= 1 && exponent <= 10)
            {
                int index = (int) exponent;
                if (exponent == index)
                    return powers[index];
            }
            return Math.Pow(basis, exponent);
        }

        public static bool VerifyEntry()
        {
            if (!verifying)
                return false;
            verifiedEntries++;
            return true;
        }

        public static IntPtr[] Build()
        {
            try
            {
                Type type = Assembly.Load("Celeste").GetType("Celeste.ReflectionTentacles", true);
                original = type.GetMethod("UpdateVertices", BindingFlags.Instance | BindingFlags.NonPublic);
                MethodInfo pow = typeof(Math).GetMethod("Pow", new[] { typeof(double), typeof(double) });
                int matches = 0;
                replacement = RuntimeIL.Rewrite(original, delegate(MethodInfo call)
                {
                    if (call != pow)
                        return null;
                    matches++;
                    return typeof(TentacleMath).GetMethod("Pow");
                }, delegate(ILGenerator il)
                {
                    Label render = il.DefineLabel();
                    il.Emit(OpCodes.Call, typeof(TentacleMath).GetMethod("VerifyEntry"));
                    il.Emit(OpCodes.Brfalse, render);
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(render);
                });
                if (matches != 1)
                    throw new NotSupportedException("Unexpected tentacle power call count: " + matches);
                root = replacement.CreateDelegate(Expression.GetActionType(type));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("tentacle-math: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        public static void VerifyNumbers()
        {
            double[] bases = { (double) 1.1f, 1.1, 0, -2, 4, double.NaN, double.PositiveInfinity };
            for (int i = -2; i <= 24; i++)
            foreach (double basis in bases)
            {
                double exponent = i * 0.5;
                double actual = Pow(basis, exponent), expected = Math.Pow(basis, exponent);
                if (BitConverter.DoubleToInt64Bits(actual) != BitConverter.DoubleToInt64Bits(expected))
                    throw new InvalidOperationException("Cached power differs from Math.Pow");
            }
        }

        static void Verify(bool patched)
        {
            VerifyNumbers();
            object entity = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(entity);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(entity, null);
                else root.DynamicInvoke(entity);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Tentacle geometry did not enter the generated wrapper");
            }
            finally { verifying = false; }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
