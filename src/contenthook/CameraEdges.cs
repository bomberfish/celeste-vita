// Visibility tests need one transformed coordinate, not a copied matrix and
// both vector coordinates. Keep the camera's own matrix update and float order.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class CameraEdges
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static readonly string[] Names = { "Left", "Right", "Top", "Bottom" };
        static readonly string[] Hashes = {
            "61b7654f72f2a4881fde32db51b4be0bb8f3437a65a70887e370e5ab215242c6",
            "189b5b39bb0e144a62e2aef25d5f23ddf1eb6c710eed192d7e27f058ec524339",
            "cb63a1a8fe23106d2d25068650e8292cb502b5b3decafe2bd6a60991f1b35a7d",
            "606ff3cf10266ec72fd9dbdfdbc6df9f3434564dc864e76f912c2b2675905455"
        };

        static void RequireHash(MethodInfo method, string expected)
        {
            using (var sha = SHA256.Create())
            {
                string hash = BitConverter.ToString(sha.ComputeHash(method.GetMethodBody().GetILAsByteArray()))
                    .Replace("-", "").ToLowerInvariant();
                if (hash != expected)
                    throw new NotSupportedException("Unrecognized camera dependency: " + method);
            }
        }

        public static DynamicMethod Generate(Type camera, int edge)
        {
            MethodInfo source = camera.GetProperty(Names[edge]).GetGetMethod();
            RequireHash(source, Hashes[edge]);
            RequireHash(camera.GetProperty("Inverse").GetGetMethod(),
                "c9870ca746f329113bf54a237548ad389799a0bd97d7e8cbce40e1e7b3a72a12");
            FieldInfo inverse = camera.GetField("inverse", All);
            FieldInfo viewport = camera.GetField("Viewport");
            Type vector = camera.GetField("position", All).FieldType;
            RequireHash(vector.GetMethod("Transform", new[] { vector, inverse.FieldType }),
                "f043e6c7bbbbd87add43e28a75788e9ba93be59b3b6e5de4a62a80953de18b47");
            RequireHash(vector.GetMethod("op_Multiply", new[] { vector, typeof(float) }),
                "1be5e18829fd0ec9e2b31207a1cd06366babdf5f319a3db9c171efae30f65486");
            RequireHash(vector.GetProperty("Zero").GetGetMethod(),
                "89d2dd5eece669f99de10dda0e3d626343221f01ba9ae2cd8bb6c2ec3ecc241f");
            RequireHash(vector.GetProperty("UnitX").GetGetMethod(),
                "f48891b84b5c74c4a245d41dc2c8c8301d1cfed7e055a3bf2bed4fc486fd8072");
            RequireHash(vector.GetProperty("UnitY").GetGetMethod(),
                "bdf74eef4e66b47401345617835cc6200569d7422eeaf323d2aea78ecc4d8fd6");

            bool far = (edge & 1) != 0;
            bool vertical = edge >= 2;
            var result = new DynamicMethod("VitaCamera" + Names[edge], typeof(float),
                new[] { camera }, camera, true);
            ILGenerator il = result.GetILGenerator();
            Label ready = il.DefineLabel();
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, camera.GetField("changed", All));
            il.Emit(OpCodes.Brfalse, ready);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Call, camera.GetMethod("UpdateMatrices", All));
            il.MarkLabel(ready);

            LocalBuilder extent = null;
            if (far)
            {
                extent = il.DeclareLocal(typeof(float));
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldflda, viewport);
                il.Emit(OpCodes.Call, viewport.FieldType.GetProperty(vertical ? "Height" : "Width").GetGetMethod());
                il.Emit(OpCodes.Conv_R4);
                il.Emit(OpCodes.Stloc, extent);
            }

            // Retain the zero products too: rotated, singular and non-finite
            // matrices must behave exactly like Vector2.Transform.
            for (int axis = 0; axis < 2; axis++)
            {
                il.Emit(OpCodes.Ldc_R4, far && (axis == 1) == vertical ? 1f : 0f);
                if (far)
                {
                    il.Emit(OpCodes.Ldloc, extent);
                    il.Emit(OpCodes.Mul);
                }
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldflda, inverse);
                il.Emit(OpCodes.Ldfld, inverse.FieldType.GetField(
                    "M" + (axis + 1) + (vertical ? "2" : "1")));
                il.Emit(OpCodes.Mul);
                if (axis == 1)
                    il.Emit(OpCodes.Add);
            }
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldflda, inverse);
            il.Emit(OpCodes.Ldfld, inverse.FieldType.GetField(vertical ? "M42" : "M41"));
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Ret);
            return result;
        }

        internal sealed class Entry
        {
            readonly int edge;
            MethodInfo original;
            DynamicMethod replacement;
            Delegate root;
            readonly List<object> cameras = new List<object>();
            readonly List<float> expected = new List<float>();

            internal Entry(int edge) { this.edge = edge; }

            internal IntPtr[] Build()
            {
                try
                {
                    Type camera = Assembly.Load("Celeste").GetType("Monocle.Camera", true);
                    original = camera.GetProperty(Names[edge]).GetGetMethod();
                    replacement = Generate(camera, edge);
                    root = replacement.CreateDelegate(Expression.GetFuncType(camera, typeof(float)));
                    cameras.Clear();
                    expected.Clear();
                    foreach (float x in new[] { -14480.75f, -0.25f, 0f, 123.5f })
                    foreach (float angle in new[] { 0f, 0.31f })
                    {
                        object instance = Activator.CreateInstance(camera, 320, 180);
                        camera.GetProperty("X").SetValue(instance, x, null);
                        camera.GetProperty("Y").SetValue(instance, -8384.5f, null);
                        camera.GetProperty("Angle").SetValue(instance, angle, null);
                        cameras.Add(instance);
                        expected.Add((float) original.Invoke(instance, null));
                    }
                    return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
                }
                catch (Exception error)
                {
                    Console.WriteLine("camera-edges: setup failed; original retained: " + error);
                    return new IntPtr[0];
                }
            }

            internal void Verify(bool patched)
            {
                for (int i = 0; i < cameras.Count; i++)
                {
                    // Also exercise invalidation through the actual matrix update.
                    cameras[i].GetType().GetField("changed", All).SetValue(cameras[i], true);
                    float actual = (float) (patched ? original.Invoke(cameras[i], null) : root.DynamicInvoke(cameras[i]));
                    if (BitConverter.ToInt32(BitConverter.GetBytes(actual), 0) !=
                        BitConverter.ToInt32(BitConverter.GetBytes(expected[i]), 0))
                        throw new InvalidOperationException("Camera edge changed");
                }
                GC.KeepAlive(root);
            }
        }
    }

    public static class CameraLeft
    {
        static readonly CameraEdges.Entry Entry = new CameraEdges.Entry(0);
        public static IntPtr[] Build() { return Entry.Build(); }
        public static void VerifyReference() { Entry.Verify(false); }
        public static void VerifyPatched() { Entry.Verify(true); }
    }

    public static class CameraRight
    {
        static readonly CameraEdges.Entry Entry = new CameraEdges.Entry(1);
        public static IntPtr[] Build() { return Entry.Build(); }
        public static void VerifyReference() { Entry.Verify(false); }
        public static void VerifyPatched() { Entry.Verify(true); }
    }

    public static class CameraTop
    {
        static readonly CameraEdges.Entry Entry = new CameraEdges.Entry(2);
        public static IntPtr[] Build() { return Entry.Build(); }
        public static void VerifyReference() { Entry.Verify(false); }
        public static void VerifyPatched() { Entry.Verify(true); }
    }

    public static class CameraBottom
    {
        static readonly CameraEdges.Entry Entry = new CameraEdges.Entry(3);
        public static IntPtr[] Build() { return Entry.Build(); }
        public static void VerifyReference() { Entry.Verify(false); }
        public static void VerifyPatched() { Entry.Verify(true); }
    }
}
