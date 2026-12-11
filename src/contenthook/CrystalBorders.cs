// Crystal border children contain no updating components. Their parent drives
// position, colour and lifetime; the children only participate in rendering.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;

namespace CelesteVita
{
    public static class CrystalBorders
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root, constructorRoot;
        static Delegate neighborRoot;
        static bool verifying;
        static int verifiedEntries;

        public static DynamicMethod NeighborLength(Type vector)
        {
            RuntimeShape.RequireHash(vector.GetMethod("Length"),
                "9bc29a9273c8667a3de3947281a822be58668bf632c4b3b74aec8b16fe3b5477");
            var method = new DynamicMethod("VitaCrystalNeighborLength", typeof(float),
                new[] { vector.MakeByRefType() }, vector, true);
            ILGenerator il = method.GetILGenerator();
            Label distant = il.DefineLabel();
            foreach (string axis in new[] { "X", "Y" })
            {
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, vector.GetField(axis));
                il.Emit(OpCodes.Dup);
                il.Emit(OpCodes.Mul);
            }
            il.Emit(OpCodes.Add);
            // CreateSprites only compares this result with 24. Keep the exact
            // sqrt near that boundary; distant pairs cannot pass the test.
            il.Emit(OpCodes.Dup);
            il.Emit(OpCodes.Ldc_R4, 576f);
            il.Emit(OpCodes.Bge, distant);
            il.Emit(OpCodes.Conv_R8);
            il.Emit(OpCodes.Call, typeof(Math).GetMethod("Sqrt", new[] { typeof(double) }));
            il.Emit(OpCodes.Conv_R4);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(distant);
            il.Emit(OpCodes.Pop);
            il.Emit(OpCodes.Ldc_R4, 24f);
            il.Emit(OpCodes.Ret);
            return method;
        }

        internal static void CheckIdleUpdates(Assembly game)
        {
            RuntimeShape.RequireHash(game.GetType("Monocle.Entity", true).GetMethod("Update"),
                "f252ea18a983a35281f93135dfa4419664c5287f043b2e1fecb23f4cdc68c552");
            Type components = game.GetType("Monocle.ComponentList", true);
            RuntimeShape.RequireHash(components.GetMethod("Update", All),
                "fba0eed098f3243a6017205a80f6675cc339b1cbf315379357b5d52a17725e27");
            RuntimeShape.RequireHash(components.GetProperty("LockMode", All).GetSetMethod(true),
                "3a84817e46fb417d65e4432de75e35f41cbcd48d27a5d1d8b2b6c232d9e600f7");
        }

        public static DynamicMethod RenderOnlyConstructor(ConstructorInfo constructor)
        {
            Type owner = constructor.DeclaringType;
            CheckIdleUpdates(owner.Assembly);
            Type entity = owner.Assembly.GetType("Monocle.Entity", true);
            if (owner.GetMethod("Update").DeclaringType != entity)
                throw new NotSupportedException("Visual child has an update override");
            var parameters = new List<Type>();
            foreach (ParameterInfo parameter in constructor.GetParameters()) parameters.Add(parameter.ParameterType);
            var factory = new DynamicMethod("VitaRenderOnly" + owner.Name, owner, parameters.ToArray(), owner, true);
            ILGenerator il = factory.GetILGenerator();
            for (int i = 0; i < parameters.Count; i++) il.Emit(OpCodes.Ldarg, (short) i);
            il.Emit(OpCodes.Newobj, constructor);
            il.Emit(OpCodes.Dup);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Stfld, entity.GetField("Active"));
            il.Emit(OpCodes.Ret);
            return factory;
        }

        public static IntPtr[] Build()
        {
            try
            {
                Assembly game = Assembly.Load("Celeste");
                Type spinner = game.GetType("Celeste.CrystalStaticSpinner", true);
                Type border = game.GetType("Celeste.CrystalStaticSpinner+Border", true);
                Type entity = game.GetType("Monocle.Entity", true);
                original = spinner.GetMethod("CreateSprites", All);
                RuntimeShape.RequireHash(original,
                    "31d8aa2e19b029ea99e03b142b5621d337be383ebd92159d42bbe00b2c5dab39");
                ConstructorInfo constructor = border.GetConstructor(new[] { entity, entity });
                DynamicMethod create = RenderOnlyConstructor(constructor);
                constructorRoot = create.CreateDelegate(Expression.GetFuncType(entity, entity, border));
                Type vector = entity.GetField("Position").FieldType;
                MethodInfo length = vector.GetMethod("Length");
                DynamicMethod neighborLength = null;
                if (System.IO.File.Exists("ux0:data/Celeste/crystal-neighbors.txt"))
                {
                    neighborLength = NeighborLength(vector);
                    neighborRoot = neighborLength.CreateDelegate(
                        Expression.GetDelegateType(vector.MakeByRefType(), typeof(float)));
                }
                int neighborCalls = 0;
                replacement = RuntimeIL.Rewrite(original,
                    method =>
                    {
                        if (neighborLength == null || !length.Equals(method)) return null;
                        neighborCalls++;
                        return neighborLength;
                    },
                    prefix: delegate(ILGenerator il)
                {
                    Label normal = il.DefineLabel();
                    il.Emit(OpCodes.Ldsfld, typeof(CrystalBorders).GetField("verifying", All));
                    il.Emit(OpCodes.Brfalse, normal);
                    il.Emit(OpCodes.Ldsfld, typeof(CrystalBorders).GetField("verifiedEntries", All));
                    il.Emit(OpCodes.Ldc_I4_1);
                    il.Emit(OpCodes.Add);
                    il.Emit(OpCodes.Stsfld, typeof(CrystalBorders).GetField("verifiedEntries", All));
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(normal);
                }, allowFinally: true, emitInstruction: delegate(ILGenerator il, OpCode code, object operand)
                {
                    if (code != OpCodes.Newobj || !constructor.Equals(operand)) return false;
                    il.Emit(OpCodes.Call, create);
                    return true;
                });
                if (neighborLength != null && neighborCalls != 1)
                    throw new NotSupportedException("Expected one connector distance calculation");
                root = replacement.CreateDelegate(Expression.GetActionType(spinner));
                if (neighborLength != null)
                    Console.WriteLine("crystal-neighbors: distant connector pairs skip square roots");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("crystal-borders: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object spinner = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(spinner);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(spinner, null);
                else root.DynamicInvoke(spinner);
                if (verifiedEntries != 1) throw new InvalidOperationException("Border constructor wrapper did not run");
            }
            finally { verifying = false; }
            Type entity = original.DeclaringType.BaseType;
            object child = constructorRoot.DynamicInvoke(Activator.CreateInstance(entity), null);
            object components = entity.GetProperty("Components").GetValue(child, null);
            if ((bool) entity.GetField("Active").GetValue(child) ||
                (int) components.GetType().GetProperty("Count").GetValue(components, null) != 0)
                throw new InvalidOperationException("Border child is not render-only");
            if (neighborRoot != null)
            {
                Type vector = entity.GetField("Position").FieldType;
                foreach (float x in new[] { -10000f, -24f, -23.999998f, 0f, 23.999998f, 24f, 10000f, float.NaN })
                foreach (float y in new[] { -24f, -0.01f, 0f, 0.01f, 24f })
                {
                    object delta = Activator.CreateInstance(vector, x, y);
                    float expected = (float) vector.GetMethod("Length").Invoke(delta, null);
                    float actual = (float) neighborRoot.DynamicInvoke(delta);
                    if ((expected < 24f) != (actual < 24f))
                        throw new InvalidOperationException("Connector neighbor decision changed");
                }
            }
            GC.KeepAlive(root);
            GC.KeepAlive(constructorRoot);
            GC.KeepAlive(neighborRoot);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
