// Runtime-generated implementations of the two scaled SpriteBatch.Draw overloads.
// They retain the original float operation order, but read Nullable<Rectangle>
// once and skip general Sign/Abs/Max and trigonometry for ordinary positive,
// unrotated sprites. Queue mode appends deferred sprites directly to FNA's arrays;
// sorting, immediate draws and growth use its original PushSprite. No compile-time
// game/FNA reference or unmanaged object access.
using System;
using System.Collections.Generic;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;

namespace CelesteVita
{
    public static class SpriteFastPath
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        static readonly List<Delegate> roots = new List<Delegate>();
        static readonly List<MethodInfo> sourceMethods = new List<MethodInfo>();
        static readonly List<MethodInfo> replacements = new List<MethodInfo>();

        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public static float SourceExtent(int size, float textureSize)
        {
            if (size > 0) return (float)size / textureSize;
            // Including the zero-sized and int.MinValue behavior of the original.
            return (float)Math.Sign(size) * Math.Max(Math.Abs(size), 1.1920929E-07f) / textureSize;
        }

        static void Arg(ILGenerator il, int n) { il.Emit(OpCodes.Ldarg, (short)n); }
        static void Component(ILGenerator il, int arg, Type type, string field)
        { Arg(il, arg); il.Emit(OpCodes.Ldfld, type.GetField(field)); }
        static void RectField(ILGenerator il, LocalBuilder rect, string field)
        { il.Emit(OpCodes.Ldloc, rect); il.Emit(OpCodes.Ldfld, rect.LocalType.GetField(field)); }

        public static DynamicMethod Generate(MethodInfo original) { return Generate(original, false); }

        public static DynamicMethod Generate(MethodInfo original, bool queue)
        {
            return Generate(original, queue, false);
        }

