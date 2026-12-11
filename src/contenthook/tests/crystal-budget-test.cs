using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using CelesteVita;

class CrystalBudgetTest
{
    static int count, calls;
    static bool boss;
    static readonly List<Delegate> roots = new List<Delegate>();

    public static void Record(int value, bool shatter)
    {
        count = value;
        boss = shatter;
        calls++;
    }

    static MethodInfo Stub(MethodInfo source)
    {
        bool burst = source.DeclaringType.Name == "CrystalDebris" && source.Name == "Burst";
        if (!burst && source.Name != "InView" && source.Name != "RemoveSelf" &&
            !(source.DeclaringType.Name == "Audio" && source.Name == "Play")) return null;
        var args = new List<Type>();
        if (!source.IsStatic) args.Add(source.DeclaringType);
        foreach (ParameterInfo p in source.GetParameters()) args.Add(p.ParameterType);
        var result = new DynamicMethod("Test" + source.Name, source.ReturnType, args.ToArray(),
            typeof(CrystalBudgetTest), true);
        ILGenerator il = result.GetILGenerator();
        if (burst)
        {
            il.Emit(OpCodes.Ldarg_3);
            il.Emit(OpCodes.Ldarg_2);
            il.Emit(OpCodes.Call, typeof(CrystalBudgetTest).GetMethod("Record"));
        }
        else if (source.Name == "InView") il.Emit(OpCodes.Ldc_I4_1);
        else if (source.ReturnType != typeof(void))
        {
            LocalBuilder empty = il.DeclareLocal(source.ReturnType);
            il.Emit(OpCodes.Ldloca, empty);
            il.Emit(OpCodes.Initobj, source.ReturnType);
            il.Emit(OpCodes.Ldloc, empty);
        }
        il.Emit(OpCodes.Ret);
        var signature = new List<Type>(args);
        signature.Add(source.ReturnType);
        roots.Add(result.CreateDelegate(Expression.GetDelegateType(signature.ToArray())));
        return result;
    }

    static void Main(string[] args)
    {
        Assembly.LoadFrom(args[0]);
        Assembly game = Assembly.LoadFrom(args[1]);
        if (CrystalDebrisBudget.Build().Length != 2) throw new Exception("Budget setup failed");
        CrystalDebrisBudget.VerifyReference();
        Type spinner = game.GetType("Celeste.CrystalStaticSpinner");
        var action = CrystalDebrisBudget.Generate(spinner.GetMethod("Destroy"), Stub)
            .CreateDelegate(Expression.GetActionType(spinner, typeof(bool)));
        object value = FormatterServices.GetUninitializedObject(spinner);
        GC.SuppressFinalize(value);
        foreach (bool falling in new[] { false, true })
        foreach (bool shatter in new[] { false, true })
        {
            typeof(CrystalDebrisBudget).GetField("inFall", BindingFlags.Static | BindingFlags.NonPublic)
                .SetValue(null, (Func<bool>) (() => falling));
            count = calls = 0;
            action.DynamicInvoke(value, shatter);
            int expected = falling && !shatter ? 6 : 8;
            if (calls != 1 || count != expected || boss != shatter)
                throw new Exception("Crystal burst arguments changed incorrectly");
        }
        Console.WriteLine("PASS: actual destruction IL preserves ordinary/boss bursts and limits only fall fragments");
        GC.KeepAlive(roots);
    }
}
