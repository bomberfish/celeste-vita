using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using CelesteVita;

public class RiderListTest
{
    static IList active;
    static readonly List<int> calls = new List<int>();
    static readonly Dictionary<object, int> ids = new Dictionary<object, int>();
    static int mutation, winner;

    public static bool Query(object actor)
    {
        int id = ids[actor];
        calls.Add(id);
        if (id == 1)
        {
            switch (mutation)
            {
                case 1: active.Clear(); break;
                case 2: active.Add(actor); break;
                case 3: active[0] = actor; break;
                case 4: throw new ArgumentException("rider callback");
                case 5: active.RemoveAt(active.Count - 1); break;
            }
        }
        return id == winner;
    }

    static Type RecordingActor(Type actor, Type solid, Type jump)
    {
        var assembly = AppDomain.CurrentDomain.DefineDynamicAssembly(
            new AssemblyName("RiderListHost"), AssemblyBuilderAccess.Run);
        TypeBuilder type = assembly.DefineDynamicModule("Main").DefineType(
            "RecordingActor", TypeAttributes.Public, actor);
        Type vector = actor.GetField("Position").FieldType;
        ILGenerator ctor = type.DefineConstructor(MethodAttributes.Public,
            CallingConventions.Standard, new[] { vector }).GetILGenerator();
        ctor.Emit(OpCodes.Ldarg_0);
        ctor.Emit(OpCodes.Ldarg_1);
        ctor.Emit(OpCodes.Call, actor.GetConstructor(new[] { vector }));
        ctor.Emit(OpCodes.Ret);
        foreach (Type platform in new[] { solid, jump })
        {
            MethodBuilder method = type.DefineMethod("IsRiding", MethodAttributes.Public |
                MethodAttributes.Virtual, typeof(bool), new[] { platform });
            ILGenerator il = method.GetILGenerator();
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Call, typeof(RiderListTest).GetMethod("Query"));
            il.Emit(OpCodes.Ret);
            type.DefineMethodOverride(method, actor.GetMethod("IsRiding", new[] { platform }));
        }
        return type.CreateType();
    }

    static string Result(Func<object> query)
    {
        try { return query().ToString(); }
        catch (TargetInvocationException error) { return error.InnerException.GetType().FullName; }
    }

    public static void Main(string[] args)
    {
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        Type entity = game.GetType("Monocle.Entity");
        Type actor = game.GetType("Celeste.Actor");
        Type solid = game.GetType("Celeste.Solid");
        Type jump = game.GetType("Celeste.JumpThru");
        Type vector = entity.GetField("Position").FieldType;
        Type recording = RecordingActor(actor, solid, jump);
        var random = new Random(162126);
        int checks = 0;
        if (SolidRiderList.Build().Length != 2 || JumpRiderList.Build().Length != 2)
            throw new Exception("Rider methods did not build");
        SolidRiderList.VerifyReference();
        JumpRiderList.VerifyReference();

        foreach (Type platform in new[] { solid, jump })
        {
            MethodInfo original = platform.GetMethod("HasRider");
            Delegate candidate = RiderList.Generate(original).CreateDelegate(
                Expression.GetFuncType(platform, typeof(bool)));
            IList actors;
            object fixture = RiderList.Fixture(game, platform, out actors);
            Func<object> reference = () => original.Invoke(fixture, null);
            Func<object> optimized = () => candidate.DynamicInvoke(fixture);
            for (int trial = 0; trial < 3000; trial++)
            {
                actors.Clear();
                int count = random.Next(24);
                for (int i = 0; i < count; i++)
                {
                    object item = Activator.CreateInstance(actor,
                        Activator.CreateInstance(vector, (float) random.Next(-30, 30),
                            (float) random.Next(-30, 30)));
                    entity.GetProperty("Collider").SetValue(item,
                        Activator.CreateInstance(game.GetType("Monocle.Hitbox"),
                            8f, 8f, -4f, -8f), null);
                    actor.GetField("IgnoreJumpThrus").SetValue(item, i % 3 == 0);
                    actors.Add(item);
                }
                entity.GetField("Collidable").SetValue(fixture, trial % 7 != 0);
                if (Result(reference) != Result(optimized))
                    throw new Exception("Actual rider result changed");
                checks++;
            }

            // Keep mutation failures and early returns at the same callback.
            object[] recordings = new object[4];
            for (int i = 0; i < recordings.Length; i++)
            {
                recordings[i] = FormatterServices.GetUninitializedObject(recording);
                ids[recordings[i]] = i;
            }
            active = actors;
            for (mutation = 0; mutation < 6; mutation++)
            for (winner = -1; winner < 4; winner++)
            {
                actors.Clear();
                foreach (object item in recordings) actors.Add(item);
                calls.Clear();
                string expected = Result(reference);
                string expectedCalls = string.Join(",", calls);
                actors.Clear();
                foreach (object item in recordings) actors.Add(item);
                calls.Clear();
                if (expected != Result(optimized) || expectedCalls != string.Join(",", calls))
                    throw new Exception("Callback order, mutation or exception changed");
                checks++;
            }
            foreach (object invalid in new[] { null, Activator.CreateInstance(entity) })
            {
                actors.Clear();
                actors.Add(invalid);
                if (Result(reference) != Result(optimized))
                    throw new Exception("Invalid actor behavior changed");
                checks++;
            }
            entity.GetProperty("Scene").SetValue(fixture, null, null);
            if (Result(reference) != Result(optimized))
                throw new Exception("Null scene behavior changed");
            checks++;
        }
        Console.WriteLine(checks + " actual-game rider queries passed, including callback order, " +
            "list mutations, early returns, null actors and exceptions.");
    }
}
