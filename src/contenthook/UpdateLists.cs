// Avoid per-item enumerator calls in entity/component traversal. Preserve
// visibility, update order, component locks and list mutation checks.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class UpdateLists
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;

        static void SetLock(ILGenerator il, Type owner, FieldInfo size, MethodInfo setter,
                            int mode, bool fast)
        {
            Label normal = il.DefineLabel();
            Label done = il.DefineLabel();
            if (fast)
            {
                // The verified setter only stores the mode when both queues
                // are empty. Pending lifecycle callbacks use it unchanged.
                foreach (string pending in new[] { "toAdd", "toRemove" })
                {
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Ldfld, owner.GetField(pending, All));
                    il.Emit(OpCodes.Ldfld, size);
                    il.Emit(OpCodes.Brtrue, normal);
                }
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldc_I4, mode);
                il.Emit(OpCodes.Stfld, owner.GetField("lockMode", All));
                il.Emit(OpCodes.Br, done);
            }
            il.MarkLabel(normal);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldc_I4, mode);
            il.Emit(OpCodes.Call, setter);
            il.MarkLabel(done);
        }

        public static DynamicMethod Generate(MethodInfo source, bool idleComponents = false,
                                             bool fastLocks = false)
        {
            Type owner = source.DeclaringType;
            bool components = owner.FullName == "Monocle.ComponentList";
            bool render = source.Name == "Render" || source.Name == "RenderExcept";
            bool excludeTags = source.Name == "RenderExcept";
            MethodBody body = source.GetMethodBody();
            if (body.ExceptionHandlingClauses.Count != 1)
                throw new NotSupportedException("Unrecognized update cleanup");
            ExceptionHandlingClause cleanup = body.ExceptionHandlingClauses[0];
            if (cleanup.Flags != ExceptionHandlingClauseOptions.Finally ||
                cleanup.TryOffset != (components ? 19 : 12) ||
                cleanup.TryLength != (excludeTags ? 44 : 35) ||
                cleanup.HandlerOffset != (components ? 54 : excludeTags ? 56 : 47) ||
                cleanup.HandlerLength != 14)
                throw new NotSupportedException("Unrecognized update cleanup");
            string known = null;
            if (components && !excludeTags)
            {
                known = render
                    ? "aaff1c03e4d75141e9ea85f09a8733a9a8647772a974f9e607796bfc3d4749d6"
                    : "fba0eed098f3243a6017205a80f6675cc339b1cbf315379357b5d52a17725e27";
            }
            else if (owner.FullName == "Monocle.EntityList")
            {
                if (excludeTags)
                    known = "fc00f4560aa6f37a804aca2eee6471b326aed56901b297f77f234cf7d58b37df";
                else if (render)
                    known = "f108d3f75a23003ed047355032719037d149cd71c377e3bdfb5ae03c3719679e";
                else
                    known = "674c965d00a55a045c2d82afdb8b8ce1c0d448ae9d206ff2c54b7d6ca2570a7b";
            }
            using (var sha = SHA256.Create())
            {
                string hash = BitConverter.ToString(sha.ComputeHash(
                    source.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant();
                if ((!render && source.Name != "Update") || hash != known)
                    throw new NotSupportedException("Unrecognized update loop");
            }

            FieldInfo entries = owner.GetField(components ? "components" : "entities", All);
            Type list = entries.FieldType;
            Type element = list.GetGenericArguments()[0];
            FieldInfo items = list.GetField("_items", All);
            FieldInfo size = list.GetField("_size", All);
            FieldInfo version = list.GetField("_version", All);
            byte[] dispose = list.GetMethod("GetEnumerator").ReturnType.GetMethod("Dispose")
                .GetMethodBody().GetILAsByteArray();
            if (list.GetGenericTypeDefinition() != typeof(List<>) ||
                items == null || size == null || version == null ||
                items.FieldType != element.MakeArrayType() || size.FieldType != typeof(int) ||
                version.FieldType != typeof(int) || dispose.Length != 1 || dispose[0] != 0x2a)
                throw new NotSupportedException("Unrecognized update list layout or cleanup");

            var result = new DynamicMethod("Vita" + owner.Name + source.Name, typeof(void),
                excludeTags ? new[] { owner, typeof(int) } : new[] { owner }, owner, true);
            ILGenerator il = result.GetILGenerator();
            LocalBuilder values = il.DeclareLocal(list);
            LocalBuilder savedVersion = il.DeclareLocal(typeof(int));
            LocalBuilder index = il.DeclareLocal(typeof(int));
            LocalBuilder current = il.DeclareLocal(element);
            Label next = il.DefineLabel();
            Label unchanged = il.DefineLabel();
            Label advance = il.DefineLabel();
            Label done = il.DefineLabel();
            MethodInfo setLock = components ? owner.GetProperty("LockMode", All).GetSetMethod(true) : null;

            if (components && (idleComponents || fastLocks))
            {
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(
                        setLock.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant();
                    if (hash != "3a84817e46fb417d65e4432de75e35f41cbcd48d27a5d1d8b2b6c232d9e600f7")
                        throw new NotSupportedException("Unrecognized component lock setter");
                }
            }

            if (idleComponents && components && !render)
            {
                Label normal = il.DefineLabel();
                Label idle = il.DefineLabel();

                // With no queued changes, cycling an open lock has no effect.
                // Most clutter/decal lists contain one inactive Image.
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, owner.GetField("lockMode", All));
                il.Emit(OpCodes.Brtrue, normal);
                foreach (string pending in new[] { "toAdd", "toRemove" })
                {
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Ldfld, owner.GetField(pending, All));
                    il.Emit(OpCodes.Ldfld, size);
                    il.Emit(OpCodes.Brtrue, normal);
                }
                il.Emit(OpCodes.Ldarg_0);
                il.Emit(OpCodes.Ldfld, entries);
                il.Emit(OpCodes.Stloc, values);
                il.Emit(OpCodes.Ldloc, values);
                il.Emit(OpCodes.Ldfld, size);
                il.Emit(OpCodes.Brfalse, idle);
                il.Emit(OpCodes.Ldloc, values);
                il.Emit(OpCodes.Ldfld, size);
                il.Emit(OpCodes.Ldc_I4_1);
                il.Emit(OpCodes.Bne_Un, normal);
                il.Emit(OpCodes.Ldloc, values);
                il.Emit(OpCodes.Ldfld, items);
                il.Emit(OpCodes.Ldc_I4_0);
                il.Emit(OpCodes.Ldelem_Ref);
                il.Emit(OpCodes.Ldfld, element.GetField("Active"));
                il.Emit(OpCodes.Brtrue, normal);
                il.MarkLabel(idle);
                il.Emit(OpCodes.Ret);
                il.MarkLabel(normal);
            }

            if (components)
                SetLock(il, owner, size, setLock, render ? 2 : 1, fastLocks);
            il.Emit(OpCodes.Ldarg_0);
            il.Emit(OpCodes.Ldfld, entries);
            il.Emit(OpCodes.Stloc, values);
            il.Emit(OpCodes.Ldloc, values);
            il.Emit(OpCodes.Ldfld, version);
            il.Emit(OpCodes.Stloc, savedVersion);
            il.Emit(OpCodes.Ldc_I4_0);
            il.Emit(OpCodes.Stloc, index);

            // The supplied finally only disposes this concrete list enumerator;
            // its empty Dispose is verified above. No game cleanup is omitted.
            il.MarkLabel(next);
            il.Emit(OpCodes.Ldloc, savedVersion);
            il.Emit(OpCodes.Ldloc, values);
            il.Emit(OpCodes.Ldfld, version);
            il.Emit(OpCodes.Beq, unchanged);
            il.Emit(OpCodes.Ldstr, "Collection was modified; enumeration operation may not execute.");
            il.Emit(OpCodes.Newobj, typeof(InvalidOperationException).GetConstructor(new[] { typeof(string) }));
            il.Emit(OpCodes.Throw);
            il.MarkLabel(unchanged);
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldloc, values);
            il.Emit(OpCodes.Ldfld, size);
            il.Emit(OpCodes.Bge_Un, done);
            il.Emit(OpCodes.Ldloc, values);
            il.Emit(OpCodes.Ldfld, items);
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldelem_Ref);
            il.Emit(OpCodes.Stloc, current);
            il.Emit(OpCodes.Ldloc, current);
            il.Emit(OpCodes.Ldfld, element.GetField(render ? "Visible" : "Active"));
            il.Emit(OpCodes.Brfalse, advance);
            if (excludeTags)
            {
                il.Emit(OpCodes.Ldloc, current);
                il.Emit(OpCodes.Ldarg_1);
                il.Emit(OpCodes.Call, element.GetMethod("TagCheck"));
                il.Emit(OpCodes.Brtrue, advance);
            }
            il.Emit(OpCodes.Ldloc, current);
            il.Emit(OpCodes.Callvirt, element.GetMethod(render ? "Render" : "Update"));
            il.MarkLabel(advance);
            il.Emit(OpCodes.Ldloc, index);
            il.Emit(OpCodes.Ldc_I4_1);
            il.Emit(OpCodes.Add);
            il.Emit(OpCodes.Stloc, index);
            il.Emit(OpCodes.Br, next);
            il.MarkLabel(done);
            if (components)
            {
                // As in the game, callbacks that throw leave the lock in place.
                // Normal completion applies queued lifecycle callbacks here.
                SetLock(il, owner, size, setLock, 0, fastLocks);
            }
            il.Emit(OpCodes.Ret);
            return result;
        }

        internal sealed class Entry
        {
            readonly string name;
            readonly string method;
            MethodInfo original;
            DynamicMethod replacement;
            MethodInfo compiled;
            Delegate root;
            object fixture;
            FieldInfo entries;
            readonly List<object> members = new List<object>();

            internal Entry(string name, string method = "Update")
            {
                this.name = name;
                this.method = method;
            }

            internal IntPtr[] Build()
            {
                try
                {
                    Assembly game = Assembly.Load("Celeste");
                    Type owner = game.GetType(name, true);
                    original = owner.GetMethod(method, All);
                    bool idle = method == "Update" && name == "Monocle.ComponentList" &&
                        System.IO.File.Exists("ux0:data/Celeste/component-idle.txt");
                    bool fastLocks = name == "Monocle.ComponentList" &&
                        System.IO.File.Exists("ux0:data/Celeste/component-locks.txt");
                    replacement = Generate(original, idle, fastLocks);
                    if (idle)
                        Console.WriteLine("component-idle: empty and inactive updates enabled");
                    if (fastLocks)
                        Console.WriteLine("component-locks: empty queue lock changes inlined");
                    root = replacement.CreateDelegate(method == "RenderExcept"
                        ? Expression.GetActionType(owner, typeof(int))
                        : Expression.GetActionType(owner));
                    // The compiled equivalent (src/fasthook/ListsFast.cs), when installed.
                    // Generate above has already checked the game's loop by IL hash.
                    Type fast = CompiledHooks.Type("CelesteVita.Fast.ListsFast");
                    if (fast != null)
                    {
                        if (method == "RenderExcept")
                            RuntimeShape.RequireHash(game.GetType("Monocle.Entity", true).GetMethod("TagCheck"),
                                "e3af0a8cc73f49a3aac2a9e27ea21f16074d2b5af1e0335d33811a45433b50d0");
                        compiled = fast.GetMethod(name == "Monocle.ComponentList"
                            ? (method == "Update" ? "ComponentListUpdate" : "ComponentListRender")
                            : (method == "Update" ? "EntityListUpdate" : "EntityListRenderExcept"));
                        if (idle) fast.GetField("IdleComponents").SetValue(null, true);
                        if (fastLocks) fast.GetField("FastLocks").SetValue(null, true);
                        if (System.IO.File.Exists("ux0:data/Celeste/entity-timing.txt"))
                            fast.GetField("Timing").SetValue(null, true);
                        if (name == "Monocle.EntityList" && method == "Update" &&
                            System.IO.File.Exists(CompiledHooks.Root + "hidden-spinners.txt"))
                            HiddenSpinnerCheck.Enable(fast);
                        Console.WriteLine("update-lists: compiled " + compiled.Name);
                    }
                    bool components = name == "Monocle.ComponentList";
                    if (components)
                    {
                        object parent = Activator.CreateInstance(game.GetType("Monocle.Entity", true));
                        fixture = parent.GetType().GetProperty("Components").GetValue(parent, null);
                    }
                    else
                    {
                        fixture = Activator.CreateInstance(owner, All, null, new object[] { null }, null);
                    }
                    entries = owner.GetField(components ? "components" : "entities", All);
                    Type element = entries.FieldType.GetGenericArguments()[0];
                    members.Clear();
                    for (int i = 0; i < 3; i++)
                    {
                        object item = components ? Activator.CreateInstance(element, true, false)
                                                 : Activator.CreateInstance(element);
                        element.GetField(method == "Update" ? "Active" : "Visible").SetValue(item, i != 1);
                        members.Add(item);
                    }
                    return new[] { original.MethodHandle.Value,
                                   compiled != null ? compiled.MethodHandle.Value : replacement.MethodHandle.Value };
                }
                catch (Exception error)
                {
                    Console.WriteLine("update-lists: setup failed; original retained: " + error);
                    return new IntPtr[0];
                }
            }

            internal void Verify(bool patched)
            {
                IList list = (IList) entries.GetValue(fixture);
                list.Clear();
                foreach (object item in members) list.Add(item);
                if (method == "RenderExcept")
                {
                    if (patched) original.Invoke(fixture, new object[] { 1 });
                    else if (compiled != null) compiled.Invoke(null, new object[] { fixture, 1 });
                    else root.DynamicInvoke(fixture, 1);
                }
                else
                {
                    if (patched) original.Invoke(fixture, null);
                    else if (compiled != null) compiled.Invoke(null, new object[] { fixture });
                    else root.DynamicInvoke(fixture);
                }
                if (list.Count != members.Count)
                    throw new InvalidOperationException("Update changed list membership");
                for (int i = 0; i < list.Count; i++)
                    if (!ReferenceEquals(list[i], members[i]))
                        throw new InvalidOperationException("Update changed list order");
                GC.KeepAlive(root);
            }
        }
    }

    public static class EntityListUpdate
    {
        static readonly UpdateLists.Entry entry = new UpdateLists.Entry("Monocle.EntityList");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }

    public static class ComponentListUpdate
    {
        static readonly UpdateLists.Entry entry = new UpdateLists.Entry("Monocle.ComponentList");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }

    public static class EntityListRender
    {
        static readonly UpdateLists.Entry entry = new UpdateLists.Entry("Monocle.EntityList", "RenderExcept");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }

    public static class ComponentListRender
    {
        static readonly UpdateLists.Entry entry = new UpdateLists.Entry("Monocle.ComponentList", "Render");
        public static IntPtr[] Build() { return entry.Build(); }
        public static void VerifyReference() { entry.Verify(false); }
        public static void VerifyPatched() { entry.Verify(true); }
    }

    // ListsFast.StaysHidden: the out-of-view branch of CrystalStaticSpinner.Update
    // done inside the entity loop. Guarded by IL hash, then compared with the
    // game's Update on real spinners against a camera, around all four view
    // edges (in-view spinners must be left to the game, untouched).
    static class HiddenSpinnerCheck
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;

        internal static void Enable(Type fast)
        {
            try
            {
                Assembly game = Assembly.Load("Celeste"), fna = Assembly.Load("FNA");
                Type spinner = game.GetType("Celeste.CrystalStaticSpinner", true), entity = game.GetType("Monocle.Entity", true);
                Type camera = game.GetType("Monocle.Camera", true), level = game.GetType("Celeste.Level", true);
                Type vector = fna.GetType("Microsoft.Xna.Framework.Vector2", true);
                MethodInfo update = spinner.GetMethod("Update", Type.EmptyTypes);
                RuntimeShape.RequireHash(update, "b8bf15600fe242083e3dedcd12e0f7cb082fe964f5c930e9dbcc993f66e8c362");
                RuntimeShape.RequireHash(spinner.GetMethod("InView", All), "a9f17a56558267cd0a1d739e50f35d6092b7303b2fc26c74a88d0b5d0a580322");
                RuntimeShape.RequireHash(entity.GetProperty("X").GetGetMethod(), "0cc71bdf107fee68b75901698e741a20f2028e4b5658228d8d37bdee68c9b3b2");
                RuntimeShape.RequireHash(entity.GetProperty("Y").GetGetMethod(), "2ea4c79f6c72004924129d7e058a5bb89e519f3c691cbc099f9b25cc98de4b36");
                RuntimeShape.RequireHash(camera.GetProperty("X").GetGetMethod(), "18396bcc845660663f95e9663b827aeba129ee7125906f02d2f4b525f7cf232b");
                RuntimeShape.RequireHash(camera.GetProperty("Y").GetGetMethod(), "79938ed2d51190338d9a1ecdb199c6d852ab82c0529a5886e79cd6f3f7543c85");
                MethodInfo staysHidden = fast.GetMethod("StaysHidden");
                object scene = System.Runtime.Serialization.FormatterServices.GetUninitializedObject(level);
                object cam = Activator.CreateInstance(camera, 320, 180);
                level.GetField("Camera").SetValue(scene, cam);
                // Uninitialized: the constructor needs Tags, set up later in startup;
                // the hidden branch reads only the fields set below.
                object s = System.Runtime.Serialization.FormatterServices.GetUninitializedObject(spinner);
                entity.GetProperty("Scene").GetSetMethod(true).Invoke(s, new[] { scene });
                object filler = Activator.CreateInstance(entity, Activator.CreateInstance(vector, 0f, 0f));
                FieldInfo fillerField = spinner.GetField("filler", All), position = entity.GetField("Position");
                FieldInfo visible = entity.GetField("Visible"), collidable = entity.GetField("Collidable");
                var rng = new Random(12345);
                int hidden = 0, shown = 0;
                float[] edges = { -16f, 336f };
                for (int c = 0; c < 400; c++)
                {
                    float cx = rng.Next(-2000, 2000) + (c % 3) * 0.5f, cy = rng.Next(-2000, 2000) + (c % 5) * 0.25f;
                    camera.GetProperty("Position").SetValue(cam, Activator.CreateInstance(vector, cx, cy), null);
                    // Near an edge (exactly on it every few cases), or anywhere.
                    float x = c % 2 == 0 ? cx + edges[rng.Next(2)] + (c % 8 == 0 ? 0f : rng.Next(-3, 4) * 0.5f) : cx + rng.Next(-100, 420);
                    float y = c % 2 == 1 ? cy + (rng.Next(2) == 0 ? -16f : 196f) + (c % 7 == 1 ? 0f : rng.Next(-3, 4) * 0.5f) : cy + rng.Next(-100, 300);
                    object at = Activator.CreateInstance(vector, x, y);
                    bool withFiller = c % 4 != 3;
                    position.SetValue(s, at);
                    visible.SetValue(s, false);
                    collidable.SetValue(s, true);
                    fillerField.SetValue(s, withFiller ? filler : null);
                    position.SetValue(filler, Activator.CreateInstance(vector, 1f, 2f));
                    bool stays = (bool) staysHidden.Invoke(null, new[] { s });
                    object gotFiller = position.GetValue(filler);
                    bool gotCollidable = (bool) collidable.GetValue(s), gotVisible = (bool) visible.GetValue(s);
                    bool inView = (bool) spinner.GetMethod("InView", All).Invoke(s, null);
                    if (inView)
                    {
                        // Must decline without touching anything.
                        if (stays || !gotCollidable || gotVisible || !gotFiller.Equals(Activator.CreateInstance(vector, 1f, 2f)))
                            throw new Exception("hidden-spinners: in-view spinner at " + at + " (camera " + cx + "," + cy + ") was handled");
                        shown++;
                        continue;
                    }
                    if (!stays)
                        throw new Exception("hidden-spinners: out-of-view spinner at " + at + " declined");
                    // The game's Update from the same state.
                    visible.SetValue(s, false);
                    collidable.SetValue(s, true);
                    position.SetValue(filler, Activator.CreateInstance(vector, 1f, 2f));
                    update.Invoke(s, null);
                    if ((bool) collidable.GetValue(s) != gotCollidable || (bool) visible.GetValue(s) != gotVisible ||
                        !position.GetValue(filler).Equals(gotFiller))
                        throw new Exception("hidden-spinners: spinner at " + at + " differs from the game's Update");
                    hidden++;
                }
                if (hidden < 50 || shown < 50)
                    throw new Exception("hidden-spinners: check covered " + hidden + " hidden and " + shown + " in-view cases");
                fast.GetField("HiddenSpinner").SetValue(null, spinner);
                Console.WriteLine("hidden-spinners: enabled (" + hidden + " out-of-view and " + shown + " in-view cases match)");
            }
            catch (Exception e)
            {
                Console.WriteLine("hidden-spinners: setup failed; not enabled: " + e);
            }
        }
    }
}
