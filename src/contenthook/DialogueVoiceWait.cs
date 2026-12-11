// Keep a cold voice load from consuming the opening words of a conversation.
// The textbox opens normally; only text progression waits, yielding each frame.
using System;
using System.Collections;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using System.Security.Cryptography;

namespace CelesteVita
{
    public static class DialogueVoiceWait
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static Func<object, object> instance, description;
        static Func<object, int> sampleState;
        static Func<object, bool> skipping;
        static MethodInfo original;
        static DynamicMethod replacement;
        static Delegate root;
        static bool verifying, trace;
        static int entries;

        public sealed class Gate : IEnumerator, IDisposable
        {
            readonly IEnumerator opening;
            readonly Func<bool> pending;
            readonly Func<int> clock;
            readonly Action<int, bool> report;
            readonly uint timeout;
            bool opened, waiting, finished, disposed;
            int began;

            public Gate(IEnumerator opening, Func<bool> pending, Func<int> clock,
                        uint timeout, Action<int, bool> report = null)
            {
                this.opening = opening;
                this.pending = pending;
                this.clock = clock;
                this.timeout = timeout;
                this.report = report;
            }

            public object Current { get { return opened ? null : opening.Current; } }

            public bool MoveNext()
            {
                if (finished || disposed)
                    return false;
                if (!opened)
                {
                    if (opening.MoveNext())
                        return true;
                    opened = true;
                }

                bool loading = pending();
                int now = clock();
                if (loading && !waiting)
                {
                    began = now;
                    waiting = true;
                }
                uint elapsed = waiting ? unchecked((uint) (now - began)) : 0;
                if (loading && elapsed < timeout)
                    return true;

                // An audio failure must never trap the player in a cutscene.
                finished = true;
                if (waiting && report != null)
                    report((int) elapsed, loading);
                return false;
            }

            public void Reset() { throw new NotSupportedException(); }

            public void Dispose()
            {
                if (disposed)
                    return;
                disposed = true;
                var cleanup = opening as IDisposable;
                if (cleanup != null)
                    cleanup.Dispose();
            }
        }

        static void Report(int milliseconds, bool timedOut)
        {
            if (trace || timedOut)
                Console.WriteLine("dialogue-voice: waited " + milliseconds + "ms" +
                    (timedOut ? "; audio timed out, continuing text" : "; voice ready"));
        }

        public static IEnumerator Wrap(IEnumerator opening, object textbox)
        {
            if (verifying)
            {
                entries++;
                return opening;
            }
            object voice = instance(textbox);
            object samples = voice == null ? null : description(voice);
            if (samples == null)
                return opening;
            return new Gate(opening,
                // SkipToPage drives the coroutine synchronously, without audio
                // updates. Preserve that path, including fast cutscene skipping.
                () => !skipping(textbox) && sampleState(samples) == 2,
                () => Environment.TickCount, 5000, Report);
        }

        public static IntPtr[] Build()
        {
            try
            {
                Assembly game = Assembly.Load("Celeste");
                Type textbox = game.GetType("Celeste.Textbox", true);
                original = textbox.GetMethod("EaseOpen", All);
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(
                        original.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant();
                    if (hash != "1b626cb3d91ee27ec76fbe95c524aec9aca3d3dd726fd1ac964fd7a987889b91")
                        throw new NotSupportedException("Unrecognized textbox opening");
                }

                var input = Expression.Parameter(typeof(object), "textbox");
                Expression self = Expression.Convert(input, textbox);
                Expression talker = Expression.Field(self, textbox.GetField("activeTalker", All));
                FieldInfo voiceField = talker.Type.GetField("instance", All);
                instance = Expression.Lambda<Func<object, object>>(Expression.Condition(
                    Expression.Equal(talker, Expression.Constant(null, talker.Type)),
                    Expression.Constant(null, typeof(object)),
                    Expression.Convert(Expression.Field(talker, voiceField), typeof(object))), input).Compile();
                skipping = Expression.Lambda<Func<object, bool>>(
                    Expression.Field(self, textbox.GetField("autoPressContinue", All)), input).Compile();

                MethodInfo getDescription = voiceField.FieldType.GetMethod("getDescription");
                Type descriptionType = getDescription.GetParameters()[0].ParameterType.GetElementType();
                var value = Expression.Parameter(typeof(object), "voice");
                var result = Expression.Variable(descriptionType, "description");
                Expression fetch = Expression.Call(Expression.Convert(value, voiceField.FieldType),
                    getDescription, result);
                description = Expression.Lambda<Func<object, object>>(Expression.Block(new[] { result },
                    Expression.Condition(Expression.Equal(Expression.Convert(fetch, typeof(int)), Expression.Constant(0)),
                        Expression.Convert(result, typeof(object)), Expression.Constant(null, typeof(object)))), value).Compile();

                MethodInfo getState = descriptionType.GetMethod("getSampleLoadingState");
                var state = Expression.Variable(getState.GetParameters()[0].ParameterType.GetElementType(), "state");
                Expression poll = Expression.Call(Expression.Convert(value, descriptionType), getState, state);
                sampleState = Expression.Lambda<Func<object, int>>(Expression.Block(new[] { state },
                    Expression.Condition(Expression.Equal(Expression.Convert(poll, typeof(int)), Expression.Constant(0)),
                        Expression.Convert(state, typeof(int)), Expression.Constant(-1))), value).Compile();

                replacement = RuntimeIL.Rewrite(original, null,
                    emitInstruction: delegate(ILGenerator il, OpCode code, object operand)
                    {
                        if (code != OpCodes.Ret)
                            return false;
                        il.Emit(OpCodes.Ldarg_0);
                        il.Emit(OpCodes.Call, typeof(DialogueVoiceWait).GetMethod("Wrap"));
                        il.Emit(OpCodes.Ret);
                        return true;
                    });
                root = replacement.CreateDelegate(Expression.GetFuncType(textbox, typeof(IEnumerator)));
                trace = File.Exists("ux0:data/Celeste/fmod-trace.txt");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("dialogue-voice: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        static void Verify(bool patched)
        {
            object textbox = FormatterServices.GetUninitializedObject(original.DeclaringType);
            verifying = true;
            entries = 0;
            try
            {
                object iterator = patched ? original.Invoke(textbox, null) : root.DynamicInvoke(textbox);
                if (!(iterator is IEnumerator) || entries != 1)
                    throw new InvalidOperationException("Dialogue wrapper did not run");
            }
            finally { verifying = false; }
            GC.KeepAlive(root);
        }

        public static void VerifyReference() { Verify(false); }
        public static void VerifyPatched() { Verify(true); }
    }
}
