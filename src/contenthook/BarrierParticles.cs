// Pause decorative barrier particles while their whole rectangle is off screen.
// The original update still handles flashing, solidification and platform motion.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class BarrierParticles
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Func<object, bool> outsideView;
        static bool skip, verifying, reported;
        static int verifiedEntries;
        static MethodInfo original;
        static DynamicMethod replacement, countWrapper;
        static Delegate root;

        public static bool Begin(object barrier)
        {
            if (verifying)
            {
                verifiedEntries++;
                return true;
            }
            skip = outsideView(barrier);
            if (skip && !reported)
            {
                reported = true;
                Console.WriteLine("barrier-cull: off-screen particle loop skipped; physical update retained");
            }
            return false;
        }

        public static DynamicMethod Generate(MethodInfo source)
        {
            if (source.Name != "Update" || source.IsStatic || source.ReturnType != typeof(void) ||
                source.GetParameters().Length != 0)
                throw new NotSupportedException("Unexpected barrier Update signature");
            Type barrier = source.DeclaringType;
            Type level = barrier.Assembly.GetType("Celeste.Level", true);
            var input = Expression.Parameter(typeof(object), "input");
            var entity = Expression.Variable(barrier, "barrier");
            var scene = Expression.Variable(level, "level");
            Expression camera = Expression.Field(scene, "Camera");
            Func<string, Expression> edge = name => Expression.Property(entity, name);
            Func<string, Expression> cam = name => Expression.Property(camera, name);
            Expression margin = Expression.Constant(16f);
            Expression outsideX = Expression.OrElse(
                Expression.LessThan(edge("Right"), Expression.Subtract(cam("X"), margin)),
                Expression.GreaterThan(edge("Left"), Expression.Add(cam("X"), Expression.Constant(336f))));
            Expression outsideY = Expression.OrElse(
                Expression.LessThan(edge("Bottom"), Expression.Subtract(cam("Y"), margin)),
                Expression.GreaterThan(edge("Top"), Expression.Add(cam("Y"), Expression.Constant(196f))));
            Expression standardCamera = Expression.AndAlso(
                Expression.Equal(cam("Zoom"), Expression.Constant(1f)),
                Expression.Equal(cam("Angle"), Expression.Constant(0f)));
            Expression supported = Expression.AndAlso(Expression.TypeEqual(input, barrier),
                Expression.AndAlso(Expression.NotEqual(scene, Expression.Constant(null, level)),
                    Expression.AndAlso(Expression.NotEqual(camera, Expression.Constant(null, camera.Type)),
                        standardCamera)));
            outsideView = Expression.Lambda<Func<object, bool>>(Expression.Block(new[] { entity, scene },
                Expression.Assign(entity, Expression.Convert(input, barrier)),
                Expression.Assign(scene, Expression.TypeAs(Expression.Property(entity, "Scene"), level)),
                Expression.AndAlso(supported, Expression.OrElse(outsideX, outsideY))), input).Compile();

            FieldInfo particles = barrier.GetField("particles", All);
            Type list = particles.FieldType;
            if (!list.IsGenericType || list.GetGenericTypeDefinition() != typeof(List<>) ||
                list.GetGenericArguments()[0].FullName != "Microsoft.Xna.Framework.Vector2")
                throw new NotSupportedException("Unexpected barrier particle list");
            MethodInfo count = list.GetProperty("Count").GetGetMethod();
            countWrapper = new DynamicMethod("VitaBarrierParticleCount", typeof(int), new[] { list }, barrier, true);
            ILGenerator wrapper = countWrapper.GetILGenerator();
            Label visible = wrapper.DefineLabel();
            wrapper.Emit(OpCodes.Ldsfld, typeof(BarrierParticles).GetField("skip", All));
            wrapper.Emit(OpCodes.Brfalse, visible);
            wrapper.Emit(OpCodes.Ldc_I4_0);
            wrapper.Emit(OpCodes.Ret);
            wrapper.MarkLabel(visible);
            wrapper.Emit(OpCodes.Ldarg_0);
            wrapper.Emit(OpCodes.Call, count);
            wrapper.Emit(OpCodes.Ret);
            int matches = 0;
            DynamicMethod result = RuntimeIL.Rewrite(source, delegate(MethodInfo call)
            {
                if (call != count)
                    return null;
                matches++;
                return countWrapper;
            }, delegate(ILGenerator il)
            {
                Label update = il.DefineLabel();
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(BarrierParticles).GetMethod("Begin"));
                il.Emit(OpCodes.Brfalse, update);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(update);
            });
            if (matches != 1)
                throw new NotSupportedException("Unexpected barrier particle loop count: " + matches);
            return result;
        }

        public static IntPtr[] Build()
        {
            try
            {
                original = Assembly.Load("Celeste").GetType("Celeste.SeekerBarrier", true)
                    .GetMethod("Update", Type.EmptyTypes);
                // This body has one List<Vector2>.Count, used by the decorative
                // loop. A different game build must establish that again.
                using (var sha = new SHA256Managed())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != "70dde8e93b9c1c7227773125ba1f555d653b6647081b8e5ad1e43e401aaed10d")
                        throw new NotSupportedException("Unrecognized barrier Update body");
                }
                replacement = Generate(original);
                root = replacement.CreateDelegate(Expression.GetActionType(original.DeclaringType));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("barrier-cull: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object barrier = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(barrier);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(barrier, null);
                else root.DynamicInvoke(barrier);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Barrier update did not enter the generated wrapper");
            }
            finally { verifying = false; }
            GC.KeepAlive(countWrapper);
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
