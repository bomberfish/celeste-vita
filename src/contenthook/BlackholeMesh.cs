// Advance every particle update, but generate stream/spiral vertices when drawn.
// Snapshots preserve the last update's inputs if later entities change the backdrop.
using System;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class BlackholeMesh
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        const int StreamLoop = 0x167, StreamAdvance = 0x17a, StreamMesh = 0x28d;
        const int StreamNext = 0x455, AfterStreams = 0x464;
        const int SpiralLoop = 0x5ac, SpiralAdvance = 0x5fd, SpiralMesh = 0x6fb;
        const int SpiralNext = 0x8ee, AfterSpirals = 0x8fd;

        sealed class Snapshot
        {
            public object Mesh;
            public int Counts;
            public bool Dirty;
        }

        static readonly ConditionalWeakTable<object, Snapshot> snapshots =
            new ConditionalWeakTable<object, Snapshot>();
        static Type backdropType;
        static MethodInfo originalUpdate, originalRender;
        static DynamicMethod update, render, geometry;
        static Delegate updateRoot, renderRoot, geometryRoot;
        static Action<object, object> copySnapshot;
        static Action<object> buildGeometry;
        static Func<object, int> readCounts;
        static bool verifying, reported;
        static int verifiedEntries;

        public static bool CanDefer(object backdrop)
        {
            return backdrop.GetType() == backdropType;
        }

        public static Array CopyArray(Array source, Array previous)
        {
            bool same = previous != null && previous.GetType() == source.GetType();
            if (same)
                for (int i = 0; i < source.Rank; i++)
                    same &= source.GetLength(i) == previous.GetLength(i) &&
                            source.GetLowerBound(i) == previous.GetLowerBound(i);
            if (!same)
                return (Array) source.Clone();
            Array.Copy(source, previous, source.Length);
            return previous;
        }

        public static void Request(object backdrop)
        {
            Snapshot state = snapshots.GetValue(backdrop, delegate(object unused)
            {
                object mesh = FormatterServices.GetUninitializedObject(backdropType);
                GC.SuppressFinalize(mesh);
                return new Snapshot { Mesh = mesh };
            });
            int counts = readCounts(backdrop);
            // Preserve vertices that become inactive as strength falls. They
            // otherwise retain the geometry from their last active update.
            if (state.Dirty && ((counts >> 16) < (state.Counts >> 16) ||
                               (counts & 65535) < (state.Counts & 65535)))
                buildGeometry(state.Mesh);
            copySnapshot(backdrop, state.Mesh);
            state.Counts = counts;
            state.Dirty = true;
        }

        public static void Prepare(object backdrop)
        {
            Snapshot state;
            if (!snapshots.TryGetValue(backdrop, out state) || !state.Dirty)
                return;
            buildGeometry(state.Mesh);
            state.Dirty = false;
            if (!reported)
            {
                reported = true;
                Console.WriteLine("blackhole-mesh: latest particle snapshot rendered; simulation retained");
            }
        }

        public static bool VerifyEntry()
        {
            if (!verifying) return false;
            verifiedEntries++;
            return true;
        }

        static void Entry(ILGenerator il)
        {
            Label body = il.DefineLabel();
            il.Emit(OpCodes.Call, typeof(BlackholeMesh).GetMethod("VerifyEntry"));
            il.Emit(OpCodes.Brfalse, body);
            il.Emit(OpCodes.Ret);
            il.MarkLabel(body);
        }

        static void RequireHash(MethodInfo method, string expected)
        {
            using (var sha = SHA256.Create())
            {
                string actual = BitConverter.ToString(sha.ComputeHash(method.GetMethodBody().GetILAsByteArray()))
                    .Replace("-", "").ToLowerInvariant();
                if (actual != expected)
                    throw new NotSupportedException("Unrecognized black-hole method: " + method.Name);
            }
        }

        static void Setup()
        {
            if (render != null) return;
            backdropType = Assembly.Load("Celeste").GetType("Celeste.BlackholeBG", true);
            originalUpdate = backdropType.GetMethod("Update");
            originalRender = backdropType.GetMethod("BeforeRender");
            RequireHash(originalUpdate, "d88141a7fb2b8e87733cb715b006f273cb26cab85e09c2e53350e5bfd21540c9");
            RequireHash(originalRender, "1dd656176fccb8f172187d49d766019e92b104524e19095b09158bde8a6ff818");
            RequireHash(backdropType.GetMethod("AssignVertPosition", All), "5bcb9bc138cad2e8bf30b000cea435ac2049f64b5ec2ea5d87d668e704436c19");
            RequireHash(backdropType.GetMethod("AssignVertColors", All), "7f993955d1b8172cc38624687e13bac1c9e17fc7d37ebb48bfa964003e44f53f");
            RequireHash(backdropType.GetMethod("get_StreamCount"), "ec93ac4cc47c955270f7e0a790897a33eb8917401387c6600aaca3784cddbbb1");
            RequireHash(backdropType.GetMethod("get_SpiralCount"), "c15c93aa7d1505552cf87e66c99be0ccf34656371b5c09a4c31dff7882c1a654");

            var copy = new DynamicMethod("VitaBlackholeSnapshot", typeof(void),
                new[] { typeof(object), typeof(object) }, backdropType, true);
            ILGenerator copier = copy.GetILGenerator();
            foreach (string name in new[] { "StrengthMultiplier", "bgColorOuterMild", "bgColorOuterWild",
                "streamVerts", "spiralVerts", "streams", "spirals", "colorsLerpBlack" })
            {
                FieldInfo field = backdropType.GetField(name, All);
                copier.Emit(OpCodes.Ldarg_1);
                copier.Emit(OpCodes.Castclass, backdropType);
                copier.Emit(OpCodes.Ldarg_0);
                copier.Emit(OpCodes.Castclass, backdropType);
                copier.Emit(OpCodes.Ldfld, field);
                if (name == "streams" || name == "spirals" || name == "colorsLerpBlack")
                {
                    copier.Emit(OpCodes.Ldarg_1);
                    copier.Emit(OpCodes.Castclass, backdropType);
                    copier.Emit(OpCodes.Ldfld, field);
                    copier.Emit(OpCodes.Call, typeof(BlackholeMesh).GetMethod("CopyArray"));
                    copier.Emit(OpCodes.Castclass, field.FieldType);
                }
                copier.Emit(OpCodes.Stfld, field);
            }
            copier.Emit(OpCodes.Ret);
            copySnapshot = (Action<object, object>) copy.CreateDelegate(typeof(Action<object, object>));

            var input = Expression.Parameter(typeof(object), "backdrop");
            Expression typed = Expression.Convert(input, backdropType);
            readCounts = Expression.Lambda<Func<object, int>>(Expression.Or(
                Expression.LeftShift(Expression.Property(typed, "StreamCount"), Expression.Constant(16)),
                Expression.Property(typed, "SpiralCount")), input).Compile();

            // Both versions use the supplied IL. Only verified, stack-balanced
            // sections are bypassed; RuntimeIL still rejects exception handlers.
            geometry = RuntimeIL.Rewrite(originalUpdate, null, null, null,
                delegate(ILGenerator il, int offset, Func<int, Label> label)
                {
                    if (offset == 0) il.Emit(OpCodes.Br, label(StreamLoop));
                    else if (offset == StreamAdvance) il.Emit(OpCodes.Br, label(StreamMesh));
                    else if (offset == AfterStreams) il.Emit(OpCodes.Br, label(SpiralLoop));
                    else if (offset == SpiralAdvance) il.Emit(OpCodes.Br, label(SpiralMesh));
                    else if (offset == AfterSpirals) il.Emit(OpCodes.Ret);
                });
            Type scene = originalUpdate.GetParameters()[0].ParameterType;
            geometryRoot = geometry.CreateDelegate(Expression.GetActionType(backdropType, scene));
            buildGeometry = Expression.Lambda<Action<object>>(Expression.Invoke(
                Expression.Constant(geometryRoot), typed, Expression.Constant(null, scene)), input).Compile();

            LocalBuilder defer = null;
            update = RuntimeIL.Rewrite(originalUpdate, null, delegate(ILGenerator il)
            {
                Entry(il);
                defer = il.DeclareLocal(typeof(bool));
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(BlackholeMesh).GetMethod("CanDefer"));
                il.Emit(OpCodes.Stloc, defer);
            }, null, delegate(ILGenerator il, int offset, Func<int, Label> label)
            {
                if (offset == StreamMesh || offset == SpiralMesh)
                {
                    il.Emit(OpCodes.Ldloc, defer);
                    il.Emit(OpCodes.Brtrue, label(offset == StreamMesh ? StreamNext : SpiralNext));
                }
                else if (offset == AfterSpirals)
                {
                    Label skip = il.DefineLabel();
                    il.Emit(OpCodes.Ldloc, defer);
                    il.Emit(OpCodes.Brfalse, skip);
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Call, typeof(BlackholeMesh).GetMethod("Request"));
                    il.MarkLabel(skip);
                }
            });
            updateRoot = update.CreateDelegate(Expression.GetActionType(backdropType, scene));
            render = RuntimeIL.Rewrite(originalRender, null, delegate(ILGenerator il)
            {
                Entry(il);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Call, typeof(BlackholeMesh).GetMethod("Prepare"));
            });
            renderRoot = render.CreateDelegate(Expression.GetActionType(backdropType, scene));
        }

        public static IntPtr[] Build(bool drawing)
        {
            try
            {
                Setup();
                return drawing ? new[] { originalRender.MethodHandle.Value, render.MethodHandle.Value }
                               : new[] { originalUpdate.MethodHandle.Value, update.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("blackhole-mesh: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        public static void Verify(bool drawing, bool patched)
        {
            object backdrop = FormatterServices.GetUninitializedObject(backdropType);
            GC.SuppressFinalize(backdrop);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) (drawing ? originalRender : originalUpdate).Invoke(backdrop, new object[] { null });
                else (drawing ? renderRoot : updateRoot).DynamicInvoke(backdrop, null);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Black-hole entry verification failed");
            }
            finally { verifying = false; }
            GC.KeepAlive(geometryRoot);
        }
    }

    public static class BlackholeMeshUpdate
    {
        public static IntPtr[] Build() { return BlackholeMesh.Build(false); }
        public static void VerifyReference() { BlackholeMesh.Verify(false, false); }
        public static void VerifyPatched() { BlackholeMesh.Verify(false, true); }
    }

    public static class BlackholeMeshRender
    {
        public static IntPtr[] Build() { return BlackholeMesh.Build(true); }
        public static void VerifyReference() { BlackholeMesh.Verify(true, false); }
        public static void VerifyPatched() { BlackholeMesh.Verify(true, true); }
    }
}
