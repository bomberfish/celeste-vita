// Advance water every simulation step, but build its mesh only when drawn.
// Snapshots retain the values used before later water interactions change them.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class WaterMesh
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        public class Snapshot
        {
            public object Surface;
            public int RaysWritten;
            public bool Dirty;
            public object RippleBuckets;
        }
        public sealed class ColorSnapshot<T> : Snapshot
        {
            public T Color;
        }
        public static class Constants<TColor, TEaser>
        {
            [ThreadStatic] public static TColor RayColor;
            public static TEaser CubeIn, CubeOut;
        }
        public static class RippleLookup<T>
        {
            [ThreadStatic] public static List<T>[] Buckets;
        }

        static readonly ConditionalWeakTable<object, Snapshot> snapshots =
            new ConditionalWeakTable<object, Snapshot>();
        static readonly ConditionalWeakTable<object, Snapshot>.CreateValueCallback createSnapshot =
            CreateSnapshot;
        [ThreadStatic] static Snapshot current;
        [ThreadStatic] public static bool SkipDistantRipples;
        [ThreadStatic] public static bool SkipDistantTensions;
        static Type surfaceType, snapshotType;
        static MethodInfo originalUpdate, originalRender;
        static DynamicMethod update, render;
        static Delegate updateRoot, renderRoot, stateRoot, geometryRoot, heightRoot, originalRoot;
        static Action<object> advance, buildGeometry, fullUpdate;
        static Action<object, Snapshot> copySurface;
        static Action<object, object, int> copyRay;
        static Action<object, int> trimRays;
        static Action<Snapshot> setColor;
        static Func<object, bool> supported;
        static Func<object, object, bool> layoutChanged;
        static Func<object, bool> finiteRipples, finiteTensions;
        static Action<Snapshot> prepareRippleBuckets;
        static Action clearRippleBuckets;
        static bool verifying;
        static int entries;

        static object Empty(Type type)
        {
            object value = FormatterServices.GetUninitializedObject(type);
            GC.SuppressFinalize(value);
            return value;
        }

        public static void CopyList<T>(List<T> source, List<T> target, Action<T, T> copy) where T : class
        {
            for (int i = 0; i < source.Count; i++)
                CopyItem(source[i], target, i, copy);
            if (target.Count > source.Count)
                target.RemoveRange(source.Count, target.Count - source.Count);
        }

        public static void CopyItem<T>(T source, List<T> target, int index, Action<T, T> copy) where T : class
        {
            if (index == target.Count)
                target.Add((T) Empty(typeof(T)));
            copy(source, target[index]);
        }

        public static bool AllItems<T>(List<T> items, Func<T, bool> check)
        {
            for (int i = 0; i < items.Count; i++)
                if (!check(items[i])) return false;
            return true;
        }

        public static void PrepareBuckets<T>(Snapshot state, List<T> ripples, int width, Func<T, float> position)
        {
            RippleLookup<T>.Buckets = null;
            if (!SkipDistantRipples || width < 64 || width > 8192) return;
            for (int i = 0; i < ripples.Count; i++)
            {
                float x = position(ripples[i]);
                if (float.IsNaN(x) || float.IsInfinity(x)) return;
            }
            int count = width / 32 + 1;
            var buckets = state.RippleBuckets as List<T>[];
            if (buckets == null || buckets.Length != count)
            {
                buckets = new List<T>[count];
                for (int i = 0; i < count; i++) buckets[i] = new List<T>();
                state.RippleBuckets = buckets;
            }
            else
                for (int i = 0; i < count; i++) buckets[i].Clear();

            // Keep source order within each bucket so additions round identically.
            // The extra neighboring bucket covers float rounding at boundaries.
            for (int i = 0; i < ripples.Count; i++)
            {
                float x = position(ripples[i]);
                if (x < -128f || x > width + 128f) continue;
                int center = (int) Math.Floor(x / 32f);
                int first = Math.Max(0, center - 2), last = Math.Min(count - 1, center + 2);
                for (int bucket = first; bucket <= last; bucket++) buckets[bucket].Add(ripples[i]);
            }
            RippleLookup<T>.Buckets = buckets;
        }

        public static List<T> SelectRipples<T>(float x, List<T> all)
        {
            List<T>[] buckets = RippleLookup<T>.Buckets;
            if (buckets == null || float.IsNaN(x)) return all;
            int index = (int) (x / 32f);
            return (uint) index < (uint) buckets.Length ? buckets[index] : all;
        }

        public static void ClearBuckets<T>()
        {
            RippleLookup<T>.Buckets = null;
        }

        static Func<object, bool> FiniteList(string name, string value, bool ripple)
        {
            FieldInfo list = surfaceType.GetField(name);
            Type item = list.FieldType.GetGenericArguments()[0];
            var input = Expression.Parameter(typeof(object), "surface");
            var entry = Expression.Parameter(item, "entry");
            Expression number = Expression.Field(entry, value);
            Expression finite = Expression.AndAlso(
                Expression.GreaterThanOrEqual(number, Expression.Constant(-65536f)),
                Expression.LessThanOrEqual(number, Expression.Constant(65536f)));
            if (ripple)
            {
                Expression percent = Expression.Field(entry, "Percent");
                finite = Expression.AndAlso(finite, Expression.AndAlso(
                    Expression.GreaterThanOrEqual(percent, Expression.Constant(0f)),
                    Expression.LessThanOrEqual(percent, Expression.Constant(2f))));
            }
            Delegate check = Expression.Lambda(typeof(Func<,>).MakeGenericType(item, typeof(bool)),
                finite, entry).Compile();
            return Expression.Lambda<Func<object, bool>>(Expression.Call(
                typeof(WaterMesh).GetMethod("AllItems").MakeGenericMethod(item),
                Expression.Field(Expression.Convert(input, surfaceType), list),
                Expression.Constant(check)), input).Compile();
        }

        static Delegate MakeCopier(Type type, bool surface = false)
        {
            // The snapshot owns these copies, including readonly constructor fields.
            var method = new DynamicMethod("VitaWaterCopy" + type.Name, typeof(void),
                new[] { type, type }, type, true);
            ILGenerator il = method.GetILGenerator();
            foreach (FieldInfo field in type.GetFields(All))
            {
                if (field.IsStatic) continue;
                if (surface && (field.Name == "Rays" || field.Name == "Ripples" || field.Name == "Tensions"))
                    continue;
                if (!surface && !field.FieldType.IsValueType)
                    throw new NotSupportedException("Unexpected water state reference: " + field.Name);
                il.Emit(OpCodes.Ldarg_1);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, field);
                il.Emit(OpCodes.Stfld, field);
            }
            il.Emit(OpCodes.Ret);
            return method.CreateDelegate(typeof(Action<,>).MakeGenericType(type, type));
        }

        static Snapshot CreateSnapshot(object unused)
        {
            var result = (Snapshot) Activator.CreateInstance(snapshotType);
            result.Surface = Empty(surfaceType);
            foreach (string name in new[] { "Ripples", "Tensions", "Rays" })
            {
                FieldInfo field = surfaceType.GetField(name, All);
                field.SetValue(result.Surface, Activator.CreateInstance(field.FieldType));
            }
            return result;
        }

        public static void CaptureSurface(object source)
        {
            copySurface(source, current);
        }

        public static void CaptureRay(object ray)
        {
            // Capture each occurrence after its update, including aliased rays.
            copyRay(ray, current.Surface, current.RaysWritten++);
        }

        public static void Request(object source)
        {
            Snapshot state;
            if (!supported(source))
            {
                Prepare(source);
                fullUpdate(source);
                if (snapshots.TryGetValue(source, out state)) state.Dirty = false;
                return;
            }
            state = snapshots.GetValue(source, createSnapshot);
            // A shorter ray list leaves old vertices intact in the original.
            // Finish its preceding mesh before a layout edit can overwrite it.
            if (state.Dirty && layoutChanged(source, state.Surface)) Prepare(source);
            Snapshot previous = current;
            current = state;
            state.RaysWritten = 0;
            state.Dirty = false;
            try
            {
                advance(source);
                trimRays(state.Surface, state.RaysWritten);
                state.Dirty = true;
            }
            finally { current = previous; }
        }

        public static void Prepare(object source)
        {
            Snapshot state;
            if (!snapshots.TryGetValue(source, out state) || !state.Dirty) return;
            setColor(state);
            SkipDistantRipples = finiteRipples(state.Surface);
            SkipDistantTensions = finiteTensions(state.Surface);
            prepareRippleBuckets(state);
            try { buildGeometry(state.Surface); }
            finally { clearRippleBuckets(); }
            state.Dirty = false;
        }

        static void RequireHash(MethodInfo method, string expected)
        {
            using (var sha = SHA256.Create())
            {
                string actual = BitConverter.ToString(sha.ComputeHash(method.GetMethodBody().GetILAsByteArray()))
                    .Replace("-", "").ToLowerInvariant();
                if (actual != expected)
                    throw new NotSupportedException("Unrecognized water dependency: " + method);
            }
        }

        static Action<object> InvokeAction(Delegate action, Type type)
        {
            var input = Expression.Parameter(typeof(object), "input");
            return Expression.Lambda<Action<object>>(Expression.Invoke(Expression.Constant(action),
                Expression.Convert(input, type)), input).Compile();
        }

        static void CopyVertexField(ILGenerator il, string name,
            int sourceLocal, int sourceOffset, int targetLocal, int targetOffset)
        {
            FieldInfo mesh = surfaceType.GetField("mesh", All);
            Type vertex = mesh.FieldType.GetElementType();
            FieldInfo field = vertex.GetField(name);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, mesh);
            il.Emit(OpCodes.Ldloc, (short) targetLocal);
            il.Emit(OpCodes.Ldc_I4, targetOffset);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Ldelema, vertex);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, mesh);
            il.Emit(OpCodes.Ldloc, (short) sourceLocal);
            il.Emit(OpCodes.Ldc_I4, sourceOffset);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Ldelema, vertex);
            il.Emit(OpCodes.Ldfld, field);
            il.Emit(OpCodes.Stfld, field);
        }

        static void SnapshotList(ILGenerator il, FieldInfo list, LocalBuilder selected)
        {
            if (selected != null) il.Emit(OpCodes.Ldloc, selected);
            else
            {
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, list);
            }
        }

        static void SnapshotItem(ILGenerator il, FieldInfo list, LocalBuilder index, int targetLocal,
            LocalBuilder selected = null)
        {
            FieldInfo items = list.FieldType.GetField("_items", All);
            if (items == null) throw new NotSupportedException("Unrecognized snapshot list storage");
            SnapshotList(il, list, selected);
            il.Emit(OpCodes.Ldfld, items);
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldelem_Ref);
            il.Emit(OpCodes.Stloc, (short) targetLocal);
        }

        static void NextSnapshotItem(ILGenerator il, FieldInfo list, LocalBuilder index,
            Label body, Label done, LocalBuilder selected = null)
        {
            FieldInfo size = list.FieldType.GetField("_size", All);
            if (size == null) throw new NotSupportedException("Unrecognized snapshot list size");
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, index);
            il.Emit(OpCodes.Ldloc, index);
            SnapshotList(il, list, selected);
            il.Emit(OpCodes.Ldfld, size);
            il.Emit(OpCodes.Blt, body);
            il.Emit(OpCodes.Br, done);
        }

        public static void Initialize(Assembly game)
        {
            if (update != null) return;
            surfaceType = game.GetType("Celeste.Water+Surface", true);
            originalUpdate = surfaceType.GetMethod("Update", All);
            originalRender = surfaceType.GetMethod("Render", All);
            MethodInfo height = surfaceType.GetMethod("GetSurfaceHeight", new[] { typeof(float) });
            RequireHash(originalUpdate, "0f577d29eb63f57f8f61573f4eb9c701750231ffd36b7e9ca0a64f81c0547f41");
            RequireHash(originalRender, "1e6da2968585ec09c1742ab6bacf161a7130aa0d0ff5d0fba085130a3bd49b6d");
            RequireHash(height, "1cdccc5c8b81b570529d697372246966dade47ff16ca1ecf79acd281fbcdbd94");
            RequireHash(game.GetType("Monocle.Calc").GetMethod("ClampedMap"),
                "45be5a69b5a0d09328a8567e019eeac94958b99399b99bec270ef8d3e912dba0");

            Type ease = game.GetType("Monocle.Ease", true);
            FieldInfo cubeIn = ease.GetField("CubeIn"), cubeOut = ease.GetField("CubeOut");
            var inValue = (Delegate) cubeIn.GetValue(null);
            var outValue = (Delegate) cubeOut.GetValue(null);
            RequireHash(inValue.Method, "f607479827cdab927d95e5de722c962455a1776481137e844f161a39c8240cfc");
            RequireHash(outValue.Method, "df50746b0bf2dd8c936afed4ee459ce4e5279000ea55d3a03d34004c4134456a");
            FieldInfo inner = outValue.Target.GetType().GetField("easer", All);
            if (inner == null) throw new NotSupportedException("Unrecognized inverted water easing");
            var innerValue = (Delegate) inner.GetValue(outValue.Target);
            RequireHash(innerValue.Method, "f607479827cdab927d95e5de722c962455a1776481137e844f161a39c8240cfc");
            object frozenTarget = Empty(outValue.Target.GetType());
            inner.SetValue(frozenTarget, innerValue);
            Delegate frozenOut = Delegate.CreateDelegate(cubeOut.FieldType, frozenTarget, outValue.Method);

            FieldInfo color = game.GetType("Celeste.Water").GetField("RayTopColor");
            Type constants = typeof(Constants<,>).MakeGenericType(color.FieldType, cubeIn.FieldType);
            constants.GetField("CubeIn").SetValue(null, inValue);
            constants.GetField("CubeOut").SetValue(null, frozenOut);
            snapshotType = typeof(ColorSnapshot<>).MakeGenericType(color.FieldType);
            finiteRipples = FiniteList("Ripples", "Height", true);
            finiteTensions = FiniteList("Tensions", "Strength", false);

            var source = Expression.Parameter(typeof(object), "source");
            var snapshot = Expression.Parameter(typeof(Snapshot), "snapshot");
            Expression from = Expression.Convert(source, surfaceType);
            Expression to = Expression.Convert(Expression.Field(snapshot, "Surface"), surfaceType);
            Expression colorTarget = Expression.Field(Expression.Convert(snapshot, snapshotType), "Color");
            var copies = new List<Expression> {
                Expression.Assign(colorTarget, Expression.Field(null, color)),
                Expression.Invoke(Expression.Constant(MakeCopier(surfaceType, true)), from, to)
            };
            foreach (FieldInfo field in surfaceType.GetFields(All))
            {
                if (field.IsStatic || field.Name == "Rays") continue;
                if (field.Name == "Ripples" || field.Name == "Tensions")
                {
                    Type item = field.FieldType.GetGenericArguments()[0];
                    copies.Add(Expression.Call(typeof(WaterMesh).GetMethod("CopyList").MakeGenericMethod(item),
                        Expression.Field(from, field), Expression.Field(to, field), Expression.Constant(MakeCopier(item))));
                }
            }
            copies.Add(Expression.Empty());
            copySurface = Expression.Lambda<Action<object, Snapshot>>(
                Expression.Block(copies), source, snapshot).Compile();
            setColor = Expression.Lambda<Action<Snapshot>>(Expression.Block(
                Expression.Assign(Expression.Field(null, constants.GetField("RayColor")), colorTarget),
                Expression.Empty()), snapshot).Compile();
            supported = Expression.Lambda<Func<object, bool>>(Expression.AndAlso(
                Expression.Equal(Expression.Call(source, typeof(object).GetMethod("GetType")),
                    Expression.Constant(surfaceType, typeof(Type))),
                Expression.AndAlso(Expression.ReferenceEqual(Expression.Field(null, cubeIn), Expression.Constant(inValue, cubeIn.FieldType)),
                Expression.AndAlso(Expression.ReferenceEqual(Expression.Field(null, cubeOut), Expression.Constant(outValue, cubeOut.FieldType)),
                    Expression.ReferenceEqual(Expression.Field(Expression.Constant(outValue.Target), inner),
                        Expression.Constant(innerValue, inner.FieldType))))), source).Compile();

            FieldInfo rays = surfaceType.GetField("Rays");
            Type ray = rays.FieldType.GetGenericArguments()[0];
            var target = Expression.Parameter(typeof(object), "target");
            var index = Expression.Parameter(typeof(int), "index");
            Expression rayList = Expression.Field(Expression.Convert(target, surfaceType), rays);
            Expression changed = Expression.NotEqual(Expression.Property(Expression.Field(from, rays), "Count"),
                Expression.Property(rayList, "Count"));
            foreach (string name in new[] { "mesh", "Width", "fillStartIndex", "rayStartIndex", "surfaceStartIndex" })
            {
                FieldInfo field = surfaceType.GetField(name, All);
                changed = Expression.OrElse(changed, Expression.NotEqual(Expression.Field(from, field),
                    Expression.Field(Expression.Convert(target, surfaceType), field)));
            }
            layoutChanged = Expression.Lambda<Func<object, object, bool>>(changed, source, target).Compile();
            copyRay = Expression.Lambda<Action<object, object, int>>(Expression.Call(
                typeof(WaterMesh).GetMethod("CopyItem").MakeGenericMethod(ray),
                Expression.Convert(source, ray), rayList, index, Expression.Constant(MakeCopier(ray))),
                source, target, index).Compile();
            trimRays = Expression.Lambda<Action<object, int>>(Expression.Call(rayList,
                rays.FieldType.GetMethod("RemoveRange"), index,
                Expression.Subtract(Expression.Property(rayList, "Count"), index)), target, index).Compile();

            // Geometry reads frozen easing delegates, never mutable game globals.
            FieldInfo ripples = surfaceType.GetField("Ripples"), tensions = surfaceType.GetField("Tensions");
            Type rippleType = ripples.FieldType.GetGenericArguments()[0];
            var rippleValue = Expression.Parameter(rippleType, "ripple");
            Delegate ripplePosition = Expression.Lambda(typeof(Func<,>).MakeGenericType(rippleType, typeof(float)),
                Expression.Field(rippleValue, "Position"), rippleValue).Compile();
            prepareRippleBuckets = Expression.Lambda<Action<Snapshot>>(Expression.Call(
                typeof(WaterMesh).GetMethod("PrepareBuckets").MakeGenericMethod(rippleType), snapshot,
                Expression.Field(to, ripples), Expression.Field(to, "Width"),
                Expression.Constant(ripplePosition)), snapshot).Compile();
            clearRippleBuckets = (Action) Delegate.CreateDelegate(typeof(Action),
                typeof(WaterMesh).GetMethod("ClearBuckets").MakeGenericMethod(rippleType));
            LocalBuilder rippleIndex = null, tensionIndex = null, selectedRipples = null;
            int heightOffset = 0;
            DynamicMethod frozenHeight = RuntimeIL.Rewrite(height, null, allowFinally: true,
                prefix: delegate(ILGenerator il)
                {
                    rippleIndex = il.DeclareLocal(typeof(int));
                    tensionIndex = il.DeclareLocal(typeof(int));
                    selectedRipples = il.DeclareLocal(ripples.FieldType);
                },
                beforeInstruction: delegate(ILGenerator il, int at, Func<int, Label> label)
                {
                    heightOffset = at;
                    // These private snapshot lists cannot change while drawing.
                    // Read their backing arrays without per-vertex enumerators.
                    if (at == 0x1e || at == 0xe2)
                    {
                        if (at == 0x1e)
                        {
                            il.Emit(OpCodes.Ldarg_1);
                            il.Emit(OpCodes.Ldarg_0);
                            il.Emit(OpCodes.Ldfld, ripples);
                            il.Emit(OpCodes.Call, typeof(WaterMesh).GetMethod("SelectRipples")
                                .MakeGenericMethod(rippleType));
                            il.Emit(OpCodes.Stloc, selectedRipples);
                        }
                        il.Emit(OpCodes.Ldc_I4_M1);
                        il.Emit(OpCodes.Stloc, at == 0x1e ? rippleIndex : tensionIndex);
                    }
                    if (at == 0x2f)
                    {
                        SnapshotItem(il, ripples, rippleIndex, 3, selectedRipples);
                        il.Emit(OpCodes.Br, label(0x37));
                    }
                    if (at == 0xb5)
                        NextSnapshotItem(il, ripples, rippleIndex, label(0x2f), label(0xc1), selectedRipples);
                    if (at == 0xf1)
                    {
                        SnapshotItem(il, tensions, tensionIndex, 7);
                        il.Emit(OpCodes.Br, label(0xfa));
                    }
                    if (at == 0x140)
                        NextSnapshotItem(il, tensions, tensionIndex, label(0xf1), label(0x149));
                    // Clamped ripples have no contribution past 32px. Validate
                    // their values once per mesh so exceptional inputs retain
                    // the original arithmetic, including NaN propagation.
                    if (at == 0x46)
                    {
                        Label nearby = il.DefineLabel();
                        il.Emit(OpCodes.Ldsfld, typeof(WaterMesh).GetField("SkipDistantRipples"));
                        il.Emit(OpCodes.Brfalse, nearby);
                        il.Emit(OpCodes.Ldloc_S, (byte) 4);
                        il.Emit(OpCodes.Ldc_R4, 32f);
                        il.Emit(OpCodes.Blt_Un, nearby);
                        il.Emit(OpCodes.Br, label(0xb5));
                        il.MarkLabel(nearby);
                    }
                    if (at == 0x123)
                    {
                        Label nonzero = il.DefineLabel();
                        il.Emit(OpCodes.Ldsfld, typeof(WaterMesh).GetField("SkipDistantTensions"));
                        il.Emit(OpCodes.Brfalse, nonzero);
                        il.Emit(OpCodes.Ldloc_S, (byte) 8);
                        il.Emit(OpCodes.Ldc_R4, 0f);
                        il.Emit(OpCodes.Bne_Un, nonzero);
                        il.Emit(OpCodes.Br, label(0x140));
                        il.MarkLabel(nonzero);
                    }
                },
                emitInstruction: delegate(ILGenerator il, OpCode code, object operand)
                {
                    // No enumerator was acquired, so its setup and disposal are
                    // empty. Keep the original exception-region boundaries.
                    if ((heightOffset >= 0x1e && heightOffset < 0x2a) ||
                        (heightOffset >= 0xe2 && heightOffset < 0xef) ||
                        (heightOffset >= 0xc3 && heightOffset < 0xd1) ||
                        (heightOffset >= 0x14b && heightOffset < 0x159)) return true;
                    if (code != OpCodes.Ldsfld || (!Equals(operand, cubeIn) && !Equals(operand, cubeOut)))
                        return false;
                    il.Emit(code, constants.GetField(((FieldInfo) operand).Name));
                    return true;
                });
            heightRoot = frozenHeight.CreateDelegate(typeof(Func<,,>).MakeGenericType(surfaceType, typeof(float), typeof(float)));
            DynamicMethod geometry = RuntimeIL.Rewrite(originalUpdate, call => call == height ? frozenHeight : null,
                beforeInstruction: delegate(ILGenerator il, int at, Func<int, Label> label)
                {
                    if (at == 0) il.Emit(OpCodes.Br, label(0x12));
                    if (at == 0x1e) il.Emit(OpCodes.Br, label(0xdc));
                    if (at == 0xf6)
                    {
                        // Adjacent strips share an endpoint; its frozen height
                        // is exactly the value computed by the preceding strip.
                        Label first = il.DefineLabel();
                        il.Emit(OpCodes.Ldloc_3);
                        il.Emit(OpCodes.Brfalse, first);
                        il.Emit(OpCodes.Ldloc_S, (byte) 9);
                        il.Emit(OpCodes.Stloc_S, (byte) 7);
                        il.Emit(OpCodes.Br, label(0x101));
                        il.MarkLabel(first);
                    }
                    if (at == 0x4fc) il.Emit(OpCodes.Br, label(0x531));
                    // Shared triangle corners need the same position, while
                    // their separately initialized colors must remain intact.
                    switch (at)
                    {
                        case 0x1f2:
                            CopyVertexField(il, "Position", 4, 1, 4, 3);
                            il.Emit(OpCodes.Br, label(0x240));
                            break;
                        case 0x27c:
                            CopyVertexField(il, "Position", 4, 2, 4, 5);
                            il.Emit(OpCodes.Br, label(0x2b8));
                            break;
                        case 0x35e:
                            CopyVertexField(il, "Position", 4, 0, 5, 2);
                            il.Emit(OpCodes.Br, label(0x3ac));
                            break;
                        case 0x3ac:
                            CopyVertexField(il, "Position", 5, 1, 5, 3);
                            il.Emit(OpCodes.Br, label(0x400));
                            break;
                        case 0x400:
                            CopyVertexField(il, "Position", 4, 1, 5, 4);
                            il.Emit(OpCodes.Br, label(0x44e));
                            break;
                        case 0x44e:
                            CopyVertexField(il, "Position", 4, 0, 5, 5);
                            il.Emit(OpCodes.Br, label(0x49c));
                            break;
                        case 0x702:
                            CopyVertexField(il, "Color", 11, 0, 11, 1);
                            il.Emit(OpCodes.Br, label(0x722));
                            break;
                        case 0x762:
                            CopyVertexField(il, "Color", 11, 0, 11, 3);
                            il.Emit(OpCodes.Br, label(0x782));
                            break;
                    }
                }, allowFinally: true,
                emitInstruction: delegate(ILGenerator il, OpCode code, object operand)
                {
                    if (code != OpCodes.Ldsfld || !Equals(operand, color)) return false;
                    il.Emit(code, constants.GetField("RayColor"));
                    return true;
                });
            geometryRoot = geometry.CreateDelegate(typeof(Action<>).MakeGenericType(surfaceType));
            buildGeometry = InvokeAction(geometryRoot, surfaceType);
            DynamicMethod state = RuntimeIL.Rewrite(originalUpdate, null,
                beforeInstruction: delegate(ILGenerator il, int at, Func<int, Label> label)
                {
                    if (at == 0xdc)
                    {
                        il.Emit(OpCodes.Ldarg_0);
                        il.Emit(OpCodes.Call, typeof(WaterMesh).GetMethod("CaptureSurface"));
                        il.Emit(OpCodes.Br, label(0x4b8));
                    }
                    if (at == 0x531)
                    {
                        il.Emit(OpCodes.Ldloc_S, (byte) 13);
                        il.Emit(OpCodes.Call, typeof(WaterMesh).GetMethod("CaptureRay"));
                        il.Emit(OpCodes.Br, label(0x7c2));
                    }
                }, allowFinally: true);
            stateRoot = state.CreateDelegate(typeof(Action<>).MakeGenericType(surfaceType));
            advance = InvokeAction(stateRoot, surfaceType);
            originalRoot = RuntimeIL.Rewrite(originalUpdate, null, allowFinally: true)
                .CreateDelegate(typeof(Action<>).MakeGenericType(surfaceType));
            fullUpdate = InvokeAction(originalRoot, surfaceType);

            update = new DynamicMethod("VitaWaterUpdate", typeof(void), new[] { surfaceType }, surfaceType, true);
            ILGenerator request = update.GetILGenerator();
            Entry(request);
            request.Emit(OpCodes.Ldarg_0);
            request.Emit(OpCodes.Call, typeof(WaterMesh).GetMethod("Request"));
            request.Emit(OpCodes.Ret);
            updateRoot = update.CreateDelegate(typeof(Action<>).MakeGenericType(surfaceType));
            render = RuntimeIL.Rewrite(originalRender, null, prefix: delegate(ILGenerator il)
            {
                Entry(il);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(WaterMesh).GetMethod("Prepare"));
            });
            renderRoot = render.CreateDelegate(typeof(Action<,>).MakeGenericType(surfaceType,
                originalRender.GetParameters()[0].ParameterType));
        }

        public static bool VerifyEntry()
        {
            if (!verifying) return false;
            entries++;
            return true;
        }

        static void Entry(ILGenerator il)
        {
            Label body = il.DefineLabel();
            il.Emit(OpCodes.Call, typeof(WaterMesh).GetMethod("VerifyEntry"));
            il.Emit(OpCodes.Brfalse, body);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(body);
        }

        public static IntPtr[] Build(bool drawing)
        {
            try
            {
                Initialize(Assembly.Load("Celeste"));
                return drawing ? new[] { originalRender.MethodHandle.Value, render.MethodHandle.Value } :
                    new[] { originalUpdate.MethodHandle.Value, update.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("water-mesh: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        public static void Verify(bool drawing, bool patched)
        {
            object surface = Empty(surfaceType);
            verifying = true;
            entries = 0;
            try
            {
                object[] arguments = drawing ? new[] { surface, null } : new[] { surface };
                if (patched) (drawing ? originalRender : originalUpdate).Invoke(surface, drawing ? new object[] { null } : null);
                else (drawing ? renderRoot : updateRoot).DynamicInvoke(arguments);
                if (entries != 1) throw new InvalidOperationException("Water mesh wrapper did not run");
            }
            finally { verifying = false; }
            GC.KeepAlive(heightRoot);
        }
    }

    public static class WaterMeshRender
    {
        public static IntPtr[] Build() { return WaterMesh.Build(true); }
        public static void VerifyReference() { WaterMesh.Verify(true, false); }
        public static void VerifyPatched() { WaterMesh.Verify(true, true); }
    }
    public static class WaterMeshUpdate
    {
        public static IntPtr[] Build() { return WaterMesh.Build(false); }
        public static void VerifyReference() { WaterMesh.Verify(false, false); }
        public static void VerifyPatched() { WaterMesh.Verify(false, true); }
    }
}
