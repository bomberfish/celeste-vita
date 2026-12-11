using System;
using System.Collections.Generic;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using CelesteVita;

public class PlatformRoundingTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Type vector, platform, concrete;
    static FieldInfo position, remainder, speed;
    static readonly Dictionary<object, List<int>> steps = new Dictionary<object, List<int>>();
    static bool throwOnStep;

    public static void Step(object instance, int axis, int amount)
    {
        steps[instance].Add(axis);
        steps[instance].Add(amount);
        object value = position.GetValue(instance);
        FieldInfo component = vector.GetField(axis == 0 ? "X" : "Y");
        component.SetValue(value, (float) component.GetValue(value) + amount);
        position.SetValue(instance, value);
        if (throwOnStep) throw new InvalidOperationException("Collision callback test");
    }

    static Type MakePlatform()
    {
        AssemblyBuilder assembly = AppDomain.CurrentDomain.DefineDynamicAssembly(
            new AssemblyName("PlatformRoundingHost"), AssemblyBuilderAccess.Run);
        TypeBuilder type = assembly.DefineDynamicModule("Main").DefineType(
            "RecordingPlatform", TypeAttributes.Public, platform);
        ILGenerator ctor = type.DefineConstructor(MethodAttributes.Public,
            CallingConventions.Standard, Type.EmptyTypes).GetILGenerator();
        LocalBuilder zero = ctor.DeclareLocal(vector);
        ctor.Emit(OpCodes.Ldloca, zero);
        ctor.Emit(OpCodes.Initobj, vector);
        ctor.Emit(OpCodes.Ldarg_0);
        ctor.Emit(OpCodes.Ldloc, zero);
        ctor.Emit(OpCodes.Ldc_I4_1);
        ctor.Emit(OpCodes.Call, platform.GetConstructor(new[] { vector, typeof(bool) }));
        ctor.Emit(OpCodes.Ret);
        for (int axis = 0; axis < 2; axis++)
        {
            string name = axis == 0 ? "MoveHExact" : "MoveVExact";
            MethodBuilder method = type.DefineMethod(name, MethodAttributes.Public |
                MethodAttributes.Virtual, typeof(void), new[] { typeof(int) });
            ILGenerator il = method.GetILGenerator();
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldc_I4, axis);
            il.Emit(OpCodes.Ldarg_1);
            il.Emit(OpCodes.Call, typeof(PlatformRoundingTest).GetMethod("Step"));
            il.Emit(OpCodes.Ret);
            type.DefineMethodOverride(method, platform.GetMethod(name));
        }
        return type.CreateType();
    }

    static void CheckRound(double value)
    {
        if (BitConverter.DoubleToInt64Bits(PlatformRounding.Round(value)) !=
            BitConverter.DoubleToInt64Bits(Math.Round(value)))
            throw new Exception("Round differs at " + value.ToString("R"));
    }

    static long Bits(object value, string axis)
    {
        return BitConverter.ToInt32(BitConverter.GetBytes((float) vector.GetField(axis).GetValue(value)), 0);
    }

    static string Invoke(Action action)
    {
        try { action(); return ""; }
        catch (TargetInvocationException error) { return error.InnerException.GetType().FullName; }
    }

    public static void Main(string[] args)
    {
        var random = new Random(160916);
        for (int i = 0; i < 200000; i++)
        {
            double value = i % 2 == 0 ? (random.NextDouble() - 0.5) * 5000000000 :
                BitConverter.Int64BitsToDouble(((long) random.Next() << 32) | (uint) random.Next());
            CheckRound(i % 3 == 0 ? -value : value);
        }
        foreach (double integer in new[] { -2147483648.0, -2147483647.0, -3, -2, -1, 0, 1, 2, 3, 2147483646.0, 2147483647.0 })
        foreach (double fraction in new[] { -0.5000000000001, -0.5, -0.4999999999999, 0.4999999999999, 0.5, 0.5000000000001 })
            CheckRound(integer + fraction);
        foreach (double unusual in new[] { -0.0, 0, double.Epsilon, -double.Epsilon,
                                          double.NaN, double.PositiveInfinity, double.NegativeInfinity })
            CheckRound(unusual);

        Assembly fna = Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        platform = game.GetType("Celeste.Platform");
        vector = fna.GetType("Microsoft.Xna.Framework.Vector2");
        position = platform.GetField("Position");
        remainder = platform.GetField("movementCounter", All);
        speed = platform.GetField("LiftSpeed");
        PropertyInfo delta = game.GetType("Monocle.Engine").GetProperty("DeltaTime");
        delta.SetValue(null, 1f / 60f, null);
        if (PlatformRoundH.Build().Length != 2 || PlatformRoundV.Build().Length != 2)
            throw new Exception("Actual platform methods did not rebuild");
        PlatformRoundH.VerifyReference();
        PlatformRoundV.VerifyReference();
        concrete = MakePlatform();
        object expected = Activator.CreateInstance(concrete), actual = Activator.CreateInstance(concrete);
        steps[expected] = new List<int>();
        steps[actual] = new List<int>();
        MethodInfo[] originals = {
            platform.GetMethod("MoveH", new[] { typeof(float) }),
            platform.GetMethod("MoveV", new[] { typeof(float) })
        };
        Delegate[] candidates = new Delegate[2];
        for (int axis = 0; axis < 2; axis++)
            candidates[axis] = PlatformRounding.Generate(originals[axis]).CreateDelegate(
                Expression.GetActionType(platform, typeof(float)));
        for (int i = 0; i < 25000; i++)
        {
            int axis = i % 2;
            float amount = i % 3 == 0 ? (i % 13 - 6) * 0.5f : (float) (random.NextDouble() * 16 - 8);
            delta.SetValue(null, i % 11 == 0 ? 0f : i % 7 == 0 ? 1f / 30f : 1f / 60f, null);
            throwOnStep = i % 997 == 0;
            string first = Invoke(() => originals[axis].Invoke(expected, new object[] { amount }));
            string second = Invoke(() => candidates[axis].DynamicInvoke(actual, amount));
            if (first != second) throw new Exception("Callback exception changed");
            foreach (FieldInfo field in new[] { position, remainder, speed })
            foreach (string component in new[] { "X", "Y" })
                if (Bits(field.GetValue(expected), component) != Bits(field.GetValue(actual), component))
                    throw new Exception("Movement state changed: " + field.Name);
            if (steps[expected].Count != steps[actual].Count)
                throw new Exception("Pixel movement callback count changed");
            for (int step = 0; step < steps[expected].Count; step++)
                if (steps[expected][step] != steps[actual][step])
                    throw new Exception("Pixel movement callback changed");
            steps[expected].Clear();
            steps[actual].Clear();
        }
        Console.WriteLine("200000 exact double rounds plus ties/nonfinite cases passed; 25000 actual-game " +
                          "platform steps preserve positions, remainders, lift speeds and virtual callbacks/exceptions");
    }
}
