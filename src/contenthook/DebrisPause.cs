// Stationary debris outside the camera needs no decorative animation. Moving
// debris and player/explosion responses retain their original updates.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class DebrisPause
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Func<object, bool> canPause;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static bool verifying, reported;
        static int verifiedEntries;

        public static bool Pause(object debris)
        {
            if (verifying)
            {
                verifiedEntries++;
                return true;
            }
            bool pause = canPause(debris);
            if (pause && !reported)
            {
                reported = true;
                Console.WriteLine("debris-pause: stationary offscreen animation paused; movement retained");
            }
            return pause;
        }

        static Expression AllOf(params Expression[] tests)
        {
            Expression result = Expression.Constant(true);
            foreach (Expression test in tests)
                result = Expression.AndAlso(result, test);
            return result;
        }

        public static DynamicMethod Generate(MethodInfo source)
        {
            Type type = source.DeclaringType;
            Type level = type.Assembly.GetType("Celeste.Level", true);
            Type imageType = type.Assembly.GetType("Monocle.Image", true);
            Type sineType = type.Assembly.GetType("Monocle.SineWave", true);
            Type playerCollider = type.Assembly.GetType("Celeste.PlayerCollider", true);
            var input = Expression.Parameter(typeof(object), "input");
            var scene = Expression.Variable(level, "level");
            Expression debris = Expression.Convert(input, type);
            Func<string, Expression> field = name => Expression.Field(debris, type.GetField(name, All));
            Func<Expression, string, Expression> axis = (vector, name) => Expression.Field(vector, name);
            Expression position = field("Position"), start = field("start"), push = field("pushOut");
            Expression image = field("image"), sine = field("sine");
            Expression components = Expression.Property(debris, "Components");
            Expression camera = Expression.Field(scene, "Camera");
            Func<string, Expression> cam = name => Expression.Property(camera, name);

            Expression stationary = AllOf(
                Expression.Equal(axis(position, "X"), axis(start, "X")),
                Expression.Equal(axis(position, "Y"), axis(start, "Y")),
                Expression.Equal(axis(push, "X"), Expression.Constant(0f)),
                Expression.Equal(axis(push, "Y"), Expression.Constant(0f)),
                Expression.Equal(field("accelMult"), Expression.Constant(1f)));
            // The 8px image can rotate and bob; keep a 24px margin around its centre.
            Expression outside = Expression.OrElse(Expression.OrElse(
                Expression.LessThan(axis(position, "X"), Expression.Subtract(cam("X"), Expression.Constant(24f))),
                Expression.GreaterThan(axis(position, "X"), Expression.Add(cam("X"), Expression.Constant(344f)))),
                Expression.OrElse(
                    Expression.LessThan(axis(position, "Y"), Expression.Subtract(cam("Y"), Expression.Constant(24f))),
                    Expression.GreaterThan(axis(position, "Y"), Expression.Add(cam("Y"), Expression.Constant(204f)))));

            Func<int, Expression> item = index => Expression.MakeIndex(components,
                components.Type.GetProperty("Item"), new[] { Expression.Constant(index) });
            Expression ordinaryComponents = AllOf(
                Expression.Equal(Expression.Property(components, "Count"), Expression.Constant(3)),
                Expression.Equal(Expression.Convert(Expression.Property(components, "LockMode"), typeof(int)),
                    Expression.Constant(0)),
                Expression.Equal(Expression.Property(Expression.Field(components, "toAdd"), "Count"), Expression.Constant(0)),
                Expression.Equal(Expression.Property(Expression.Field(components, "toRemove"), "Count"), Expression.Constant(0)),
                Expression.TypeEqual(image, imageType), Expression.TypeEqual(sine, sineType),
                Expression.ReferenceEqual(item(0), image), Expression.ReferenceEqual(item(1), sine),
                Expression.TypeEqual(item(2), playerCollider),
                Expression.Equal(Expression.Field(sine, "OnUpdate"), Expression.Constant(null, typeof(Action<float>))));

            Expression supported = AllOf(Expression.TypeEqual(input, type), stationary,
                Expression.NotEqual(scene, Expression.Constant(null, level)),
                Expression.NotEqual(camera, Expression.Constant(null, camera.Type)),
                Expression.Equal(cam("Zoom"), Expression.Constant(1f)),
                Expression.Equal(cam("Angle"), Expression.Constant(0f)), outside, ordinaryComponents);
            canPause = Expression.Lambda<Func<object, bool>>(Expression.Block(new[] { scene },
                Expression.Assign(scene, Expression.TypeAs(Expression.Property(debris, "Scene"), level)),
                supported), input).Compile();

            return RuntimeIL.Rewrite(source, null, delegate(ILGenerator il)
            {
                Label update = il.DefineLabel();
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(DebrisPause).GetMethod("Pause"));
                il.Emit(OpCodes.Brfalse, update);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(update);
            });
        }

        public static string SourceHash(Assembly game)
        {
            Type sine = game.GetType("Monocle.SineWave", true);
            MethodInfo[] methods = {
                game.GetType("Celeste.FloatingDebris", true).GetMethod("Update"),
                game.GetType("Monocle.Entity", true).GetMethod("Update"),
                game.GetType("Monocle.ComponentList", true).GetMethod("Update", All),
                game.GetType("Monocle.Component", true).GetMethod("Update"),
                sine.GetMethod("Update"), sine.GetProperty("Counter").GetSetMethod()
            };
            var bytes = new List<byte>();
            foreach (MethodInfo method in methods)
            {
                byte[] body = method.GetMethodBody().GetILAsByteArray();
                bytes.AddRange(BitConverter.GetBytes(body.Length));
                bytes.AddRange(body);
            }
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(bytes.ToArray())).Replace("-", "").ToLowerInvariant();
        }

        public static IntPtr[] Build()
        {
            try
            {
                Assembly game = Assembly.Load("Celeste");
                if (SourceHash(game) != "9c39e36b2b202353bb83f71de80f9a35ad75d89c16eca7b2d5347d007327706f")
                    throw new NotSupportedException("Unrecognized debris/component updates");
                original = game.GetType("Celeste.FloatingDebris", true).GetMethod("Update");
                replacement = Generate(original);
                root = replacement.CreateDelegate(Expression.GetActionType(original.DeclaringType));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("debris-pause: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object debris = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(debris);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(debris, null);
                else root.DynamicInvoke(debris);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Debris update did not enter its wrapper");
            }
            finally { verifying = false; }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
