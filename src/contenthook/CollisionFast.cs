// Compare ordinary hitboxes directly. Other collider types keep the supplied
// game's collision path, including its virtual dispatch and temporary positions.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class CollisionFast
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;

        public static string ShapeHash(Assembly game)
        {
            Type entity = game.GetType("Monocle.Entity", true);
            Type collider = game.GetType("Monocle.Collider", true);
            Type hitbox = game.GetType("Monocle.Hitbox", true);
            var methods = new List<MethodInfo> {
                entity.GetProperty("Collider").GetGetMethod(),
                collider.GetProperty("Entity").GetGetMethod(),
                collider.GetMethod("Collide", new[] { entity }),
                collider.GetMethod("Collide", new[] { collider }),
                hitbox.GetMethod("Collide", new[] { hitbox }),
                hitbox.GetMethod("Intersects", new[] { hitbox })
            };
            foreach (string edge in new[] { "Left", "Right", "Top", "Bottom" })
            {
                methods.Add(collider.GetProperty("Absolute" + edge).GetGetMethod());
                methods.Add(hitbox.GetProperty(edge).GetGetMethod());
            }
            methods.Add(hitbox.GetProperty("Width").GetGetMethod());
            methods.Add(hitbox.GetProperty("Height").GetGetMethod());
            var bytes = new List<byte>();
            foreach (MethodInfo method in methods)
            {
                byte[] body = method.GetMethodBody().GetILAsByteArray();
                bytes.AddRange(BitConverter.GetBytes(body.Length));
                bytes.AddRange(body);
            }
            using (var sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(bytes.ToArray())).Replace("-", "").ToLowerInvariant();
        }

        public static DynamicMethod Generate(MethodInfo source)
        {
            ParameterInfo[] parameters = source.GetParameters();
            if (!source.IsStatic || source.Name != "Check" || source.ReturnType != typeof(bool) ||
                (parameters.Length != 2 && parameters.Length != 3))
                throw new NotSupportedException("Unexpected collision signature");

            Type entity = source.Module.Assembly.GetType("Monocle.Entity", true);
            Type collider = source.Module.Assembly.GetType("Monocle.Collider", true);
            Type hitbox = source.Module.Assembly.GetType("Monocle.Hitbox", true);
            FieldInfo position = entity.GetField("Position", All);
            Type vector = position.FieldType;
            bool offset = parameters.Length == 3;
            if (parameters[0].ParameterType != entity || parameters[1].ParameterType != entity ||
                (offset && parameters[2].ParameterType != vector))
                throw new NotSupportedException("Expected entity-pair collision");

            MethodInfo getCollider = entity.GetProperty("Collider").GetGetMethod();
            MethodInfo getOwner = collider.GetProperty("Entity").GetGetMethod();
            if (getCollider.IsVirtual || getOwner.IsVirtual)
                throw new NotSupportedException("Collider ownership getters must be nonvirtual");
            MethodInfo getType = typeof(object).GetMethod("GetType");
            MethodInfo fromHandle = typeof(Type).GetMethod("GetTypeFromHandle");

            return RuntimeIL.Rewrite(source, null, delegate(ILGenerator il)
            {
                LocalBuilder first = il.DeclareLocal(hitbox);
                LocalBuilder second = il.DeclareLocal(hitbox);
                Label fallback = il.DefineLabel();
                Label miss = il.DefineLabel();

                // Most offscreen hazards are not collidable. Reject them before
                // inspecting either shape; the checked Collider getter is pure.
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Brfalse, fallback);
                il.Emit(OpCodes.Ldarg_1);
                il.Emit(OpCodes.Brfalse, fallback);
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldarg_1);
                il.Emit(OpCodes.Beq, miss);
                il.Emit(OpCodes.Ldarg_1);
                il.Emit(OpCodes.Ldfld, entity.GetField("Collidable"));
                il.Emit(OpCodes.Brfalse, miss);

                // Null entities, subclasses and shared colliders use the original
                // path. An offset check must not move a collider owned by another entity.
                for (int index = 0; index < 2; index++)
                {
                    LocalBuilder box = index == 0 ? first : second;
                    il.Emit(OpCodes.Ldarg, (short) index);
                    il.Emit(OpCodes.Call, getCollider);
                    il.Emit(OpCodes.Isinst, hitbox);
                    il.Emit(OpCodes.Stloc, box);
                    il.Emit(OpCodes.Ldloc, box);
                    il.Emit(OpCodes.Brfalse, fallback);
                    il.Emit(OpCodes.Ldloc, box);
                    il.Emit(OpCodes.Call, getType);
                    il.Emit(OpCodes.Ldtoken, hitbox);
                    il.Emit(OpCodes.Call, fromHandle);
                    il.Emit(OpCodes.Bne_Un, fallback);
                    il.Emit(OpCodes.Ldloc, box);
                    il.Emit(OpCodes.Call, getOwner);
                    il.Emit(OpCodes.Ldarg, (short) index);
                    il.Emit(OpCodes.Bne_Un, fallback);
                }

                Action<LocalBuilder, int, string, bool> edge = delegate(LocalBuilder box, int index,
                                                                       string axis, bool far)
                {
                    il.Emit(OpCodes.Ldloc, box);
                    il.Emit(OpCodes.Ldflda, collider.GetField("Position"));
                    il.Emit(OpCodes.Ldfld, vector.GetField(axis));
                    if (far)
                    {
                        il.Emit(OpCodes.Ldloc, box);
                        il.Emit(OpCodes.Ldfld, hitbox.GetField(axis == "X" ? "width" : "height", All));
                        il.Emit(OpCodes.Add);
                    }
                    if (offset && index == 0)
                        il.Emit(OpCodes.Ldarga_S, (byte) 2);
                    else
                    {
                        il.Emit(OpCodes.Ldarg, (short) index);
                        il.Emit(OpCodes.Ldflda, position);
                    }
                    il.Emit(OpCodes.Ldfld, vector.GetField(axis));
                    // Preserve (local edge + entity position), including float rounding.
                    il.Emit(OpCodes.Add);
                };

                edge(first, 0, "X", false);
                edge(second, 1, "X", true);
                il.Emit(OpCodes.Bge_Un, miss);
                edge(first, 0, "X", true);
                edge(second, 1, "X", false);
                il.Emit(OpCodes.Ble_Un, miss);
                edge(first, 0, "Y", true);
                edge(second, 1, "Y", false);
                il.Emit(OpCodes.Ble_Un, miss);
                edge(first, 0, "Y", false);
                edge(second, 1, "Y", true);
                il.Emit(OpCodes.Bge_Un, miss);
                il.Emit(OpCodes.Ldc_I4_1);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(miss);
                il.Emit(OpCodes.Ldc_I4_0);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(fallback);
            });
        }

        internal sealed class Entry
        {
            readonly bool offset;
            MethodInfo original;
            DynamicMethod replacement;
            MethodInfo compiled;
            Delegate root;
            readonly List<object[]> cases = new List<object[]>();
            readonly List<bool> expected = new List<bool>();

            internal Entry(bool offset) { this.offset = offset; }

            internal IntPtr[] Build()
            {
                try
                {
                    Assembly game = Assembly.Load("Celeste");
                    // The shortcut also depends on the supplied shape getters and
                    // dispatch methods, not just the public Check entry points.
                    if (ShapeHash(game) != "a91b8aafdcade07589c6ba5c88cdf8fd4542517048ee7c2394bf52abd83687b8")
                        throw new NotSupportedException("Unrecognized hitbox collision implementation");
                    Type entity = game.GetType("Monocle.Entity", true);
                    Type vector = entity.GetField("Position").FieldType;
                    Type[] signature = offset ? new[] { entity, entity, vector } : new[] { entity, entity };
                    original = game.GetType("Monocle.Collide", true).GetMethod("Check", signature);
                    using (var sha = SHA256.Create())
                    {
                        string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                            .Replace("-", "").ToLowerInvariant();
                        string known = offset ? "c307ec6846a190fc63f7ddcd35eafb426098d2d13313d937e856ac55ef93b526"
                                              : "fa20dbb64e1832c9ea83df86a4782d2c748fcfd5875199a54903b8dcd4433ee2";
                        if (hash != known)
                            throw new NotSupportedException("Unrecognized entity collision body");
                    }
                    replacement = Generate(original);
                    var delegateTypes = new List<Type>(signature);
                    delegateTypes.Add(typeof(bool));
                    root = replacement.CreateDelegate(Expression.GetFuncType(delegateTypes.ToArray()));
                    PrepareChecks(entity, vector, game.GetType("Monocle.Hitbox", true));
                    // The compiled equivalent (src/fasthook/CollideFast.cs), when installed.
                    Type fast = CompiledHooks.Type("CelesteVita.Fast.CollideFast");
                    if (fast != null)
                    {
                        compiled = fast.GetMethod(offset ? "CheckAt" : "Check");
                        Console.WriteLine("collision-fast: compiled " + compiled.Name);
                    }
                    return new[] { original.MethodHandle.Value,
                                   compiled != null ? compiled.MethodHandle.Value : replacement.MethodHandle.Value };
                }
                catch (Exception error)
                {
                    Console.WriteLine("collision-fast: setup failed; original retained: " + error);
                    return new IntPtr[0];
                }
            }

            void PrepareChecks(Type entity, Type vector, Type hitbox)
            {
                cases.Clear();
                expected.Clear();
                foreach (float x in new[] { -20f, -8f, -7.5f, 0f, 7.5f, 8f, 20f })
                {
                    object a = Activator.CreateInstance(entity);
                    object b = Activator.CreateInstance(entity);
                    entity.GetProperty("Collider").SetValue(a,
                        Activator.CreateInstance(hitbox, 8f, 8f, 0f, 0f), null);
                    entity.GetProperty("Collider").SetValue(b,
                        Activator.CreateInstance(hitbox, 8f, 8f, 0f, 0f), null);
                    entity.GetField("Position").SetValue(b, Activator.CreateInstance(vector, x, 1f));
                    object[] args = offset ? new[] { a, b, Activator.CreateInstance(vector, 0f, 1f) }
                                           : new[] { a, b };
                    cases.Add(args);
                    expected.Add((bool) original.Invoke(null, args));
                }
            }

            internal void Verify(bool patched)
            {
                for (int i = 0; i < cases.Count; i++)
                {
                    FieldInfo position = cases[i][0].GetType().GetField("Position");
                    object before = position.GetValue(cases[i][0]);
                    bool actual = patched ? (bool) original.Invoke(null, cases[i])
                                : compiled != null ? (bool) compiled.Invoke(null, cases[i])
                                : (bool) root.DynamicInvoke(cases[i]);
                    if (actual != expected[i] || !before.Equals(position.GetValue(cases[i][0])))
                        throw new InvalidOperationException("Hitbox collision or position changed");
                }
                GC.KeepAlive(root);
            }
        }
    }

    public static class CollisionPair
    {
        static readonly CollisionFast.Entry Entry = new CollisionFast.Entry(false);
        public static IntPtr[] Build() { return Entry.Build(); }
        public static void VerifyReference() { Entry.Verify(false); }
        public static void VerifyPatched() { Entry.Verify(true); }
    }

    public static class CollisionAt
    {
        static readonly CollisionFast.Entry Entry = new CollisionFast.Entry(true);
        public static IntPtr[] Build() { return Entry.Build(); }
        public static void VerifyReference() { Entry.Verify(false); }
        public static void VerifyPatched() { Entry.Verify(true); }
    }
}
