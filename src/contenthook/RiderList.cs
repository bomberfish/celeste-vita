// Floating platforms scan the actor list twice per update. Read that list
// directly, retaining virtual rider checks, their order and fail-fast semantics.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class RiderList
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;

        public static DynamicMethod Generate(MethodInfo source)
        {
            Type platform = source.DeclaringType;
            MethodBody body = source.GetMethodBody();
            if (body.ExceptionHandlingClauses.Count != 1)
                throw new NotSupportedException("Unrecognized rider cleanup");
            ExceptionHandlingClause cleanup = body.ExceptionHandlingClauses[0];
            if (cleanup.Flags != ExceptionHandlingClauseOptions.Finally ||
                cleanup.TryOffset != 22 || cleanup.TryLength != 37 ||
                cleanup.HandlerOffset != 59 || cleanup.HandlerLength != 14)
                throw new NotSupportedException("Unrecognized rider cleanup");
            string known = platform.FullName == "Celeste.Solid"
                ? "0c91026dfdae0703afe9399da3f59ca61089e5bc91fd0875a40630f397d3986d"
                : platform.FullName == "Celeste.JumpThru"
                ? "cd8af145dd06c34e8025d285779b05dd3e493bdff002c45329a0ede528a0c637"
                : null;
            using (var sha = SHA256.Create())
            {
                string hash = BitConverter.ToString(sha.ComputeHash(
                    source.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant();
                if (source.Name != "HasRider" || hash != known)
                    throw new NotSupportedException("Unrecognized rider query");
            }

            Assembly game = platform.Assembly;
            Type entity = game.GetType("Monocle.Entity", true);
            Type actor = game.GetType("Celeste.Actor", true);
            Type scene = game.GetType("Monocle.Scene", true);
            Type tracker = game.GetType("Monocle.Tracker", true);
            Type list = typeof(List<>).MakeGenericType(entity);
            FieldInfo items = list.GetField("_items", All);
            FieldInfo size = list.GetField("_size", All);
            FieldInfo version = list.GetField("_version", All);
            Type enumerator = list.GetMethod("GetEnumerator").ReturnType;
            byte[] dispose = enumerator.GetMethod("Dispose").GetMethodBody().GetILAsByteArray();
            if (items == null || size == null || version == null ||
                items.FieldType != entity.MakeArrayType() || size.FieldType != typeof(int) ||
                version.FieldType != typeof(int) || dispose.Length != 1 || dispose[0] != 0x2a)
                throw new NotSupportedException("Unrecognized actor list layout or cleanup");

            var result = new DynamicMethod("VitaHasRider", typeof(bool), new[] { platform }, platform, true);
            ILGenerator il = result.GetILGenerator();
            LocalBuilder actors = il.DeclareLocal(list);
            LocalBuilder savedVersion = il.DeclareLocal(typeof(int));
            LocalBuilder index = il.DeclareLocal(typeof(int));
            Label next = il.DefineLabel();
            Label unchanged = il.DefineLabel();
            Label found = il.DefineLabel();
            Label exhausted = il.DefineLabel();

            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Call, entity.GetProperty("Scene").GetGetMethod());
            il.Emit(OpCodes.Callvirt, scene.GetProperty("Tracker").GetGetMethod());
            il.Emit(OpCodes.Callvirt, tracker.GetMethod("GetEntities").MakeGenericMethod(actor));
            il.Emit(OpCodes.Stloc, actors);
            il.Emit(OpCodes.Ldloc, actors);
            il.Emit(OpCodes.Ldfld, version);
            il.Emit(OpCodes.Stloc, savedVersion);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Stloc, index);

            // This is a new indexed query, not an IL clone with its finally
            // removed. The concrete enumerator's Dispose was checked as a no-op.
            il.MarkLabel(next);
            il.Emit(OpCodes.Ldloc, savedVersion);
            il.Emit(OpCodes.Ldloc, actors);
            il.Emit(OpCodes.Ldfld, version);
            il.Emit(OpCodes.Beq, unchanged);
            il.Emit(OpCodes.Ldstr, "Collection was modified; enumeration operation may not execute.");
            il.Emit(OpCodes.Newobj, typeof(InvalidOperationException).GetConstructor(new[] { typeof(string) }));
            il.Emit(OpCodes.Throw);
            il.MarkLabel(unchanged);
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldloc, actors);
            il.Emit(OpCodes.Ldfld, size);
            il.Emit(OpCodes.Bge_Un, exhausted);
            il.Emit(OpCodes.Ldloc, actors);
            il.Emit(OpCodes.Ldfld, items);
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldelem_Ref);
            il.Emit(OpCodes.Castclass, actor);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Callvirt, actor.GetMethod("IsRiding", new[] { platform }));
            il.Emit(OpCodes.Brtrue, found);
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, index);
            il.Emit(OpCodes.Br, next);
            il.MarkLabel(exhausted);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(found);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Ret);
            return result;
        }

        public static object Fixture(Assembly game, Type platform, out IList actors)
        {
            Type entity = game.GetType("Monocle.Entity", true);
            Type scene = game.GetType("Monocle.Scene", true);
            Type tracker = game.GetType("Monocle.Tracker", true);
            Type actor = game.GetType("Celeste.Actor", true);
            object instance = FormatterServices.GetUninitializedObject(platform);
            object world = FormatterServices.GetUninitializedObject(scene);
            object tracking = FormatterServices.GetUninitializedObject(tracker);
            GC.SuppressFinalize(instance);
            GC.SuppressFinalize(world);
            GC.SuppressFinalize(tracking);
            PropertyInfo entities = tracker.GetProperty("Entities");
            var dictionary = (IDictionary) Activator.CreateInstance(entities.PropertyType);
            actors = (IList) Activator.CreateInstance(typeof(List<>).MakeGenericType(entity));
            dictionary.Add(actor, actors);
            entities.SetValue(tracking, dictionary, null);
            scene.GetProperty("Tracker").SetValue(world, tracking, null);
            entity.GetProperty("Scene").SetValue(instance, world, null);
            entity.GetField("Collidable").SetValue(instance, true);
            entity.GetProperty("Collider").SetValue(instance,
                Activator.CreateInstance(game.GetType("Monocle.Hitbox"), 16f, 8f, 0f, 0f), null);
            return instance;
        }

        internal sealed class Entry
        {
            readonly string typeName;
            MethodInfo original;
            DynamicMethod replacement;
            MethodInfo compiled;
            Delegate root;
            object fixture;
            IList actors;
            object rider;
            readonly List<bool> expected = new List<bool>();

            internal Entry(string typeName) { this.typeName = typeName; }

            internal IntPtr[] Build()
            {
                try
                {
                    Assembly game = Assembly.Load("Celeste");
                    Type platform = game.GetType(typeName, true);
                    original = platform.GetMethod("HasRider");
                    replacement = Generate(original);
                    root = replacement.CreateDelegate(Expression.GetFuncType(platform, typeof(bool)));
                    // The compiled equivalent (src/fasthook/RiderFast.cs), when installed.
                    // Generate has checked HasRider by IL hash; these are the bodies
                    // the compiled version inlines for actors that keep Actor's IsRiding.
                    Type fast = CompiledHooks.Type("CelesteVita.Fast.RiderFast");
                    if (fast != null)
                    {
                        Type actorType = game.GetType("Celeste.Actor", true), entityType = game.GetType("Monocle.Entity", true);
                        Type vec = entityType.GetField("Position").FieldType;
                        RuntimeShape.RequireHash(actorType.GetMethod("IsRiding", new[] { game.GetType("Celeste.Solid", true) }),
                            "66d6b8ac566da2bfe7842d7e1fcf73d26793e2578bd1c619d4be7e8f1a8df075");
                        RuntimeShape.RequireHash(actorType.GetMethod("IsRiding", new[] { game.GetType("Celeste.JumpThru", true) }),
                            "41bab6f5361b419f2681915e01716e20188c9cc6784bc4587febd4fa141aea24");
                        RuntimeShape.RequireHash(entityType.GetMethod("CollideCheck", new[] { entityType, vec }),
                            "74fc854a3786b20b0f83266c614bf68732d30f1dc3bb98f2df270c443180d120");
                        RuntimeShape.RequireHash(entityType.GetMethod("CollideCheckOutside", new[] { entityType, vec }),
                            "e0e54baf1e12ff48860b85521adce86f82af682833054cfb2c3ca40b1b73451d");
                        compiled = fast.GetMethod(typeName == "Celeste.Solid" ? "SolidHasRider" : "JumpThruHasRider");
                        Console.WriteLine("rider-list: compiled " + compiled.Name);
                    }
                    fixture = Fixture(game, platform, out actors);
                    Type actor = game.GetType("Celeste.Actor", true);
                    Type vector = actor.GetField("Position").FieldType;
                    rider = Activator.CreateInstance(actor, Activator.CreateInstance(vector, 0f, -8f));
                    actor.GetProperty("Collider").SetValue(rider,
                        Activator.CreateInstance(game.GetType("Monocle.Hitbox"), 8f, 8f, 0f, 0f), null);
                    expected.Clear();
                    for (int count = 0; count < 2; count++)
                    {
                        actors.Clear();
                        if (count != 0) actors.Add(rider);
                        expected.Add((bool) original.Invoke(fixture, null));
                    }
                    return new[] { original.MethodHandle.Value,
                                   compiled != null ? compiled.MethodHandle.Value : replacement.MethodHandle.Value };
                }
                catch (Exception error)
                {
                    Console.WriteLine("rider-list: setup failed; original retained: " + error);
                    return new IntPtr[0];
                }
            }

            internal void Verify(bool patched)
            {
                for (int count = 0; count < 2; count++)
                {
                    actors.Clear();
                    if (count != 0) actors.Add(rider);
                    bool actual = patched ? (bool) original.Invoke(fixture, null)
                                : compiled != null ? (bool) compiled.Invoke(null, new[] { fixture })
                                : (bool) root.DynamicInvoke(fixture);
                    if (actual != expected[count])
                        throw new InvalidOperationException("Actor rider query changed");
                }
                GC.KeepAlive(root);
            }
        }
    }

    public static class SolidRiderList
    {
        static readonly RiderList.Entry entry = new RiderList.Entry("Celeste.Solid");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }

    public static class JumpRiderList
    {
        static readonly RiderList.Entry entry = new RiderList.Entry("Celeste.JumpThru");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }
}
