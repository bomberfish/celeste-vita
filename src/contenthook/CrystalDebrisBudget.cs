// Limit decorative fragments during Reflection's dense falling cutscene.
// Crystal destruction, sound, freeze timing and ordinary bursts stay intact.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class CrystalDebrisBudget
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Func<bool> inFall;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static bool verifying, reported;
        static int entries;

        public static int Count(bool bossShatter)
        {
            if (bossShatter || !inFall()) return 8;
            if (!reported)
            {
                reported = true;
                Console.WriteLine("crystal-debris-budget: fall fragments 8 -> 6; smash timing retained");
            }
            return 6;
        }

        public static bool VerifyEntry()
        {
            if (!verifying) return false;
            entries++;
            return true;
        }

        public static DynamicMethod Generate(MethodInfo source, Func<MethodInfo, MethodInfo> calls = null)
        {
            return RuntimeIL.Rewrite(source, calls, prefix: delegate(ILGenerator il)
            {
                Label body = il.DefineLabel();
                il.Emit(OpCodes.Call, typeof(CrystalDebrisBudget).GetMethod("VerifyEntry"));
                il.Emit(OpCodes.Brfalse, body);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(body);
            }, emitInstruction: delegate(ILGenerator il, OpCode code, object operand)
            {
                // The checked method has exactly one eight-fragment burst.
                if (code != OpCodes.Ldc_I4_8) return false;
                il.Emit(OpCodes.Ldarg_1);
                il.Emit(OpCodes.Call, typeof(CrystalDebrisBudget).GetMethod("Count"));
                return true;
            });
        }

        public static IntPtr[] Build()
        {
            try
            {
                Assembly game = Assembly.Load("Celeste");
                Type spinner = game.GetType("Celeste.CrystalStaticSpinner", true);
                original = spinner.GetMethod("Destroy", All);
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != "854333acb324191d09911a11f1dee04a3d899fc4f5eba91a0b32271c46d9f7bc")
                        throw new NotSupportedException("Unrecognized crystal destruction");
                }
                Type levelType = game.GetType("Celeste.Level", true);
                Type playerType = game.GetType("Celeste.Player", true);
                Type trackerType = game.GetType("Monocle.Tracker", true);
                var level = Expression.Variable(levelType, "level");
                var player = Expression.Variable(playerType, "player");
                MethodInfo getPlayer = trackerType.GetMethod("GetEntity", Type.EmptyTypes)
                    .MakeGenericMethod(playerType);
                Expression area = Expression.Field(Expression.Field(level, "Session"), "Area");
                Expression playerFalling = Expression.AndAlso(
                    Expression.NotEqual(player, Expression.Constant(null, playerType)),
                    Expression.Equal(Expression.Property(Expression.Field(player, "StateMachine"), "State"),
                        Expression.Constant(18)));
                Expression findPlayer = Expression.Block(
                    Expression.Assign(player, Expression.Call(Expression.Property(level, "Tracker"), getPlayer)),
                    playerFalling);
                Expression reflection = Expression.AndAlso(
                    Expression.Equal(Expression.Field(area, "ID"), Expression.Constant(6)), findPlayer);
                Expression activeLevel = Expression.AndAlso(
                    Expression.NotEqual(level, Expression.Constant(null, levelType)), reflection);
                inFall = Expression.Lambda<Func<bool>>(Expression.Block(new[] { level, player },
                    Expression.Assign(level, Expression.TypeAs(Expression.Property(null,
                        game.GetType("Monocle.Engine", true).GetProperty("Scene", All)), levelType)),
                    activeLevel)).Compile();
                replacement = Generate(original);
                root = replacement.CreateDelegate(Expression.GetActionType(spinner, typeof(bool)));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("crystal-debris-budget: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object spinner = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(spinner);
            verifying = true;
            entries = 0;
            try
            {
                if (patched) original.Invoke(spinner, new object[] { false });
                else root.DynamicInvoke(spinner, false);
                if (entries != 1) throw new InvalidOperationException("Crystal budget wrapper did not run");
            }
            finally { verifying = false; }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
