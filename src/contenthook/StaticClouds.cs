// These vanilla parallax clouds have one still image and no simulation. Keep
// their normal render path, but omit their empty entity/component updates.
using System;
using System.Collections;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;

namespace CelesteVita
{
    public static class StaticClouds
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Type decalType, imageType;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static object probe;
        static int probeEntries;

        static object Read(object value, string name)
        {
            FieldInfo field = value.GetType().GetField(name, All);
            return field != null ? field.GetValue(value) :
                value.GetType().GetProperty(name, All).GetValue(value, null);
        }

        public static bool IsCloudName(string name)
        {
            if (name == null) return false;
            string suffix;
            if (name.StartsWith("decals/7-summit/cloud_", StringComparison.Ordinal))
                suffix = name.Substring("decals/7-summit/cloud_".Length);
            else if (name.StartsWith("decals/10-farewell/clouds/cloud_", StringComparison.Ordinal))
                suffix = name.Substring("decals/10-farewell/clouds/cloud_".Length);
            else
                return false;
            switch (suffix)
            {
                case "a": case "b": case "bb": case "bc": case "bd":
                case "c": case "cb": case "cc": case "cd": case "ce":
                case "d": case "db": case "dc": case "dd":
                case "e": case "f": case "g": case "h": case "i": case "j":
                    return true;
                default:
                    return false;
            }
        }

        public static void AfterAdded(object decal)
        {
            // Restrict this to the audited vanilla families. Interactive decals
            // can gain components later, even when their first image is static.
            if (decal.GetType() != decalType || !IsCloudName((string) Read(decal, "Name")) ||
                ((IList) Read(decal, "textures")).Count != 1 ||
                (bool) Read(decal, "scaredAnimal") || Read(decal, "wave") != null ||
                (bool) Read(decal, "IsCrack"))
                return;
            object image = Read(decal, "image");
            if (image == null || image.GetType() != imageType ||
                !ReferenceEquals(Read(image, "Entity"), decal))
                return;
            object components = Read(decal, "Components");
            IList list = (IList) Read(components, "components");
            if (Convert.ToInt32(Read(components, "LockMode")) != 0 ||
                ((IList) Read(components, "toAdd")).Count != 0 ||
                ((IList) Read(components, "toRemove")).Count != 0 ||
                list.Count != 1 || !ReferenceEquals(list[0], image))
                return;
            decalType.GetField("Active").SetValue(decal, false);
        }

        public static IntPtr[] Build()
        {
            try
            {
                Assembly game = Assembly.Load("Celeste");
                decalType = game.GetType("Celeste.Decal", true);
                imageType = game.GetType("Celeste.Decal+DecalImage", true);
                original = decalType.GetMethod("Added");
                RuntimeShape.RequireHash(original,
                    "935c791c1d896f43c19435722d24538e9c3d85da0cba21ad60c229e1280098be");
                RuntimeShape.RequireHash(decalType.GetMethod("Update"),
                    "7230367bffaecba6cae571cbbc095a2800bbbf31e4d6fc3b66108b442fdafc67");
                MethodInfo update = imageType.GetMethod("Update");
                byte[] code = update.GetMethodBody().GetILAsByteArray();
                if (update.DeclaringType != game.GetType("Monocle.Component", true) ||
                    code.Length != 1 || code[0] != 0x2a)
                    throw new NotSupportedException("Cloud image has a nonempty update");
                CrystalBorders.CheckIdleUpdates(game);
                replacement = RuntimeIL.Rewrite(original, null, prefix: delegate(ILGenerator il)
                {
                    Label normal = il.DefineLabel();
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Ldsfld, typeof(StaticClouds).GetField("probe", All));
                    il.Emit(OpCodes.Bne_Un, normal);
                    il.Emit(OpCodes.Ldsfld, typeof(StaticClouds).GetField("probeEntries", All));
                    il.Emit(OpCodes.Ldc_I4_1);
                    il.Emit(OpCodes.Add);
                    il.Emit(OpCodes.Stsfld, typeof(StaticClouds).GetField("probeEntries", All));
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(normal);
                }, emitInstruction: delegate(ILGenerator il, OpCode instruction, object operand)
                {
                    if (instruction != OpCodes.Ret) return false;
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Call, typeof(StaticClouds).GetMethod("AfterAdded"));
                    il.Emit(OpCodes.Ret);
                    return true;
                });
                root = replacement.CreateDelegate(Expression.GetActionType(decalType,
                    game.GetType("Monocle.Scene", true)));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("static-clouds: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            probe = System.Runtime.Serialization.FormatterServices.GetUninitializedObject(decalType);
            probeEntries = 0;
            try
            {
                if (patched) original.Invoke(probe, new object[] { null });
                else root.DynamicInvoke(probe, null);
                if (probeEntries != 1) throw new InvalidOperationException("Cloud wrapper did not run");
            }
            finally { probe = null; }
            // Exercise the selection on the device without loading an atlas.
            object cloud = System.Runtime.Serialization.FormatterServices.GetUninitializedObject(decalType);
            Type entityType = decalType.BaseType;
            Type componentsType = entityType.GetProperty("Components").PropertyType;
            object components = Activator.CreateInstance(componentsType, All, null,
                new[] { cloud }, null);
            entityType.GetProperty("Components").GetSetMethod(true).Invoke(cloud,
                new[] { components });
            IList textures = (IList) Activator.CreateInstance(decalType.GetField("textures", All).FieldType);
            textures.Add(null);
            decalType.GetField("textures", All).SetValue(cloud, textures);
            decalType.GetField("Name").SetValue(cloud, "decals/7-summit/cloud_a");
            object image = Activator.CreateInstance(imageType, true);
            decalType.GetField("image", All).SetValue(cloud, image);
            componentsType.GetMethod("Add", new[] { imageType.BaseType }).Invoke(components, new[] { image });
            entityType.GetField("Active").SetValue(cloud, true);
            AfterAdded(cloud);
            if ((bool) entityType.GetField("Active").GetValue(cloud))
                throw new InvalidOperationException("Static cloud retained empty updates");
            textures.Add(null);
            entityType.GetField("Active").SetValue(cloud, true);
            AfterAdded(cloud);
            if (!(bool) entityType.GetField("Active").GetValue(cloud))
                throw new InvalidOperationException("Animated cloud lost its updates");
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