        public static DynamicMethod Generate(MethodInfo original, bool queue, bool cardinalAngles)
        {
            ParameterInfo[] parameters = original.GetParameters();
            Type batch = original.DeclaringType, texture = parameters[0].ParameterType;
            Type vector = parameters[1].ParameterType, nullable = parameters[2].ParameterType;
            Type rectangle = Nullable.GetUnderlyingType(nullable);
            bool scalar = parameters[6].ParameterType == typeof(float);
            // Crystal Images use vector scale. Keep the rotating dust sprites'
            // scalar overload free of quarter-turn comparisons.
            cardinalAngles &= !scalar;
            if (original.Name != "Draw" || original.IsStatic || original.ReturnType != typeof(void) ||
                parameters.Length != 9 || rectangle == null ||
                vector.FullName != "Microsoft.Xna.Framework.Vector2" ||
                rectangle.FullName != "Microsoft.Xna.Framework.Rectangle" ||
                (!scalar && parameters[6].ParameterType != vector))
                throw new InvalidOperationException("Unsupported SpriteBatch.Draw signature");
            Type[] signature = new Type[10]; signature[0] = batch;
            for (int i = 0; i < 9; i++) signature[i + 1] = parameters[i].ParameterType;
            DynamicMethod method = new DynamicMethod("VitaSpriteDraw" + (scalar ? "Scalar" : "Vector"),
                typeof(void), signature, batch, true);
            ILGenerator il = method.GetILGenerator();
            LocalBuilder rect = il.DeclareLocal(rectangle);
            LocalBuilder tw = il.DeclareLocal(typeof(float)), th = il.DeclareLocal(typeof(float));
            LocalBuilder sx = il.DeclareLocal(typeof(float)), sy = il.DeclareLocal(typeof(float));
            LocalBuilder sw = il.DeclareLocal(typeof(float)), sh = il.DeclareLocal(typeof(float));
            LocalBuilder dw = il.DeclareLocal(typeof(float)), dh = il.DeclareLocal(typeof(float));
            LocalBuilder sin = il.DeclareLocal(typeof(float)), cos = il.DeclareLocal(typeof(float));
            Arg(il, 0); il.Emit(OpCodes.Ldstr, "Draw"); il.Emit(OpCodes.Call, batch.GetMethod("CheckBegin", All));
            Arg(il, 1); il.Emit(OpCodes.Callvirt, texture.GetProperty("Width").GetGetMethod()); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Stloc, tw);
            Arg(il, 1); il.Emit(OpCodes.Callvirt, texture.GetProperty("Height").GetGetMethod()); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Stloc, th);
            Label noRect = il.DefineLabel(), rectDone = il.DefineLabel();
            il.Emit(OpCodes.Ldarga, (short)3); il.Emit(OpCodes.Call, nullable.GetProperty("HasValue").GetGetMethod()); il.Emit(OpCodes.Brfalse, noRect);
            il.Emit(OpCodes.Ldarga, (short)3); il.Emit(OpCodes.Call, nullable.GetProperty("Value").GetGetMethod()); il.Emit(OpCodes.Stloc, rect);
            foreach (string axis in new[] {"X", "Y"}) {
                bool x = axis == "X";
                RectField(il, rect, axis); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Ldloc, x ? tw : th); il.Emit(OpCodes.Div); il.Emit(OpCodes.Stloc, x ? sx : sy);
                RectField(il, rect, x ? "Width" : "Height"); il.Emit(OpCodes.Ldloc, x ? tw : th);
                il.Emit(OpCodes.Call, typeof(SpriteFastPath).GetMethod("SourceExtent")); il.Emit(OpCodes.Stloc, x ? sw : sh);
                if (scalar) Arg(il, 7); else Component(il, 7, vector, axis);
                RectField(il, rect, x ? "Width" : "Height"); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Mul); il.Emit(OpCodes.Stloc, x ? dw : dh);
            }
            il.Emit(OpCodes.Br, rectDone); il.MarkLabel(noRect);
            il.Emit(OpCodes.Ldc_R4, 0f); il.Emit(OpCodes.Stloc, sx); il.Emit(OpCodes.Ldc_R4, 0f); il.Emit(OpCodes.Stloc, sy);
            il.Emit(OpCodes.Ldc_R4, 1f); il.Emit(OpCodes.Stloc, sw); il.Emit(OpCodes.Ldc_R4, 1f); il.Emit(OpCodes.Stloc, sh);
            if (scalar) Arg(il, 7); else Component(il, 7, vector, "X");
            il.Emit(OpCodes.Ldloc, tw); il.Emit(OpCodes.Mul); il.Emit(OpCodes.Stloc, dw);
            if (scalar) Arg(il, 7); else Component(il, 7, vector, "Y");
            il.Emit(OpCodes.Ldloc, th); il.Emit(OpCodes.Mul); il.Emit(OpCodes.Stloc, dh);
            il.MarkLabel(rectDone);
            Label rotated = il.DefineLabel(), rotationDone = il.DefineLabel();
            Arg(il, 5); il.Emit(OpCodes.Ldc_R4, 0f); il.Emit(OpCodes.Bne_Un, rotated);
            // Preserve signed zero from Sin(-0).
            Arg(il, 5); il.Emit(OpCodes.Stloc, sin); il.Emit(OpCodes.Ldc_R4, 1f); il.Emit(OpCodes.Stloc, cos); il.Emit(OpCodes.Br, rotationDone);
            il.MarkLabel(rotated);
            if (cardinalAngles)
            {
                // Crystal connectors use these exact float angles. Compute
                // their trig once with the runtime's own math, including the
                // small nonzero cosine at pi/2, so vertex output stays exact.
                for (int quarter = 1; quarter <= 3; quarter++)
                {
                    float angle = quarter * ((float) Math.PI / 2f);
                    Label nextAngle = il.DefineLabel();
                    Arg(il, 5);
                    il.Emit(OpCodes.Ldc_R4, angle);
                    il.Emit(OpCodes.Bne_Un, nextAngle);
                    il.Emit(OpCodes.Ldc_R4, (float) Math.Sin((double) angle));
                    il.Emit(OpCodes.Stloc, sin);
                    il.Emit(OpCodes.Ldc_R4, (float) Math.Cos((double) angle));
                    il.Emit(OpCodes.Stloc, cos);
                    il.Emit(OpCodes.Br, rotationDone);
                    il.MarkLabel(nextAngle);
                }
            }
            Arg(il, 5); il.Emit(OpCodes.Conv_R8); il.Emit(OpCodes.Call, typeof(Math).GetMethod("Sin")); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Stloc, sin);
            Arg(il, 5); il.Emit(OpCodes.Conv_R8); il.Emit(OpCodes.Call, typeof(Math).GetMethod("Cos")); il.Emit(OpCodes.Conv_R4); il.Emit(OpCodes.Stloc, cos);
            il.MarkLabel(rotationDone);
            if (queue) {
                FieldInfo vertices = batch.GetField("vertexInfo", All), textures = batch.GetField("textureInfo", All);
                FieldInfo num = batch.GetField("numSprites", All), mode = batch.GetField("sortMode", All);
                Type quad = vertices.FieldType.GetElementType();
                LocalBuilder index = il.DeclareLocal(typeof(int));
                LocalBuilder pinned = il.DeclareLocal(quad.MakeByRefType(), true);
                Label fallback = il.DefineLabel();
                Arg(il, 0); il.Emit(OpCodes.Ldfld, mode); il.Emit(OpCodes.Brtrue, fallback); // Deferred = 0
                Arg(il, 0); il.Emit(OpCodes.Ldfld, num); il.Emit(OpCodes.Stloc, index);
                il.Emit(OpCodes.Ldloc, index); Arg(il, 0); il.Emit(OpCodes.Ldfld, vertices);
                il.Emit(OpCodes.Ldlen); il.Emit(OpCodes.Conv_I4); il.Emit(OpCodes.Bge, fallback);
                Arg(il, 0); il.Emit(OpCodes.Ldfld, vertices); il.Emit(OpCodes.Ldloc, index);
                il.Emit(OpCodes.Ldelema, quad); il.Emit(OpCodes.Stloc, pinned);
                il.Emit(OpCodes.Ldloc, pinned); il.Emit(OpCodes.Conv_U);
                EmitCoordinates(il, vector, tw, th, sx, sy, sw, sh, dw, dh, sin, cos);
                il.Emit(OpCodes.Call, batch.GetMethod("GenerateVertexInfo", All));
                il.Emit(OpCodes.Ldc_I4_0); il.Emit(OpCodes.Conv_U); il.Emit(OpCodes.Stloc, pinned);
                Arg(il, 0); il.Emit(OpCodes.Ldfld, textures); il.Emit(OpCodes.Ldloc, index); Arg(il, 1); il.Emit(OpCodes.Stelem_Ref);
                Arg(il, 0); il.Emit(OpCodes.Ldloc, index); il.Emit(OpCodes.Ldc_I4_1); il.Emit(OpCodes.Add); il.Emit(OpCodes.Stfld, num);
                il.Emit(OpCodes.Ret); il.MarkLabel(fallback);
            }
            Arg(il, 0); Arg(il, 1);
            EmitCoordinates(il, vector, tw, th, sx, sy, sw, sh, dw, dh, sin, cos);
            il.Emit(OpCodes.Call, batch.GetMethod("PushSprite", All)); il.Emit(OpCodes.Ret);
            roots.Add(method.CreateDelegate(Expression.GetActionType(signature)));
            return method;
        }

        static void EmitCoordinates(ILGenerator il, Type vector, LocalBuilder tw, LocalBuilder th,
            LocalBuilder sx, LocalBuilder sy, LocalBuilder sw, LocalBuilder sh, LocalBuilder dw,
            LocalBuilder dh, LocalBuilder sin, LocalBuilder cos)
        {
            foreach (LocalBuilder local in new[] {sx, sy, sw, sh}) il.Emit(OpCodes.Ldloc, local);
            Component(il, 2, vector, "X"); Component(il, 2, vector, "Y");
            il.Emit(OpCodes.Ldloc, dw); il.Emit(OpCodes.Ldloc, dh); Arg(il, 4);
            Component(il, 6, vector, "X"); il.Emit(OpCodes.Ldloc, sw); il.Emit(OpCodes.Div); il.Emit(OpCodes.Ldloc, tw); il.Emit(OpCodes.Div);
            Component(il, 6, vector, "Y"); il.Emit(OpCodes.Ldloc, sh); il.Emit(OpCodes.Div); il.Emit(OpCodes.Ldloc, th); il.Emit(OpCodes.Div);
            il.Emit(OpCodes.Ldloc, sin); il.Emit(OpCodes.Ldloc, cos); Arg(il, 9);
            Arg(il, 8); il.Emit(OpCodes.Ldc_I4_3); il.Emit(OpCodes.And); il.Emit(OpCodes.Conv_U1);
        }

        public static MethodInfo[] FindMethods(Assembly fna)
        {
            var found = new List<MethodInfo>();
            foreach (MethodInfo method in fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch", true).GetMethods()) {
                var p = method.GetParameters();
                if (method.Name == "Draw" && p.Length == 9 && p[1].ParameterType.FullName == "Microsoft.Xna.Framework.Vector2") found.Add(method);
            }
            if (found.Count != 2) throw new InvalidOperationException("Expected two scaled SpriteBatch.Draw overloads");
            return found.ToArray();
        }

        public static IntPtr[] Build()
        {
            try {
                Assembly fna = Assembly.Load("FNA");
                bool queue = System.IO.File.ReadAllText("ux0:data/Celeste/sprite-fast.txt").Trim() == "queue";
                bool cardinalAngles = System.IO.File.Exists("ux0:data/Celeste/sprite-angles.txt");
                var handles = new List<IntPtr>();
                Type compiled = CompiledHooks.Type("CelesteVita.Fast.SpriteBatchFast");
                foreach (MethodInfo original in FindMethods(fna)) {
                    MethodInfo replacement = compiled == null ? Generate(original, queue, cardinalAngles)
                        : compiled.GetMethod(original.GetParameters()[6].ParameterType == typeof(float) ? "DrawScalar" : "DrawVector");
                    if (compiled != null) {
                        // The compiled path always queues and reuses quarter-turn trig.
                        Verify(original, replacement, 64);
                        Verify(original, replacement, 64, Generate(original, true), true);
                        sourceMethods.Add(original); replacements.Add(replacement);
                        handles.Add(original.MethodHandle.Value); handles.Add(replacement.MethodHandle.Value);
                        continue;
                    }
                    Verify(original, replacement, 64);
                    if (cardinalAngles)
                        Verify(original, replacement, 64,
                            Generate(original, queue), true);
                    sourceMethods.Add(original); replacements.Add(replacement);
                    handles.Add(original.MethodHandle.Value); handles.Add(replacement.MethodHandle.Value);
                }
                Console.WriteLine("sprite-fast: mode=" + (compiled != null ? "compiled" : queue ? "queue" : "basic"));
                if (cardinalAngles)
                    Console.WriteLine("sprite-fast: exact quarter-turn trig reused");
                if (cardinalAngles)
                    Console.WriteLine("sprite-fast: quarter-turn reuse restricted to vector-scale draws");
                Console.WriteLine("sprite-fast: generated wrappers passed 128 reference cases");
                return handles.ToArray();
            } catch (Exception e) {
                Console.WriteLine("sprite-fast: verification failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        public static void VerifyPatched()
        {
            for (int i = 0; i < sourceMethods.Count; i++)
                Verify(sourceMethods[i], replacements[i], 16);
            if (CompiledHooks.Type("CelesteVita.Fast.SpriteBatchFast") != null)
                VerifyFromGameCode();
        }

        // Draw as the game calls it: Monocle.MTexture.Draw, compiled code in the
        // game's own image, calling the patched SpriteBatch.Draw. Compared with the
        // generated reference for the same arguments (scalar: Draw(position,
        // origin, color); vector: Draw(position, origin, color, scale)).
        static void VerifyFromGameCode()
        {
            Assembly game = Assembly.Load("Celeste");
            Type mtexture = game.GetType("Monocle.MTexture", true);
            Type vector = sourceMethods[0].GetParameters()[1].ParameterType;
            Type color = sourceMethods[0].GetParameters()[3].ParameterType;
            object texture = FakeBatch.Texture(5, 7, 3, 2, 1f, 0f);
            object[] cases = {
                mtexture.GetMethod("Draw", new[] { vector, vector, color }),
                mtexture.GetMethod("Draw", new[] { vector, vector, color, vector }) };
            object saved = FakeBatch.SpriteBatch;
            try
            {
                for (int c = 0; c < 2; c++)
                {
                    MethodInfo viaGame = (MethodInfo) cases[c];
                    object got = FakeBatch.New(4), want = FakeBatch.New(4);
                    object pos = FakeBatch.Vector(76859.28f, -10609.64f), origin = FakeBatch.Vector(0.5f, -2f);
                    object tint = FakeBatch.Color(0x80808080u);
                    object[] args = c == 0 ? new[] { pos, origin, tint } : new[] { pos, origin, tint, FakeBatch.Vector(1.5f, -1f) };
                    FakeBatch.SpriteBatch = got;
                    viaGame.Invoke(texture, args);
                    // The same draw through the reference generator, called directly.
                    MethodInfo original = sourceMethods[c == 0 ? ScalarIndex() : 1 - ScalarIndex()];
                    DynamicMethod reference = Generate(original, true);
                    object vt = mtexture.GetProperty("Texture").GetValue(texture, null);
                    object t2d = vt.GetType().GetField("Texture").GetValue(vt);
                    object clip = mtexture.GetProperty("ClipRect").GetValue(texture, null);
                    object drawOffset = mtexture.GetProperty("DrawOffset").GetValue(texture, null);
                    object o = vector.GetMethod("op_Subtraction", new[] { vector, vector }).Invoke(null, new[] { origin, drawOffset });
                    object effects = Enum.ToObject(original.GetParameters()[7].ParameterType, 0);
                    object scale = c == 0 ? (object) 1f : args[3];
                    reference.Invoke(null, new[] { want, t2d, pos, clip, tint, (object) 0f, o, scale, effects, (object) 0f });
                    FakeBatch.Compare(want, got, "sprite-fast via MTexture.Draw " + (c == 0 ? "scalar" : "vector"));
                }
                Console.WriteLine("sprite-fast: game-code draws (scalar and vector) match the reference");
            }
            finally
            {
                FakeBatch.SpriteBatch = saved;
            }
        }

        static int ScalarIndex()
        {
            return sourceMethods[0].GetParameters()[6].ParameterType == typeof(float) ? 0 : 1;
        }

        // Invoke into batches backed by managed arrays only: no GraphicsDevice or
        // native resources. Compare actual FNA output, texture order and counts.
        public static void Verify(MethodInfo original, MethodInfo replacement, int count,
                                  DynamicMethod reference = null, bool exact = false)
        {
            Type batch = original.DeclaringType;
            var p = original.GetParameters();
            Type textureType = p[0].ParameterType, vector = p[1].ParameterType;
            Type rect = Nullable.GetUnderlyingType(p[2].ParameterType), color = p[3].ParameterType;
            object texture = FormatterServices.GetUninitializedObject(textureType);
            GC.SuppressFinalize(texture);
            textureType.GetProperty("Width").GetSetMethod(true).Invoke(texture, new object[] {1009});
            textureType.GetProperty("Height").GetSetMethod(true).Invoke(texture, new object[] {509});
            FieldInfo vertexField = batch.GetField("vertexInfo", All), textureField = batch.GetField("textureInfo", All);
            FieldInfo num = batch.GetField("numSprites", All), begin = batch.GetField("beginCalled", All);
            FieldInfo mode = batch.GetField("sortMode", All), infos = batch.GetField("spriteInfos", All), sorted = batch.GetField("sortedSpriteInfos", All);
            object a = FormatterServices.GetUninitializedObject(batch), b = FormatterServices.GetUninitializedObject(batch);
            GC.SuppressFinalize(a); GC.SuppressFinalize(b);
            foreach (object item in new[] {a, b}) {
                infos.SetValue(item, Array.CreateInstance(infos.FieldType.GetElementType(), 2));
                sorted.SetValue(item, Array.CreateInstance(sorted.FieldType.GetElementType(), 2));
                vertexField.SetValue(item, Array.CreateInstance(vertexField.FieldType.GetElementType(), 2));
                textureField.SetValue(item, Array.CreateInstance(textureType, 2)); begin.SetValue(item, true);
            }
            Random rng = new Random(4860);
            for (int i = 0; i < count; i++) {
                int w = i % 7 == 0 ? 0 : i % 5 == 0 ? -17 : 17;
                int h = i % 11 == 0 ? 0 : i % 3 == 0 ? -25 : 25;
                float angle = i % 2 == 0 ? 0 : (float)(rng.NextDouble() * 6 - 3);
                if (i >= 1 && i <= 3)
                    angle = i * ((float) Math.PI / 2f);
                if (i == 4) angle = float.NaN;
                if (i == 5) angle = float.PositiveInfinity;
                if (i == 6) angle = float.NegativeInfinity;
                if (i == 7) angle = -0f;
                if (i >= 8 && i < 17)
                {
                    // Include adjacent float encodings so near quarter turns
                    // cannot accidentally take the cached-angle branch.
                    float quarterTurn = (1 + (i - 8) / 3) * ((float) Math.PI / 2f);
                    int encoding = BitConverter.ToInt32(BitConverter.GetBytes(quarterTurn), 0);
                    angle = BitConverter.ToSingle(BitConverter.GetBytes(encoding + (i - 8) % 3 - 1), 0);
                }
                object scale = p[6].ParameterType == typeof(float) ? (object)(i % 3 == 0 ? -0.75f : 1.25f) :
                    Activator.CreateInstance(vector, new object[] {i % 3 == 0 ? -0.75f : 1.25f, 0.5f});
                object tint = Activator.CreateInstance(color);
                color.GetProperty("PackedValue").SetValue(tint, (uint)rng.Next() | (i % 2 == 0 ? 0x80000000u : 0), null);
                object[] args = { texture, Activator.CreateInstance(vector, new object[] {(float)rng.NextDouble()*320, (float)rng.NextDouble()*180}),
                    i % 13 == 0 ? null : Activator.CreateInstance(rect, new object[] {3, 5, w, h}),
                    tint, angle,
                    Activator.CreateInstance(vector, new object[] {i % 2 == 0 ? 0f : 2.5f, -3.25f}), scale,
                    Enum.ToObject(p[7].ParameterType, i % 4), 0.375f };
                int start = i == 0 ? 2 : 0; // Exercise array growth through the original fallback.
                // FNA's original packed SpriteInfo is 61 bytes: its ARM VFP stores
                // fault on unaligned sorted entries. Test sorting at entry zero,
                // and array growth in Deferred (the mode used by Celeste).
                int sort = i != 0 && i % 4 == 0 ? 2 + i % 3 : 0;
                foreach (object item in new[] {a, b}) { num.SetValue(item, start); mode.SetValue(item, Enum.ToObject(mode.FieldType, sort)); }
                object[] emittedArgs = new object[10]; emittedArgs[0] = b; Array.Copy(args, 0, emittedArgs, 1, 9);
                if (reference == null) original.Invoke(a, args);
                else
                {
                    emittedArgs[0] = a;
                    reference.Invoke(null, emittedArgs);
                    emittedArgs[0] = b;
                }
                replacement.Invoke(null, emittedArgs);
                if ((int)num.GetValue(a) != start + 1 || (int)num.GetValue(b) != start + 1 ||
                    ((Array)textureField.GetValue(a)).GetValue(start) != texture || ((Array)textureField.GetValue(b)).GetValue(start) != texture)
                    throw new Exception("Sprite queue differs at case " + i);
                FieldInfo output = sort == 0 ? vertexField : infos;
                Compare(((Array)output.GetValue(a)).GetValue(start), ((Array)output.GetValue(b)).GetValue(start), "case " + i, exact);
            }
            // CheckBegin must still throw when Draw is called outside Begin/End.
            begin.SetValue(b, false);
            try { replacement.Invoke(null, new object[10] {b,texture,Activator.CreateInstance(vector),null,Activator.CreateInstance(color),0f,Activator.CreateInstance(vector),p[6].ParameterType == typeof(float) ? (object)1f : Activator.CreateInstance(vector),Enum.ToObject(p[7].ParameterType,0),0f}); }
            catch (TargetInvocationException e) { if (e.InnerException is InvalidOperationException) return; throw; }
            throw new Exception("Draw outside Begin did not throw");
        }

        static void Compare(object a, object b, string path, bool exact)
        {
            if (a is float) {
                float x = (float)a, y = (float)b;
                if (exact)
                {
                    if (BitConverter.ToInt32(BitConverter.GetBytes(x), 0) !=
                        BitConverter.ToInt32(BitConverter.GetBytes(y), 0))
                        throw new Exception(path + ": float bits differ");
                    return;
                }
                if (x.Equals(y) || (float.IsNaN(x) && float.IsNaN(y))) return;
                if (!float.IsInfinity(x) && !float.IsInfinity(y) && Math.Abs(x-y) <= 0.0001f) return;
                throw new Exception(path + ": " + x + " != " + y);
            }
            if (a is uint || a is int || a is byte) { if (!a.Equals(b)) throw new Exception(path + " differs"); return; }
            foreach (FieldInfo f in a.GetType().GetFields(All)) if (!f.IsStatic) Compare(f.GetValue(a), f.GetValue(b), path + "." + f.Name, exact);
        }
    }
}
