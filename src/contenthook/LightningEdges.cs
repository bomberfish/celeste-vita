// Refresh decorative lightning edges immediately before drawing. Catch-up
// updates still run the lightning simulation, but share one visibility scan.
using System;
using System.Collections;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class LightningEdges
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;

        sealed class Pending
        {
            public object Hook;
            public Action Wrapper;
            public bool Dirty;
        }

        static readonly ConditionalWeakTable<object, Pending> pending =
            new ConditionalWeakTable<object, Pending>();
        static readonly ConditionalWeakTable<object, Pending>.CreateValueCallback attach = Attach;
        static Type rendererType, hookType;
        static MethodInfo original, beforeRender;
        static DynamicMethod replacement, immediate;
        static Delegate root, immediateRoot;
        static Func<object, IEnumerable> components;
        static Func<object, Action> getCallback;
        static Action<object, Action> setCallback;
        static Func<object, bool> visible;
        static Func<object, object> owner;
        static Action<object> refresh;
        static bool verifying, reported;
        static int verifiedEntries;

        static Pending Attach(object renderer)
        {
            var state = new Pending();
            foreach (object component in components(renderer))
            {
                if (component.GetType() != hookType)
                    continue;
                Action callback = getCallback(component);
                if (callback == null || callback.Method != beforeRender ||
                    !ReferenceEquals(callback.Target, renderer))
                    continue;

                state.Hook = component;
                state.Wrapper = delegate
                {
                    if (state.Dirty)
                    {
                        refresh(renderer);
                        state.Dirty = false;
                        if (!reported)
                        {
                            reported = true;
                            Console.WriteLine("lightning-edges: visibility refreshed before rendering; simulation retained");
                        }
                    }
                    callback();
                };
                setCallback(component, state.Wrapper);
                break;
            }
            return state;
        }

        public static bool Queue(object renderer, bool immediateRequest)
        {
            if (verifying)
            {
                verifiedEntries++;
                return true;
            }
            if (immediateRequest || renderer.GetType() != rendererType)
                return false;

            Pending state = pending.GetValue(renderer, attach);
            // A disabled, detached or replaced callback cannot consume the request.
            if (state.Hook == null || !visible(state.Hook) ||
                !ReferenceEquals(owner(state.Hook), renderer) ||
                !ReferenceEquals(getCallback(state.Hook), state.Wrapper))
                return false;
            state.Dirty = true;
            return true;
        }

        static void RequireHash(MethodInfo method, string expected)
        {
            using (var sha = SHA256.Create())
            {
                string hash = BitConverter.ToString(sha.ComputeHash(method.GetMethodBody().GetILAsByteArray()))
                    .Replace("-", "").ToLowerInvariant();
                if (hash != expected)
                    throw new NotSupportedException("Unrecognized lightning method: " + method.Name);
            }
        }

        public static IntPtr[] Build()
        {
            try
            {
                Assembly game = Assembly.Load("Celeste");
                rendererType = game.GetType("Celeste.LightningRenderer", true);
                hookType = game.GetType("Celeste.BeforeRenderHook", true);
                original = rendererType.GetMethod("ToggleEdges", new[] { typeof(bool) });
                beforeRender = rendererType.GetMethod("OnBeforeRender", All);
                RequireHash(original, "2b764647a9f0dd138dc3b6e1bc1cd7ae5b4798f5a27df9d5476c7a1326e9dca2");
                RequireHash(beforeRender, "3dd994765e1f272aa4a0448630af4bed17c9a61d120e4b9b64f04e8fded6acef");

                var input = Expression.Parameter(typeof(object), "input");
                var callback = Expression.Parameter(typeof(Action), "callback");
                Expression renderer = Expression.Convert(input, rendererType);
                Expression hook = Expression.Convert(input, hookType);
                components = Expression.Lambda<Func<object, IEnumerable>>(
                    Expression.Convert(Expression.Property(renderer, "Components"), typeof(IEnumerable)), input).Compile();
                getCallback = Expression.Lambda<Func<object, Action>>(
                    Expression.Field(hook, "Callback"), input).Compile();
                setCallback = Expression.Lambda<Action<object, Action>>(Expression.Block(
                    Expression.Assign(Expression.Field(hook, "Callback"), callback), Expression.Empty()),
                    input, callback).Compile();
                visible = Expression.Lambda<Func<object, bool>>(Expression.Field(hook, "Visible"), input).Compile();
                owner = Expression.Lambda<Func<object, object>>(
                    Expression.Convert(Expression.Property(hook, "Entity"), typeof(object)), input).Compile();

                immediate = RuntimeIL.Rewrite(original, null);
                immediateRoot = immediate.CreateDelegate(Expression.GetActionType(rendererType, typeof(bool)));
                refresh = Expression.Lambda<Action<object>>(Expression.Invoke(Expression.Constant(immediateRoot),
                    renderer, Expression.Constant(true)), input).Compile();
                replacement = RuntimeIL.Rewrite(original, null, delegate(ILGenerator il)
                {
                    Label body = il.DefineLabel();
                    il.Emit(OpCodes.Ldarg_0);
                    il.Emit(OpCodes.Ldarg_1);
                    il.Emit(OpCodes.Call, typeof(LightningEdges).GetMethod("Queue"));
                    il.Emit(OpCodes.Brfalse, body);
                    il.Emit(OpCodes.Ret);
                    il.MarkLabel(body);
                });
                root = replacement.CreateDelegate(Expression.GetActionType(rendererType, typeof(bool)));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("lightning-edges: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object renderer = FormatterServices.GetUninitializedObject(rendererType);
            GC.SuppressFinalize(renderer);
            verifying = true;
            verifiedEntries = 0;
            try
            {
                if (patched) original.Invoke(renderer, new object[] { false });
                else root.DynamicInvoke(renderer, false);
                if (verifiedEntries != 1)
                    throw new InvalidOperationException("Lightning visibility hook did not enter its wrapper");
            }
            finally { verifying = false; }
            GC.KeepAlive(immediateRoot);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
