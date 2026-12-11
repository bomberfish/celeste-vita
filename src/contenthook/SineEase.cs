// Floating blocks repeatedly evaluate the same easing endpoints. Cache their
// exact runtime results; other inputs execute the supplied easing method.
using System;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class SineEase
    {
        static float zero, one;
        static Delegate original, replacement;
        static DynamicMethod method;

        public static bool Install()
        {
            FieldInfo field = null;
            try
            {
                field = Assembly.Load("Celeste").GetType("Monocle.Ease", true).GetField("SineInOut");
                original = (Delegate) field.GetValue(null);
                MethodInfo source = original.Method;
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(source.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != "e57d334b3fe5d13b896e2110f1ea34ea544ec863761d148f8e62f9eaaf6842ad" ||
                        source.IsStatic || source.ReturnType != typeof(float) ||
                        source.GetParameters().Length != 1 || source.GetParameters()[0].ParameterType != typeof(float))
                        throw new NotSupportedException("Unrecognized sine easing method");
                }

                zero = (float) original.DynamicInvoke(0f);
                one = (float) original.DynamicInvoke(1f);
                if (float.IsNaN(zero) || float.IsNaN(one))
                    throw new InvalidOperationException("Invalid sine easing endpoints");
                method = RuntimeIL.Rewrite(source, null, delegate(ILGenerator il)
                {
                    Label checkOne = il.DefineLabel();
                    Label body = il.DefineLabel();
                    il.Emit(OpCodes.Ldarg_1);
                    il.Emit(OpCodes.Ldc_R4, 0f);
                    il.Emit(OpCodes.Bne_Un, checkOne);
                    il.Emit(OpCodes.Ldsfld, typeof(SineEase).GetField("zero", BindingFlags.Static | BindingFlags.NonPublic));
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(checkOne);
                    il.Emit(OpCodes.Ldarg_1);
                    il.Emit(OpCodes.Ldc_R4, 1f);
                    il.Emit(OpCodes.Bne_Un, body);
                    il.Emit(OpCodes.Ldsfld, typeof(SineEase).GetField("one", BindingFlags.Static | BindingFlags.NonPublic));
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(body);
                });
                replacement = method.CreateDelegate(original.GetType(), original.Target);
                foreach (float input in new[] { -0f, 0f, 1f, -1f, 0.25f, 0.5f, 0.75f, 2f, float.NaN })
                {
                    byte[] expected = BitConverter.GetBytes((float) original.DynamicInvoke(input));
                    byte[] actual = BitConverter.GetBytes((float) replacement.DynamicInvoke(input));
                    if (BitConverter.ToInt32(expected, 0) != BitConverter.ToInt32(actual, 0))
                        throw new InvalidOperationException("Sine easing result changed");
                }
                field.SetValue(null, replacement);
                if (!ReferenceEquals(field.GetValue(null), replacement))
                    throw new InvalidOperationException("Sine easing delegate did not install");
                return true;
            }
            catch (Exception error)
            {
                if (field != null && original != null)
                    field.SetValue(null, original);
                Console.WriteLine("sine-ease: setup failed; original retained: " + error);
                return false;
            }
        }
    }
}
