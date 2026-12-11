using System;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;
using CelesteVita;

class ILFixture
{
    readonly int bias;
    public ILFixture(int value) { bias = value; }
    public int Evaluate(int input)
    {
        int result = bias;
        for (int i = 0; i < Math.Abs(input); i++)
        {
            switch (i % 5)
            {
                case 0: result += input; break;
                case 1: result -= i; break;
                case 2: result ^= input; break;
                default: result += i * 2; break;
            }
        }
        int? optional = input < 0 ? (int?) input : null;
        return optional.GetValueOrDefault(result) + typeof(ILFixture).Name.Length + "fixture".Length;
    }
    public int Protected(int input)
    {
        try { return Evaluate(input); }
        catch { return -1; }
    }
    public static int ReplacementAbs(int value) { return 0; }
    public int CleanupCount;
    public int WithCleanup(int input)
    {
        try
        {
            if (input == 0)
                throw new ArgumentException("test exception");
            return Evaluate(input);
        }
        finally
        {
            CleanupCount++;
        }
    }

    public int SequentialCleanup(int input)
    {
        try
        {
            if (input == 0) throw new ArgumentException("first");
        }
        finally { CleanupCount++; }
        try
        {
            if (input == 1) throw new ArgumentException("second");
            return input + bias;
        }
        finally { CleanupCount += 10; }
    }

    public int NestedCleanup(int input)
    {
        try { return WithCleanup(input); }
        finally
        {
            try { CleanupCount++; }
            finally { CleanupCount++; }
        }
    }
}
class ILTest
{
    static void Main(string[] args)
    {
        MethodInfo source = typeof(ILFixture).GetMethod("Evaluate");
        var method = RuntimeIL.Rewrite(source, null);
        var invoke = (Func<ILFixture, int, int>) method.CreateDelegate(typeof(Func<ILFixture, int, int>));
        for (int bias = -3; bias < 4; bias++)
        {
            var value = new ILFixture(bias);
            for (int input = -50; input <= 50; input++)
                if (value.Evaluate(input) != invoke(value, input))
                    throw new Exception("Rebuilt method changed output");
        }
        int replacements = 0;
        method = RuntimeIL.Rewrite(source, delegate(MethodInfo call)
        {
            if (call == typeof(Math).GetMethod("Abs", new[] { typeof(int) }))
            {
                replacements++;
                return typeof(ILFixture).GetMethod("ReplacementAbs");
            }
            return null;
        });
        invoke = (Func<ILFixture, int, int>) method.CreateDelegate(typeof(Func<ILFixture, int, int>));
        if (replacements != 1 || invoke(new ILFixture(7), 3) != new ILFixture(7).Evaluate(0))
            throw new Exception("Call-site replacement did not take effect");
        bool rejected = false;
        try { RuntimeIL.Rewrite(typeof(ILFixture).GetMethod("Protected"), null); }
        catch (NotSupportedException) { rejected = true; }
        if (!rejected) throw new Exception("Exception handlers must not be dropped");
        method = RuntimeIL.Rewrite(typeof(ILFixture).GetMethod("WithCleanup"), null,
            allowFinally: true);
        invoke = (Func<ILFixture, int, int>) method.CreateDelegate(typeof(Func<ILFixture, int, int>));
        var cleanup = new ILFixture(7);
        if (invoke(cleanup, 3) != cleanup.Evaluate(3) || cleanup.CleanupCount != 1)
            throw new Exception("Normal return did not run finally exactly once");
        bool threw = false;
        try { invoke(cleanup, 0); }
        catch (ArgumentException) { threw = true; }
        if (!threw || cleanup.CleanupCount != 2)
            throw new Exception("Exception did not propagate through finally exactly once");
        rejected = false;
        try { RuntimeIL.Rewrite(typeof(ILFixture).GetMethod("Protected"), null, allowFinally: true); }
        catch (NotSupportedException) { rejected = true; }
        if (!rejected) throw new Exception("Finally support must still reject catch handlers");
        method = RuntimeIL.Rewrite(typeof(ILFixture).GetMethod("SequentialCleanup"), null,
            allowFinally: true);
        invoke = (Func<ILFixture, int, int>) method.CreateDelegate(typeof(Func<ILFixture, int, int>));
        for (int input = 0; input < 3; input++)
        {
            var expected = new ILFixture(7);
            var actual = new ILFixture(7);
            int expectedValue = -1, actualValue = -1;
            string expectedError = null, actualError = null;
            try { expectedValue = expected.SequentialCleanup(input); }
            catch (ArgumentException error) { expectedError = error.Message; }
            try { actualValue = invoke(actual, input); }
            catch (ArgumentException error) { actualError = error.Message; }
            if (expectedValue != actualValue || expectedError != actualError ||
                expected.CleanupCount != actual.CleanupCount)
                throw new Exception("Sequential finally blocks changed cleanup or exceptions");
        }
        rejected = false;
        try { RuntimeIL.Rewrite(typeof(ILFixture).GetMethod("NestedCleanup"), null, allowFinally: true); }
        catch (NotSupportedException) { rejected = true; }
        if (!rejected) throw new Exception("Nested handlers must still be rejected");
        Console.WriteLine("707 method-output comparisons, call replacement and handler rejection passed");
        Console.WriteLine("Single and sequential try/finally cleanup and nested-handler rejection passed");

        Assembly.LoadFrom(System.IO.Path.GetFullPath(args[0]));
        var game = Assembly.LoadFrom(System.IO.Path.GetFullPath(args[1]));
        var render = game.GetType("Celeste.Level").GetMethod("Render");
        using (var sha = SHA256.Create())
            Console.WriteLine("Level.Render IL SHA256 " + BitConverter.ToString(sha.ComputeHash(render.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant());
    }
}
