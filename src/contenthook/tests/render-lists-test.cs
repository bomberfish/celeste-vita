using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using CelesteVita;

public class RenderListsTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static readonly List<string> events = new List<string>();
    static object owner;
    static IList values;
    static Type element, recording;
    static int behavior;
    static int excludedTags;
    static bool changed;

    public static void Record(object item, string kind)
    {
        int id = (int) recording.GetField("Id").GetValue(item);
        events.Add(kind + id);
        if (kind != "u" || id != 0 || changed) return;
        changed = true;
        switch (behavior)
        {
            case 1:
                if (values.Count > 1) element.GetField("Visible").SetValue(values[1], false);
                break;
            case 2:
                owner.GetType().GetMethod("Add", new[] { element }).Invoke(owner, new[] { Item(99) });
                break;
            case 3:
                owner.GetType().GetMethod("Remove", new[] { element }).Invoke(owner, new[] { item });
                break;
            case 4:
                if (values.Count > 1)
                    owner.GetType().GetMethod("Remove", new[] { element }).Invoke(owner, new[] { values[1] });
                break;
            case 5: throw new ArgumentException("component callback");
            case 6: values.Clear(); break;
            case 7: values.Add(Item(98)); break;
            case 8: values[0] = item; break;
        }
    }

    static object Item(int id)
    {
        object result = Activator.CreateInstance(recording);
        recording.GetField("Id").SetValue(result, id);
        return result;
    }

    static Type Recording(Type parent, Type entity, bool components)
    {
        var assembly = AppDomain.CurrentDomain.DefineDynamicAssembly(
            new AssemblyName("RenderListsHost" + parent.Name), AssemblyBuilderAccess.Run);
        TypeBuilder type = assembly.DefineDynamicModule("Main").DefineType(
            "Recording" + parent.Name, TypeAttributes.Public, parent);
        type.DefineField("Id", typeof(int), FieldAttributes.Public);
        ILGenerator ctor = type.DefineConstructor(MethodAttributes.Public,
            CallingConventions.Standard, Type.EmptyTypes).GetILGenerator();
        ctor.Emit(OpCodes.Ldarg_0);
        if (components)
        {
            ctor.Emit(OpCodes.Ldc_I4_1);
            ctor.Emit(OpCodes.Ldc_I4_0);
            ctor.Emit(OpCodes.Call, parent.GetConstructor(new[] { typeof(bool), typeof(bool) }));
        }
        else ctor.Emit(OpCodes.Call, parent.GetConstructor(Type.EmptyTypes));
        ctor.Emit(OpCodes.Ret);
        foreach (string name in components ? new[] { "Render", "Added", "Removed" } : new[] { "Render" })
        {
            bool update = name == "Render";
            Type[] args = update ? Type.EmptyTypes : new[] { entity };
            MethodInfo original = parent.GetMethod(name, args);
            MethodBuilder method = type.DefineMethod(name, MethodAttributes.Public |
                MethodAttributes.Virtual, typeof(void), args);
            ILGenerator il = method.GetILGenerator();
            if (!update)
            {
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldarg_1);
                il.Emit(OpCodes.Call, original);
            }
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldstr, update ? "u" : name == "Added" ? "a" : "r");
            il.Emit(OpCodes.Call, typeof(RenderListsTest).GetMethod("Record"));
            il.Emit(OpCodes.Ret);
            type.DefineMethodOverride(method, original);
        }
        return type.CreateType();
    }

    static string Run(Assembly game, Type type, bool components, int count, int seed,
                      MethodInfo original, Delegate candidate)
    {
        if (components)
        {
            object parent = Activator.CreateInstance(game.GetType("Monocle.Entity"));
            owner = parent.GetType().GetProperty("Components").GetValue(parent, null);
        }
        else owner = Activator.CreateInstance(type, All, null, new object[] { null }, null);
        values = (IList) type.GetField(components ? "components" : "entities", All).GetValue(owner);
        var random = new Random(seed);
        changed = true;
        for (int i = 0; i < count; i++)
        {
            object item = Item(i);
            element.GetField("Visible").SetValue(item, i == 0 || random.Next(3) != 0);
            if (!components) element.GetProperty("Tag").SetValue(item, i == 0 ? 0 : random.Next(8), null);
            if (components) type.GetMethod("Add", new[] { element }).Invoke(owner, new[] { item });
            else values.Add(item);
        }
        events.Clear();
        changed = false;
        string error = "";
        try
        {
            // A second render checks the list and lock state left by callbacks.
            for (int step = 0; step < 2; step++)
            {
                if (components)
                {
                    if (candidate == null) original.Invoke(owner, null);
                    else candidate.DynamicInvoke(owner);
                }
                else
                {
                    if (candidate == null) original.Invoke(owner, new object[] { excludedTags });
                    else candidate.DynamicInvoke(owner, excludedTags);
                }
            }
        }
        catch (TargetInvocationException exception)
        {
            Exception cause = exception;
            while (cause is TargetInvocationException) cause = cause.InnerException;
            error = cause.GetType().Name;
        }
        var state = new List<string> { error, string.Join(",", events) };
        foreach (FieldInfo field in type.GetFields(All))
        {
            IList list = field.GetValue(owner) as IList;
            if (list == null) continue;
            string content = field.Name + ":";
            foreach (object item in list)
                content += recording.GetField("Id").GetValue(item) + "/" + element.GetField("Visible").GetValue(item) + ",";
            state.Add(content);
        }
        if (components) state.Add("lock=" + type.GetProperty("LockMode", All).GetValue(owner, null));
        return string.Join("|", state);
    }

    public static void Main(string[] args)
    {
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        if (EntityListRender.Build().Length != 2 || ComponentListRender.Build().Length != 2)
            throw new Exception("Render loop setup failed");
        EntityListRender.VerifyReference();
        ComponentListRender.VerifyReference();
        int checks = 0;
        foreach (bool components in new[] { false, true })
        {
            Type type = game.GetType(components ? "Monocle.ComponentList" : "Monocle.EntityList");
            element = game.GetType(components ? "Monocle.Component" : "Monocle.Entity");
            recording = Recording(element, game.GetType("Monocle.Entity"), components);
            MethodInfo original = type.GetMethod(components ? "Render" : "RenderExcept", All);
            Type signature = components ? Expression.GetActionType(type) : Expression.GetActionType(type, typeof(int));
            Delegate[] candidates = {
                UpdateLists.Generate(original, false, false).CreateDelegate(signature),
                UpdateLists.Generate(original, false, true).CreateDelegate(signature),
            };
            for (int trial = 0; trial < 1800; trial++)
            {
                behavior = trial % 9;
                excludedTags = (trial / 9) % 8;
                string expected = Run(game, type, components, trial % 30, trial, original, null);
                foreach (Delegate candidate in candidates)
                {
                    string actual = Run(game, type, components, trial % 30, trial, original, candidate);
                    if (actual != expected)
                        throw new Exception("Render behavior changed at " + components + "/" + trial +
                            "\nexpected " + expected + "\nactual " + actual);
                    checks++;
                }
            }
        }
        Console.WriteLine(checks + " actual-game render sequences passed: visibility, excluded tags, callback order, " +
            "queued additions/removals, lifecycle callbacks, direct list mutation and exception/lock state.");
    }
}
