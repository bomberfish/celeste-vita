// Clutter's bobbing and weight response only move its image; separate solids
// handle collision. Pause that decoration outside the camera and omit its draw.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class ClutterCull
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Func<object, bool> outside;
        static bool verifying;
        static int verifiedEntries;

        static Expression Field(Expression value, string name)
        {
            return Expression.Field(value, value.Type.GetField(name, All));
        }

        static Expression And(params Expression[] tests)
        {
            Expression result = tests[0];
            for (int i = 1; i < tests.Length; i++)
                result = Expression.AndAlso(result, tests[i]);
            return result;
        }

        static void Bind(Assembly game)
        {
            if (outside != null)
                return;
            Type blockType = game.GetType("Celeste.ClutterBlock", true);
            Type imageType = game.GetType("Monocle.Image", true);
            Type levelType = game.GetType("Celeste.Level", true);
            Type cameraType = game.GetType("Monocle.Camera", true);
            Type textureType = game.GetType("Monocle.MTexture", true);
            var input = Expression.Parameter(typeof(object), "input");
            var block = Expression.Variable(blockType, "block");
            var level = Expression.Variable(levelType, "level");
            var camera = Expression.Variable(cameraType, "camera");
            var image = Expression.Variable(imageType, "image");
            var texture = Expression.Variable(textureType, "texture");
            var left = Expression.Variable(typeof(float), "left");
            var top = Expression.Variable(typeof(float), "top");
            LabelTarget result = Expression.Label(typeof(bool));
            Func<float, Expression> number = value => Expression.Constant(value);
            Func<Expression, Expression> nonnull = value =>
                Expression.NotEqual(value, Expression.Constant(null, value.Type));
            Func<Expression, string, Expression> axis = (value, name) => Field(value, name);

            Expression position = Field(block, "Position");
            Expression imagePosition = Field(image, "Position");
            Expression origin = Field(image, "Origin");
            Expression offset = Expression.Property(texture, "DrawOffset");
            Expression clip = Expression.Property(texture, "ClipRect");
            Expression camPosition = Field(camera, "position");
            Expression components = Expression.Property(block, "Components");
            Expression values = Field(components, "components");
            Expression scale = Field(image, "Scale");
            Expression zoom = Field(camera, "zoom");
            Expression camOrigin = Field(camera, "origin");
            Expression viewport = Field(camera, "Viewport");
            Expression width = Field(clip, "Width");
            Expression height = Field(clip, "Height");

            Expression offscreen = Expression.OrElse(Expression.OrElse(
                Expression.LessThan(Expression.Add(left, Expression.Convert(width, typeof(float))),
                    Expression.Subtract(axis(camPosition, "X"), number(16f))),
                Expression.GreaterThan(left, Expression.Add(axis(camPosition, "X"), number(336f)))),
                Expression.OrElse(
                    Expression.LessThan(Expression.Add(top, Expression.Convert(height, typeof(float))),
                        Expression.Subtract(axis(camPosition, "Y"), number(16f))),
                    Expression.GreaterThan(top, Expression.Add(axis(camPosition, "Y"), number(196f)))));

            // Extra components or queued lifecycle changes retain the normal
            // render path. Camera transforms and unusual image transforms do too.
            Expression supported = And(
                Expression.TypeEqual(image, imageType),
                Expression.ReferenceEqual(Expression.Property(image, "Entity"), block),
                Expression.Equal(Field(image, "Rotation"), number(0f)),
                Expression.Equal(axis(scale, "X"), number(1f)),
                Expression.Equal(axis(scale, "Y"), number(1f)),
                Expression.GreaterThan(width, Expression.Constant(0)),
                Expression.GreaterThan(height, Expression.Constant(0)),
                Expression.Equal(Field(camera, "angle"), number(0f)),
                Expression.Equal(axis(zoom, "X"), number(1f)),
                Expression.Equal(axis(zoom, "Y"), number(1f)),
                Expression.Equal(axis(camOrigin, "X"), number(0f)),
                Expression.Equal(axis(camOrigin, "Y"), number(0f)),
                Expression.Equal(Expression.Property(viewport, "Width"), Expression.Constant(320)),
                Expression.Equal(Expression.Property(viewport, "Height"), Expression.Constant(180)),
                Expression.Equal(Expression.Property(values, "Count"), Expression.Constant(1)),
                Expression.ReferenceEqual(Expression.MakeIndex(values, values.Type.GetProperty("Item"),
                    new[] { Expression.Constant(0) }), image),
                Expression.Equal(Expression.Convert(Expression.Property(components, "LockMode"), typeof(int)),
                    Expression.Constant(0)),
                Expression.Equal(Expression.Property(Field(components, "toAdd"), "Count"), Expression.Constant(0)),
                Expression.Equal(Expression.Property(Field(components, "toRemove"), "Count"), Expression.Constant(0)));

            outside = Expression.Lambda<Func<object, bool>>(Expression.Block(
                new[] { block, level, camera, image, texture, left, top },
                Expression.IfThen(Expression.Not(Expression.TypeEqual(input, blockType)),
                    Expression.Return(result, Expression.Constant(false))),
                Expression.Assign(block, Expression.Convert(input, blockType)),
                Expression.Assign(level, Expression.TypeAs(Expression.Property(block, "Scene"), levelType)),
                Expression.IfThen(Expression.Not(nonnull(level)),
                    Expression.Return(result, Expression.Constant(false))),
                Expression.Assign(camera, Field(level, "Camera")),
                Expression.Assign(image, Field(block, "Image")),
                Expression.IfThen(Expression.Not(And(nonnull(camera), nonnull(image))),
                    Expression.Return(result, Expression.Constant(false))),
                Expression.Assign(texture, Field(image, "Texture")),
                Expression.IfThen(Expression.Not(nonnull(texture)),
                    Expression.Return(result, Expression.Constant(false))),
                Expression.Assign(left, Expression.Subtract(
                    Expression.Add(axis(position, "X"), axis(imagePosition, "X")),
                    Expression.Subtract(axis(origin, "X"), axis(offset, "X")))),
                Expression.Assign(top, Expression.Subtract(
                    Expression.Add(axis(position, "Y"), axis(imagePosition, "Y")),
                    Expression.Subtract(axis(origin, "Y"), axis(offset, "Y")))),
                Expression.Label(result, Expression.AndAlso(offscreen, supported))), input).Compile();
        }

        public static bool Outside(object block)
        {
            return outside(block);
        }

        public static bool VerifyEntry()
        {
            if (!verifying)
                return false;
            verifiedEntries++;
            return true;
        }

        public static DynamicMethod Generate(MethodInfo source, bool cull = true, bool contact = false)
        {
            bool render = source.Name == "Render";
            string expected = render
                ? "62a73157e6af2ed882b519e59307990b826d5bf942919b7d88a0683656a5f82c"
                : "b2fe1126da8bd26a050cc551e2beca133c3a555668f0ef4911785a6a2f42d6e5";
            using (var sha = SHA256.Create())
            {
                string hash = BitConverter.ToString(sha.ComputeHash(
                    source.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant();
                if (hash != expected || source.DeclaringType.FullName !=
                    (render ? "Monocle.Entity" : "Celeste.ClutterBlock"))
                    throw new NotSupportedException("Unrecognized clutter path");
            }
            if (cull)
                Bind(source.DeclaringType.Assembly);
            return RuntimeIL.Rewrite(source, null, delegate(ILGenerator il)
            {
                Label run = il.DefineLabel();
                il.Emit(OpCodes.Ldsfld, typeof(ClutterCull).GetField("verifying", All));
                il.Emit(OpCodes.Brfalse, run);
                il.Emit(OpCodes.Call, typeof(ClutterCull).GetMethod("VerifyEntry"));
                il.Emit(OpCodes.Pop);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(run);
            }, null, delegate(ILGenerator il, int offset, Func<int, Label> label)
            {
                // Update's base component work and grounded check precede 0x11.
                if (offset != (render ? 0 : 0x11))
                    return;
                if (cull)
                {
                    Label run = il.DefineLabel();
                    if (render)
                    {
                        // Entity.Render is shared by other chapters. Reject
                        // their non-clutter entities before calling the helper.
                        il.Emit(OpCodes.Ldarg_0);
                        il.Emit(OpCodes.Isinst, source.DeclaringType.Assembly.GetType("Celeste.ClutterBlock", true));
                        il.Emit(OpCodes.Brfalse, run);
                    }
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Call, typeof(ClutterCull).GetMethod("Outside"));
                    il.Emit(OpCodes.Brfalse, run);
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(run);
                }
                if (contact && !render)
                {
                    // Enclosed pieces cannot touch the player. Keep their full
                    // animation and WeightDown propagation from exposed pieces.
                    Label exposed = il.DefineLabel();
                    foreach (string side in new[] { "TopSideOpen", "LeftSideOpen", "RightSideOpen" })
                    {
                        il.Emit(OpCodes.Ldarg_0);
                        il.Emit(OpCodes.Ldfld, source.DeclaringType.GetField(side));
                        il.Emit(OpCodes.Brtrue, exposed);
                    }
                    il.Emit(OpCodes.Br, label(0x151));
                    il.MarkLabel(exposed);
                }
            });
        }

        internal sealed class Entry
        {
            readonly bool render;
            MethodInfo original;
            DynamicMethod replacement;
            Delegate root;
            object fixture;

            internal Entry(bool render) { this.render = render; }

            internal IntPtr[] Build()
            {
                try
                {
                    Assembly game = Assembly.Load("Celeste");
                    Type type = game.GetType(render ? "Monocle.Entity" : "Celeste.ClutterBlock", true);
                    original = type.GetMethod(render ? "Render" : "Update");
                    replacement = Generate(original,
                        System.IO.File.Exists("ux0:data/Celeste/clutter-cull.txt"),
                        !render && System.IO.File.Exists("ux0:data/Celeste/clutter-contact.txt"));
                    root = replacement.CreateDelegate(Expression.GetActionType(type));
                    fixture = FormatterServices.GetUninitializedObject(type);
                    GC.SuppressFinalize(fixture);
                    return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
                }
                catch (Exception error)
                {
                    Console.WriteLine("clutter-cull: setup failed; original retained: " + error);
                    return new IntPtr[0];
                }
            }

            internal void Verify(bool patched)
            {
                verifying = true;
                verifiedEntries = 0;
                try
                {
                    if (patched) original.Invoke(fixture, null);
                    else root.DynamicInvoke(fixture);
                    if (verifiedEntries != 1)
                        throw new InvalidOperationException("Clutter entry check failed");
                }
                finally
                {
                    verifying = false;
                }
                GC.KeepAlive(root);
            }
        }
    }

    public static class ClutterCullUpdate
    {
        static readonly ClutterCull.Entry entry = new ClutterCull.Entry(false);
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }

    public static class ClutterCullRender
    {
        static readonly ClutterCull.Entry entry = new ClutterCull.Entry(true);
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }
}
