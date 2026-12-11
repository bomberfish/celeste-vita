// Hoist each flag's shared wind calculations out of its per-column update.
// Keep the original float operation order and component updates. Game types
// are resolved at runtime; the port does not reference the game assembly.

using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;

namespace CelesteVita
{
    public static class FlagFast
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Action<object> update;
        static Delegate root;
        static MethodInfo source;
        static DynamicMethod replacement;

        public static void Update(object flag)
        {
            update(flag);
        }

        static Expression F(Expression value, string name)
        {
            return Expression.Field(value, name);
        }

        static Expression C(float value)
        {
            return Expression.Constant(value);
        }

        static Expression Sin(Expression value)
        {
            // The game's helper subtracts in float before calling double Sin.
            return Expression.Convert(Expression.Call(typeof(Math).GetMethod("Sin"),
                Expression.Convert(Expression.Subtract(C(0f), value), typeof(double))),
                typeof(float));
        }

        public static DynamicMethod Generate(MethodInfo original)
        {
            Type flagType = original.DeclaringType;
            if (flagType.FullName != "Celeste.CliffsideWindFlag" ||
                original.Name != "Update" || original.GetParameters().Length != 0)
            {
                throw new InvalidOperationException("Unsupported flag update");
            }

            Assembly game = flagType.Assembly;
            Type levelType = game.GetType("Celeste.Level", true);
            Type calc = game.GetType("Monocle.Calc", true);
            Type engine = game.GetType("Monocle.Engine", true);
            Type segmentsType = flagType.GetField("segments", All).FieldType;
            var input = Expression.Parameter(typeof(object), "input");
            var flag = Expression.Variable(flagType, "flag");
            var segments = Expression.Variable(segmentsType, "segments");
            var segment = Expression.Variable(segmentsType.GetElementType(), "segment");
            var wind = Expression.Variable(typeof(float), "wind");
            var randomFactor = Expression.Variable(typeof(float), "randomFactor");
            var stretch = Expression.Variable(typeof(float), "stretch");
            var oscillation = Expression.Variable(typeof(float), "oscillation");
            var ceiling = Expression.Variable(typeof(float), "ceiling");
            var droop = Expression.Variable(typeof(float), "droop");
            var step = Expression.Variable(typeof(float), "step");
            var ratio = Expression.Variable(typeof(float), "ratio");
            var targetX = Expression.Variable(typeof(float), "targetX");
            var targetY = Expression.Variable(typeof(float), "targetY");
            var index = Expression.Variable(typeof(int), "index");
            Expression i = Expression.Convert(index, typeof(float));
            Expression dt = Expression.Property(null, engine.GetProperty("DeltaTime", All));
            Expression sine = F(flag, "sine");
            Expression level = Expression.Convert(Expression.Property(flag, "Scene"), levelType);

            var body = new List<Expression> {
                Expression.Assign(flag, Expression.Convert(input, flagType)),
                Expression.Assign(wind, Expression.Call(flag,
                    flagType.GetProperty("wind", All).GetGetMethod(true))),
                Expression.IfThen(Expression.NotEqual(wind, C(0f)),
                    Expression.Assign(F(flag, "sign"), Expression.Call(
                        typeof(Math).GetMethod("Sign", new[] { typeof(float) }),
                        F(F(level, "Wind"), "X")))),
                Expression.Assign(randomFactor,
                    Expression.Add(C(0.8f), Expression.Multiply(F(flag, "random"), C(0.2f)))),
                Expression.AddAssign(sine, Expression.Multiply(Expression.Multiply(dt,
                    Expression.Add(C(4f), Expression.Multiply(wind, C(4f)))), randomFactor)),
                Expression.Assign(segments, F(flag, "segments")),
                Expression.Assign(stretch, Expression.Add(C(0.2f), Expression.Multiply(
                    Expression.Multiply(wind, C(0.8f)), randomFactor))),
                Expression.Assign(oscillation,
                    Expression.Add(C(0.9f), Expression.Multiply(Sin(sine), C(0.1f)))),
                Expression.Assign(ceiling, Expression.Convert(Expression.Call(
                    typeof(Math).GetMethod("Ceiling", new[] { typeof(double) }),
                    Expression.Convert(wind, typeof(double))), typeof(float))),
                Expression.Assign(droop, Expression.Call(
                    typeof(Math).GetMethod("Max", new[] { typeof(float), typeof(float) }),
                    C(0.1f), Expression.Subtract(C(1f), wind))),
                Expression.Assign(step, Expression.Multiply(dt, C(40f))),
                Expression.Assign(index, Expression.Constant(0))
            };

            Expression stretchedX = Expression.Multiply(Expression.Multiply(
                Expression.Convert(Expression.Multiply(index, F(flag, "sign")), typeof(float)),
                stretch), oscillation);
            Expression calmX = Expression.Multiply(Expression.Multiply(Expression.Multiply(
                Sin(Expression.Subtract(Expression.Multiply(sine, C(0.5f)),
                    Expression.Multiply(i, C(0.1f)))), ratio), i), C(0.2f));
            MethodInfo lerp = calc.GetMethod("LerpClamp", new[] {
                typeof(float), typeof(float), typeof(float)
            });
            MethodInfo approach = calc.GetMethod("Approach", new[] {
                typeof(float), typeof(float), typeof(float)
            });
            LabelTarget done = Expression.Label();
            Expression offset = F(segment, "Offset");
            body.Add(Expression.Loop(Expression.Block(
                Expression.IfThen(Expression.GreaterThanOrEqual(index, Expression.ArrayLength(segments)),
                    Expression.Break(done)),
                Expression.Assign(segment, Expression.ArrayIndex(segments, index)),
                Expression.Assign(ratio, Expression.Divide(i,
                    Expression.Convert(Expression.ArrayLength(segments), typeof(float)))),
                Expression.Assign(targetX, Expression.Call(lerp, calmX, stretchedX, ceiling)),
                Expression.Assign(targetY, Expression.Multiply(Expression.Multiply(ratio, droop), C(16f))),
                Expression.Assign(F(offset, "X"), Expression.Call(approach, F(offset, "X"), targetX, step)),
                Expression.Assign(F(offset, "Y"), Expression.Call(approach, F(offset, "Y"), targetY, step)),
                Expression.PostIncrementAssign(index)), done));
            body.Add(Expression.Empty());
            update = Expression.Lambda<Action<object>>(Expression.Block(new[] {
                flag, segments, segment, wind, randomFactor, stretch, oscillation,
                ceiling, droop, step, ratio, targetX, targetY, index
            }, body), input).Compile();

            var wrapper = new DynamicMethod("VitaFlagUpdate", typeof(void),
                new[] { flagType }, flagType, true);
            ILGenerator il = wrapper.GetILGenerator();
            // Emit a nonvirtual base call directly. A virtual call would enter
            // this detour again, and a nested dynamic method is unnecessary.
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Call, flagType.BaseType.GetMethod("Update", All));
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Call, typeof(FlagFast).GetMethod("Update"));
            il.Emit(OpCodes.Ret);
            root = wrapper.CreateDelegate(Expression.GetActionType(flagType));
            return wrapper;
        }

        public static IntPtr[] Build()
        {
            try
            {
                // Engine's static initializer reads the entry assembly. Mono
                // establishes it when Main starts, after the boot-time hooks.
                if (Assembly.GetEntryAssembly() == null)
                    throw new InvalidOperationException("Flag setup requires managed Main");
                source = Assembly.Load("Celeste").GetType("Celeste.CliffsideWindFlag", true)
                    .GetMethod("Update", Type.EmptyTypes);
                replacement = Generate(source);
                return new[] { source.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("flag-fast: verification failed: " + error);
                return new IntPtr[0];
            }
        }

        public static void VerifyPatched()
        {
            Verify(source, replacement, 4);
            GC.KeepAlive(root);
        }

        public static void VerifyReference()
        {
            Verify(source, replacement, 4);
        }

        static void Set(object value, string name, object data)
        {
            Type type = value as Type ?? value.GetType();
            object target = value is Type ? null : value;
            FieldInfo field = type.GetField(name, All);
            if (field != null)
                field.SetValue(target, data);
            else
            {
                PropertyInfo property = type.GetProperty(name, All);
                property.DeclaringType.GetProperty(name, All).GetSetMethod(true)
                    .Invoke(target, new[] { data });
            }
        }

        static object Read(object value, string name)
        {
            Type type = value.GetType();
            FieldInfo field = type.GetField(name, All);
            return field != null ? field.GetValue(value) : type.GetProperty(name, All).GetValue(value, null);
        }

        [StructLayout(LayoutKind.Explicit)]
        struct FloatBits
        {
            [FieldOffset(0)] public float Value;
            [FieldOffset(0)] public int Bits;
        }

        static void EqualFloat(object a, object b)
        {
            if (new FloatBits { Value = (float) a }.Bits != new FloatBits { Value = (float) b }.Bits)
                throw new Exception("Flag state differs from original update");
        }

        public static void Verify(MethodInfo original, DynamicMethod candidate, int cases)
        {
            Type flagType = original.DeclaringType;
            Assembly game = flagType.Assembly;
            Type engine = game.GetType("Monocle.Engine", true);
            Type levelType = game.GetType("Celeste.Level", true);
            Type vector = levelType.GetField("Wind").FieldType;
            Type segmentType = flagType.GetField("segments", All).FieldType.GetElementType();
            Type listType = flagType.GetProperty("Components").PropertyType;
            Type waveType = game.GetType("Monocle.SineWave", true);
            float previousDt = (float) engine.GetProperty("DeltaTime", All).GetValue(null, null);
            float[] winds = { 0f, 400f, -800f, 1f, 800f, -1f, -220f, 1200f };
            try
            {
                for (int test = 0; test < cases; test++)
                {
                    object level = FormatterServices.GetUninitializedObject(levelType);
                    object[] flags = new object[2];
                    object[] waves = new object[2];
                    int count = cases <= 4 ? 17 : new[] { 0, 1, 17, 63, 80 }[test % 5];
                    for (int side = 0; side < 2; side++)
                    {
                        object flag = flags[side] = FormatterServices.GetUninitializedObject(flagType);
                        Set(flag, "Components", Activator.CreateInstance(
                            listType, All, null, new[] { flag }, null));
                        waves[side] = Activator.CreateInstance(waveType);
                        flagType.GetMethod("Add", new[] { game.GetType("Monocle.Component", true) })
                            .Invoke(flag, new[] { waves[side] });
                        Set(flag, "Scene", level);
                        Set(flag, "sine", test * 0.71f - 4f);
                        Set(flag, "random", (test % 7) * 0.13f);
                        Set(flag, "sign", test % 2 == 0 ? 1 : -1);
                        Array segments = Array.CreateInstance(segmentType, count);
                        for (int i = 0; i < count; i++)
                        {
                            object segment = FormatterServices.GetUninitializedObject(segmentType);
                            Set(segment, "Offset", Activator.CreateInstance(vector,
                                new object[] { i * 0.37f - 3f, i * 0.1f + 1f }));
                            segments.SetValue(segment, i);
                        }
                        Set(flag, "segments", segments);
                    }
                    for (int frame = 0; frame < 12; frame++)
                    {
                        Set(engine, "DeltaTime", frame % 3 == 0 ? 0f : frame % 3 == 1 ? 1f / 60f : 1f / 30f);
                        Set(level, "Wind", Activator.CreateInstance(vector,
                            new object[] { winds[(test + frame / 4) % winds.Length], 0f }));
                        original.Invoke(flags[0], null);
                        candidate.Invoke(null, new[] { flags[1] });
                        EqualFloat(Read(flags[0], "sine"), Read(flags[1], "sine"));
                        EqualFloat(Read(waves[0], "Counter"), Read(waves[1], "Counter"));
                        if (!Read(flags[0], "sign").Equals(Read(flags[1], "sign")))
                            throw new Exception("Flag sign differs");
                        Array a = (Array) Read(flags[0], "segments");
                        Array b = (Array) Read(flags[1], "segments");
                        for (int i = 0; i < count; i++)
                        {
                            object aa = Read(a.GetValue(i), "Offset");
                            object bb = Read(b.GetValue(i), "Offset");
                            EqualFloat(Read(aa, "X"), Read(bb, "X"));
                            EqualFloat(Read(aa, "Y"), Read(bb, "Y"));
                        }
                    }
                }
            }
            finally
            {
                Set(engine, "DeltaTime", previousDt);
            }
        }
    }
}
