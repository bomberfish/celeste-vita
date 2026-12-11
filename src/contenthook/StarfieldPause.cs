// Hidden starfields still need the base update to evaluate room visibility.
// Pause only their decorative star loop, and resume it when they become visible.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class StarfieldPause
    {
        static Func<object, bool> hidden;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static bool verifying, reported;
        static int verifiedEntries;

        public static bool ShouldPause(object backdrop)
        {
            bool pause = hidden(backdrop);
            if (pause && !reported)
            {
                reported = true;
                Console.WriteLine("starfield-pause: hidden star animation paused; visibility update retained");
            }
            return pause;
        }

        public static bool VerifyEntry()
        {
            if (!verifying) return false;
            verifiedEntries++;
            return true;
        }

        public static DynamicMethod Generate(MethodInfo source)
        {
            if (source.IsStatic || source.ReturnType != typeof(void) || source.GetParameters().Length != 1)
                throw new NotSupportedException("Unexpected starfield Update signature");
            Type type = source.DeclaringType;
            Type scene = source.GetParameters()[0].ParameterType;
            MethodInfo visibility = type.BaseType.GetMethod("Update", new[] { scene });
            var input = Expression.Parameter(typeof(object), "backdrop");
            hidden = Expression.Lambda<Func<object, bool>>(Expression.AndAlso(
                Expression.TypeEqual(input, type),
                Expression.Not(Expression.Field(Expression.Convert(input, type), "Visible"))), input).Compile();
            int matches = 0;
            DynamicMethod result = RuntimeIL.Rewrite(source, null, delegate(ILGenerator il)
            {
                Label body = il.DefineLabel();
                il.Emit(OpCodes.Call, typeof(StarfieldPause).GetMethod("VerifyEntry"));
                il.Emit(OpCodes.Brfalse, body);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(body);
            }, delegate(ILGenerator il, MethodInfo call)
            {
                if (call != visibility) return;
                matches++;
                Label animate = il.DefineLabel();
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(StarfieldPause).GetMethod("ShouldPause"));
                il.Emit(OpCodes.Brfalse, animate);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(animate);
            });
            if (matches != 1 || source.ReturnType != typeof(void))
                throw new NotSupportedException("Unexpected starfield visibility update");
            return result;
        }

        public static IntPtr[] Build()
        {
            try
            {
                original = Assembly.Load("Celeste").GetType("Celeste.Starfield", true).GetMethod("Update");
                using (var sha = new SHA256Managed())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != "bbb971cdbd9e0d156580a2a0734a3b3eed134ba02815288a058ec3039e872527")
                        throw new NotSupportedException("Unrecognized Starfield.Update body: " + hash);
                }
                replacement = Generate(original);
                root = replacement.CreateDelegate(Expression.GetActionType(
                    original.DeclaringType, original.GetParameters()[0].ParameterType));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("starfield-pause: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object entity = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(entity);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(entity, new object[] { null });
                else root.DynamicInvoke(entity, null);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Starfield update did not enter its wrapper");
            }
            finally { verifying = false; }
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
