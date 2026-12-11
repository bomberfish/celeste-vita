// Keep every particle step, but skip direction math once a star has reached
// the exact heading that the original update would assign again.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class BossStarfieldMath
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static bool verifying;
        static int entries;

        public static bool VerifyEntry()
        {
            if (!verifying)
                return false;
            entries++;
            return true;
        }

        static void RequireHash(MethodInfo method, string expected)
        {
            using (var sha = SHA256.Create())
            {
                string actual = BitConverter.ToString(sha.ComputeHash(method.GetMethodBody().GetILAsByteArray()))
                    .Replace("-", "").ToLowerInvariant();
                if (actual != expected)
                    throw new NotSupportedException("Unrecognized starfield method: " + method.Name);
            }
        }

        public static DynamicMethod Generate(MethodInfo source, Func<MethodInfo, MethodInfo> calls = null)
        {
            RequireHash(source, "3883b298b81a4784b05944431dd523d46d96f3ff0e0fe34e06325a6ee00774ba");
            Type calc = source.DeclaringType.Assembly.GetType("Monocle.Calc", true);
            Type vectorType = source.GetMethodBody().LocalVariables[0].LocalType;
            MethodInfo getAngle = calc.GetMethod("Angle", new[] { vectorType });
            MethodInfo getVector = calc.GetMethod("AngleToVector", new[] { typeof(float), typeof(float) });
            RequireHash(getAngle, "7068397281812902c52a679f75a45b43dac45e243c1563833d16268a879e9a52");
            RequireHash(getVector, "01bdc97648b52e2d3fd13e7fdb35cc4d24f004aa12d5aed9c0042765bb084261");
            MethodInfo approach = calc.GetMethod("AngleApproach");
            MethodInfo difference = calc.GetMethod("AngleDiff");
            RequireHash(approach, "72f1ce03a3ce7c6932d3020dadba80a43191078d0acd23ff192404e7b12f460d");
            RequireHash(difference, "563a849c914af51d9682e05ceb67a561686de7d5d1c8b2d4338f7bfd6ecf9e6c");
            FieldInfo particles = source.DeclaringType.GetField("particles", All);
            Type particle = particles.FieldType.GetElementType();
            FieldInfo direction = particle.GetField("Direction");
            MethodInfo step = source.DeclaringType.Assembly.GetType("Monocle.Engine")
                .GetProperty("DeltaTime").GetGetMethod();
            if (calls != null)
                step = calls(step) ?? step;
            LocalBuilder settled = null, threshold = null;
            return RuntimeIL.Rewrite(source, calls,
                prefix: delegate(ILGenerator il)
                {
                    Label body = il.DefineLabel();
                    il.Emit(OpCodes.Call, typeof(BossStarfieldMath).GetMethod("VerifyEntry"));
                    il.Emit(OpCodes.Brfalse, body);
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(body);
                    settled = il.DeclareLocal(vectorType);
                    threshold = il.DeclareLocal(typeof(float));
                },
                beforeInstruction: delegate(ILGenerator il, int offset, Func<int, Label> label)
                {
                    if (offset == 0x6a)
                    {
                        // Compute the destination with the game's own math. Its
                        // rounded angle can differ slightly from the target.
                        il.Emit(OpCodes.Ldloc_2);
                        il.Emit(OpCodes.Ldc_R4, 1f);
                        il.Emit(OpCodes.Call, getVector);
                        il.Emit(OpCodes.Stloc, settled);
                        il.Emit(OpCodes.Ldloc, settled);
                        il.Emit(OpCodes.Call, getAngle);
                        il.Emit(OpCodes.Ldloc_2);
                        il.Emit(OpCodes.Call, difference);
                        il.Emit(OpCodes.Call, typeof(Math).GetMethod("Abs", new[] { typeof(float) }));
                        il.Emit(OpCodes.Stloc, threshold);
                    }
                    if (offset != 0xc3)
                        return;
                    Label turning = il.DefineLabel();
                    foreach (string axis in new[] { "X", "Y" })
                    {
                        il.Emit(OpCodes.Ldarg_0);
                        il.Emit(OpCodes.Ldfld, particles);
                        il.Emit(OpCodes.Ldloc_3);
                        il.Emit(OpCodes.Ldelema, particle);
                        il.Emit(OpCodes.Ldflda, direction);
                        il.Emit(OpCodes.Ldfld, vectorType.GetField(axis));
                        il.Emit(OpCodes.Ldloca, settled);
                        il.Emit(OpCodes.Ldfld, vectorType.GetField(axis));
                        il.Emit(OpCodes.Bne_Un, turning);
                    }
                    // Only skip when AngleApproach would return the target
                    // exactly. Zero/negative/NaN steps keep the original path.
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Ldfld, particles);
                    il.Emit(OpCodes.Ldloc_3);
                    il.Emit(OpCodes.Ldelema, particle);
                    il.Emit(OpCodes.Ldfld, particle.GetField("DirectionApproach"));
                    il.Emit(OpCodes.Call, step);
                    il.Emit(OpCodes.Mul);
                    il.Emit(OpCodes.Ldloc, threshold);
                    il.Emit(OpCodes.Ble_Un, turning);
                    il.Emit(OpCodes.Br, label(0x119));
                    il.MarkLabel(turning);
                });
        }

        public static IntPtr[] Build()
        {
            try
            {
                original = Assembly.Load("Celeste").GetType("Celeste.FinalBossStarfield", true)
                    .GetMethod("Update");
                replacement = Generate(original);
                root = replacement.CreateDelegate(Expression.GetActionType(
                    original.DeclaringType, original.GetParameters()[0].ParameterType));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("boss-starfield-math: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object backdrop = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(backdrop);
            verifying = true;
            entries = 0;
            try
            {
                if (patched)
                    original.Invoke(backdrop, new object[] { null });
                else
                    root.DynamicInvoke(backdrop, null);
                if (entries != 1)
                    throw new InvalidOperationException("Starfield math wrapper did not run");
            }
            finally
            {
                verifying = false;
            }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
