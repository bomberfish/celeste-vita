// Keep simulation updates intact, but build the visible tentacle mesh once.
// A small snapshot preserves the exact state/time of the last mesh request,
// even if another entity changes the tentacles before this frame is rendered.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class TentacleMesh
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;

        sealed class Snapshot
        {
            public object Mesh, Clock;
            public bool Dirty;
        }

        static readonly ConditionalWeakTable<object, Snapshot> snapshots =
            new ConditionalWeakTable<object, Snapshot>();
        static Type entityType, sceneType;
        static MethodInfo originalUpdate, originalRender;
        static DynamicMethod update, render, geometry;
        static Delegate updateRoot, renderRoot, geometryRoot;
        static Action<object> buildGeometry;
        static Action<object, object, object> copySnapshot;
        static Action<object, object> copyCount;
        static bool verifying, reported;
        static int verifiedEntries;

        public static Array CopyTentacles(Array source, Array previous)
        {
            if (previous == null || previous.GetType() != source.GetType() ||
                previous.Length != source.Length)
                return (Array) source.Clone();
            Array.Copy(source, previous, source.Length);
            return previous;
        }

        static object Uninitialized(Type type)
        {
            object value = FormatterServices.GetUninitializedObject(type);
            GC.SuppressFinalize(value);
            return value;
        }

        public static void Request(object entity)
        {
            // A subclass may read its private mesh from a custom render path.
            if (entity.GetType() != entityType)
            {
                buildGeometry(entity);
                return;
            }
            Snapshot state = snapshots.GetValue(entity, delegate(object unused)
            {
                return new Snapshot { Mesh = Uninitialized(entityType), Clock = Uninitialized(sceneType) };
            });
            copySnapshot(entity, state.Mesh, state.Clock);
            state.Dirty = true;
        }

        public static void Prepare(object entity)
        {
            Snapshot state;
            if (!snapshots.TryGetValue(entity, out state))
                return;
            if (!state.Dirty)
                return;
            buildGeometry(state.Mesh);
            copyCount(state.Mesh, entity);
            state.Dirty = false;
            if (!reported)
            {
                reported = true;
                Console.WriteLine("tentacle-mesh: latest update snapshot rendered; all simulation steps retained");
            }
        }

        public static bool VerifyEntry()
        {
            if (!verifying)
                return false;
            verifiedEntries++;
            return true;
        }

        static void Entry(ILGenerator il)
        {
            Label body = il.DefineLabel();
            il.Emit(OpCodes.Call, typeof(TentacleMesh).GetMethod("VerifyEntry"));
            il.Emit(OpCodes.Brfalse, body);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(body);
        }

        static void RequireHash(MethodInfo method, string expected)
        {
            using (var sha = new SHA256Managed())
            {
                string actual = BitConverter.ToString(sha.ComputeHash(method.GetMethodBody().GetILAsByteArray()))
                    .Replace("-", "").ToLowerInvariant();
                if (actual != expected)
                    throw new NotSupportedException("Unrecognized tentacle method: " + method.Name);
            }
        }

        static void Setup()
        {
            if (render != null)
                return;
            entityType = Assembly.Load("Celeste").GetType("Celeste.ReflectionTentacles", true);
            originalUpdate = entityType.GetMethod("UpdateVertices", All);
            originalRender = entityType.GetMethod("Render", All);
            RequireHash(originalUpdate, "fbf3f0d2131701af143c917d620de217171057d70cfe02756ed9ff643748911b");
            RequireHash(entityType.GetMethod("Quad", All), "1d94c2030ac6ec4e828261b0408595bcbab42b744f11ce13e65752ae8a637694");
            RequireHash(originalRender, "a3562e73d69417b82279ce7fce1e4f2557ef2448e31acce376b14049cacbc9dd");

            var source = Expression.Parameter(typeof(object), "source");
            var target = Expression.Parameter(typeof(object), "target");
            var clock = Expression.Parameter(typeof(object), "clock");
            Expression from = Expression.Convert(source, entityType);
            Expression to = Expression.Convert(target, entityType);
            PropertyInfo scene = entityType.GetProperty("Scene");
            scene = scene.DeclaringType.GetProperty("Scene", All);
            sceneType = scene.PropertyType;
            Expression sceneClock = Expression.Convert(clock, sceneType);
            var copies = new List<Expression>();
            // Only these fields are read by the supported geometry method.
            // Vertices are shared so the original update's color fades survive.
            foreach (string name in new[] { "outwards", "tentacleCount", "arms", "fillers", "vertices" })
            {
                FieldInfo field = entityType.GetField(name, All);
                copies.Add(Expression.Assign(Expression.Field(to, field), Expression.Field(from, field)));
            }
            FieldInfo tentacles = entityType.GetField("tentacles", All);
            copies.Add(Expression.Assign(Expression.Field(to, tentacles), Expression.Convert(
                Expression.Call(typeof(TentacleMesh).GetMethod("CopyTentacles"),
                    Expression.Convert(Expression.Field(from, tentacles), typeof(Array)),
                    Expression.Convert(Expression.Field(to, tentacles), typeof(Array))), tentacles.FieldType)));
            copies.Add(Expression.Call(to, scene.GetSetMethod(true), sceneClock));
            copies.Add(Expression.Assign(Expression.Field(sceneClock, "TimeActive"),
                Expression.Field(Expression.Property(from, scene), "TimeActive")));
            copies.Add(Expression.Empty());
            copySnapshot = Expression.Lambda<Action<object, object, object>>(
                Expression.Block(copies), source, target, clock).Compile();

            FieldInfo count = entityType.GetField("vertexCount", All);
            copyCount = Expression.Lambda<Action<object, object>>(Expression.Block(
                Expression.Assign(Expression.Field(to, count), Expression.Field(from, count)),
                Expression.Empty()), source, target).Compile();

            MethodInfo pow = typeof(Math).GetMethod("Pow", new[] { typeof(double), typeof(double) });
            geometry = RuntimeIL.Rewrite(originalUpdate,
                call => call == pow ? typeof(TentacleMath).GetMethod("Pow") : null);
            geometryRoot = geometry.CreateDelegate(Expression.GetActionType(entityType));
            buildGeometry = Expression.Lambda<Action<object>>(
                Expression.Invoke(Expression.Constant(geometryRoot), from), source).Compile();

            update = new DynamicMethod("VitaRequestTentacleMesh", typeof(void), new[] { entityType }, entityType, true);
            ILGenerator request = update.GetILGenerator();
            Entry(request);
            request.Emit(OpCodes.Ldarg_0);
            request.Emit(OpCodes.Call, typeof(TentacleMesh).GetMethod("Request"));
            request.Emit(OpCodes.Ret);
            updateRoot = update.CreateDelegate(Expression.GetActionType(entityType));

            DynamicMethod draw = RuntimeIL.Rewrite(originalRender, null, delegate(ILGenerator il)
            {
                Entry(il);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(TentacleMesh).GetMethod("Prepare"));
            });
            renderRoot = draw.CreateDelegate(Expression.GetActionType(entityType));
            render = draw;
        }

        public static IntPtr[] Build(bool drawing)
        {
            try
            {
                Setup();
                return drawing
                    ? new[] { originalRender.MethodHandle.Value, render.MethodHandle.Value }
                    : new[] { originalUpdate.MethodHandle.Value, update.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("tentacle-mesh: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        public static void Verify(bool drawing, bool patched)
        {
            TentacleMath.VerifyNumbers();
            object entity = Uninitialized(entityType);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) (drawing ? originalRender : originalUpdate).Invoke(entity, null);
                else (drawing ? renderRoot : updateRoot).DynamicInvoke(entity);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Tentacle mesh hook did not enter its wrapper");
            }
            finally { verifying = false; }
            GC.KeepAlive(geometryRoot);
        }
    }

    public static class TentacleMeshRender
    {
        public static IntPtr[] Build() { return TentacleMesh.Build(true); }
        public static void VerifyReference() { TentacleMesh.Verify(true, false); }
        public static void VerifyPatched() { TentacleMesh.Verify(true, true); }
    }

    public static class TentacleMeshUpdate
    {
        public static IntPtr[] Build() { return TentacleMesh.Build(false); }
        public static void VerifyReference() { TentacleMesh.Verify(false, false); }
        public static void VerifyPatched() { TentacleMesh.Verify(false, true); }
    }
}
