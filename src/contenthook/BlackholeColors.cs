// Keep the black hole's colour tables while their inputs stay unchanged. The
// original update still advances particles, strength, wind, shake and timing.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class BlackholeColors
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;

        sealed class Inputs
        {
            public float Strength { get; set; }
            public float Fade { get; set; }
            public object Mild { get; set; }
            public object Wild { get; set; }
            public object Colors { get; set; }
            public object Black { get; set; }
            public object Transparent { get; set; }
            public uint Mild0 { get; set; }
            public uint Mild1 { get; set; }
            public uint Mild2 { get; set; }
            public uint Wild0 { get; set; }
            public uint Wild1 { get; set; }
            public uint Wild2 { get; set; }
        }

        static readonly ConditionalWeakTable<object, Inputs> cache =
            new ConditionalWeakTable<object, Inputs>();
        static Type backdropType;
        static Func<object, Inputs> readInputs;
        static Func<object, bool> cacheable;
        static Func<object, Inputs, bool> unchanged;
        static Action<object, Inputs> remember;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static bool verifying, reported;
        static int verifiedEntries;

        public static bool NeedColors(bool interval, object backdrop)
        {
            if (!interval || backdrop.GetType() != backdropType || !cacheable(backdrop))
                return interval;

            Inputs inputs;
            if (!cache.TryGetValue(backdrop, out inputs))
            {
                cache.Add(backdrop, readInputs(backdrop));
                return true;
            }
            if (!unchanged(backdrop, inputs))
            {
                remember(backdrop, inputs);
                return true;
            }
            if (!reported)
            {
                reported = true;
                Console.WriteLine("blackhole-colors: unchanged colour tables reused; animation retained");
            }
            return false;
        }

        public static bool VerifyEntry()
        {
            if (!verifying)
                return false;
            verifiedEntries++;
            return true;
        }

        public static DynamicMethod Generate(MethodInfo source)
        {
            backdropType = source.DeclaringType;
            Type scene = source.GetParameters()[0].ParameterType;
            MethodInfo interval = scene.GetMethod("OnInterval", new[] { typeof(float) });
            var input = Expression.Parameter(typeof(object), "backdrop");
            var state = Expression.Parameter(typeof(Inputs), "inputs");
            Expression backdrop = Expression.Convert(input, backdropType);
            var writes = new System.Collections.Generic.List<Expression>();
            Expression equal = Expression.Constant(true);
            string[] fields = { "StrengthMultiplier", "FadeAlphaMultiplier", "colorsMild", "colorsWild",
                                "colorsLerp", "colorsLerpBlack", "colorsLerpTransparent" };
            string[] saved = { "Strength", "Fade", "Mild", "Wild", "Colors", "Black", "Transparent" };
            for (int i = 0; i < fields.Length; i++)
            {
                Expression current = Expression.Field(backdrop, backdropType.GetField(fields[i], All));
                Expression previous = Expression.Property(state, saved[i]);
                if (current.Type != previous.Type)
                    current = Expression.Convert(current, previous.Type);
                equal = Expression.AndAlso(equal, Expression.Equal(current, previous));
                writes.Add(Expression.Assign(previous, current));
            }
            Expression supported = Expression.Constant(true);
            foreach (string palette in new[] { "Mild", "Wild" })
            {
                Expression colors = Expression.Field(backdrop, backdropType.GetField("colors" + palette, All));
                supported = Expression.AndAlso(supported, Expression.AndAlso(
                    Expression.NotEqual(colors, Expression.Constant(null, colors.Type)),
                    Expression.Equal(Expression.ArrayLength(colors), Expression.Constant(3))));
                for (int i = 0; i < 3; i++)
                {
                    Expression current = Expression.Property(
                        Expression.ArrayIndex(colors, Expression.Constant(i)), "PackedValue");
                    Expression previous = Expression.Property(state, palette + i);
                    equal = Expression.AndAlso(equal, Expression.Equal(current, previous));
                    writes.Add(Expression.Assign(previous, current));
                }
            }
            cacheable = Expression.Lambda<Func<object, bool>>(supported, input).Compile();
            unchanged = Expression.Lambda<Func<object, Inputs, bool>>(equal, input, state).Compile();
            writes.Add(Expression.Empty());
            remember = Expression.Lambda<Action<object, Inputs>>(
                Expression.Block(writes), input, state).Compile();
            readInputs = delegate(object value)
            {
                var inputs = new Inputs();
                remember(value, inputs);
                return inputs;
            };

            int intervals = 0;
            DynamicMethod method = RuntimeIL.Rewrite(source, null, delegate(ILGenerator il)
            {
                Label update = il.DefineLabel();
                il.Emit(OpCodes.Call, typeof(BlackholeColors).GetMethod("VerifyEntry"));
                il.Emit(OpCodes.Brfalse, update);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(update);
            }, delegate(ILGenerator il, MethodInfo call)
            {
                if (call != interval)
                    return;
                // The supported body's first timer gates only the colour loop.
                // Leave the second timer, which consumes random shake, intact.
                if (++intervals != 1)
                    return;
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(BlackholeColors).GetMethod("NeedColors"));
            });
            if (intervals != 2)
                throw new NotSupportedException("Unexpected black hole timer count: " + intervals);
            return method;
        }

        public static IntPtr[] Build()
        {
            try
            {
                original = Assembly.Load("Celeste").GetType("Celeste.BlackholeBG", true).GetMethod("Update");
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != "d88141a7fb2b8e87733cb715b006f273cb26cab85e09c2e53350e5bfd21540c9")
                        throw new NotSupportedException("Unrecognized black hole update");
                }
                replacement = Generate(original);
                root = replacement.CreateDelegate(Expression.GetActionType(original.DeclaringType,
                    original.GetParameters()[0].ParameterType));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("blackhole-colors: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object backdrop = FormatterServices.GetUninitializedObject(original.DeclaringType);
            GC.SuppressFinalize(backdrop);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(backdrop, new object[] { null });
                else root.DynamicInvoke(backdrop, null);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Black hole update did not enter its wrapper");
            }
            finally { verifying = false; }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
