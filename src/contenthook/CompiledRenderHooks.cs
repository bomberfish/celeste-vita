// Factories for the compiled render hooks in src/fasthook/ImageFast.cs.
//
// Each guards the game method it replaces (and the methods its replacement
// reproduces) by IL hash, then checks on the device, before and after the
// detour, that the compiled code queues bit-identical vertices to the game's own
// path for a spread of positions, origins, scales, rotations, flips and colours.
// The checks draw into a SpriteBatch made of plain arrays and restore
// Draw.SpriteBatch afterwards; nothing touches the GPU.
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.Serialization;

namespace CelesteVita
{
    static class FakeBatch
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        public static Assembly Game { get { return Assembly.Load("Celeste"); } }
        public static Assembly Fna { get { return Assembly.Load("FNA"); } }

        public static object New(int capacity)
        {
            Type batch = Fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch", true);
            object b = FormatterServices.GetUninitializedObject(batch);
            GC.SuppressFinalize(b);
            foreach (string name in new[] { "vertexInfo", "spriteInfos", "sortedSpriteInfos" })
            {
                FieldInfo f = batch.GetField(name, All);
                f.SetValue(b, Array.CreateInstance(f.FieldType.GetElementType(), capacity));
            }
            batch.GetField("textureInfo", All).SetValue(b, Array.CreateInstance(
                Fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D", true), capacity));
            batch.GetField("beginCalled", All).SetValue(b, true);
            return b;
        }

        public static int Count(object batch)
        {
            return (int) batch.GetType().GetField("numSprites", All).GetValue(batch);
        }

        // Every queued vertex as raw bytes, and the texture of each sprite.
        public static void Compare(object expected, object actual, string what)
        {
            int n = Count(expected);
            if (Count(actual) != n)
                throw new Exception(what + ": " + Count(actual) + " sprites queued, expected " + n);
            Type batch = expected.GetType();
            Array ev = (Array) batch.GetField("vertexInfo", All).GetValue(expected);
            Array av = (Array) batch.GetField("vertexInfo", All).GetValue(actual);
            Array et = (Array) batch.GetField("textureInfo", All).GetValue(expected);
            Array at = (Array) batch.GetField("textureInfo", All).GetValue(actual);
            for (int i = 0; i < n; i++)
            {
                if (et.GetValue(i) != at.GetValue(i))
                    throw new Exception(what + ": texture differs at sprite " + i);
                CompareFields(ev.GetValue(i), av.GetValue(i), what + " sprite " + i);
            }
        }

        static void CompareFields(object a, object b, string path)
        {
            if (a is float)
            {
                if (BitConverter.ToInt32(BitConverter.GetBytes((float) a), 0) !=
                    BitConverter.ToInt32(BitConverter.GetBytes((float) b), 0))
                    throw new Exception(path + ": " + a + " != " + b);
                return;
            }
            if (a is uint || a is int || a is byte)
            {
                if (!a.Equals(b)) throw new Exception(path + ": " + a + " != " + b);
                return;
            }
            foreach (FieldInfo f in a.GetType().GetFields(All))
                if (!f.IsStatic)
                    CompareFields(f.GetValue(a), f.GetValue(b), path + "." + f.Name);
        }

        // `got` must be `want` with some sprites omitted, in order, and every
        // omitted sprite must lie wholly outside the 320x180 view at (cx, cy).
        public static void CompareSubset(object want, object got, float cx, float cy, string what, out int kept, out int culled)
        {
            CompareSubset(want, got, cx, cy, 320f, 180f, what, out kept, out culled);
        }

        public static void CompareSubset(object want, object got, float cx, float cy, float vw, float vh, string what, out int kept, out int culled)
        {
            Array wv = (Array) want.GetType().GetField("vertexInfo", All).GetValue(want);
            Array gv = (Array) got.GetType().GetField("vertexInfo", All).GetValue(got);
            int n = Count(want), m = Count(got), j = 0;
            kept = 0; culled = 0;
            for (int i = 0; i < n; i++)
            {
                object w = wv.GetValue(i);
                if (j < m && SameFields(w, gv.GetValue(j)))
                {
                    j++; kept++;
                    continue;
                }
                float minX = float.MaxValue, maxX = float.MinValue, minY = float.MaxValue, maxY = float.MinValue;
                for (int k = 0; k < 4; k++)
                {
                    object p = w.GetType().GetField("Position" + k).GetValue(w);
                    float x = (float) p.GetType().GetField("X").GetValue(p), y = (float) p.GetType().GetField("Y").GetValue(p);
                    minX = Math.Min(minX, x); maxX = Math.Max(maxX, x); minY = Math.Min(minY, y); maxY = Math.Max(maxY, y);
                }
                if (!(maxX <= cx || minX >= cx + vw || maxY <= cy || minY >= cy + vh))
                {
                    string next = "none";
                    if (j < m)
                    {
                        object g = gv.GetValue(j);
                        object p0 = g.GetType().GetField("Position0").GetValue(g);
                        next = p0.GetType().GetField("X").GetValue(p0) + "," + p0.GetType().GetField("Y").GetValue(p0);
                    }
                    var dump = new System.Text.StringBuilder();
                    foreach (FieldInfo f in w.GetType().GetFields(All))
                        if (!f.IsStatic)
                        {
                            object v = f.GetValue(w);
                            dump.Append(f.Name).Append('=');
                            foreach (FieldInfo g in v.GetType().GetFields(All))
                                if (!g.IsStatic) dump.Append(g.GetValue(v)).Append(',');
                            dump.Append(' ');
                        }
                    throw new Exception(what + ": omitted sprite " + i + " of " + n + " (x " + minX + ".." + maxX + ", y " + minY + ".." +
                        maxY + ") reaches the view; compiled output has " + m + ", next at " + next + "; sprite " + dump);
                }
                culled++;
            }
            if (j != m)
                throw new Exception(what + ": " + (m - j) + " sprites not in the game's output");
        }

        // Bitwise field equality without exceptions (CompareFields throws on the
        // first difference, which is for reporting, not for searching).
        static bool SameFields(object a, object b)
        {
            if (a is float)
                return BitConverter.ToInt32(BitConverter.GetBytes((float) a), 0) ==
                       BitConverter.ToInt32(BitConverter.GetBytes((float) b), 0);
            if (a is uint || a is int || a is byte)
                return a.Equals(b);
            foreach (FieldInfo f in a.GetType().GetFields(All))
                if (!f.IsStatic && !SameFields(f.GetValue(a), f.GetValue(b)))
                    return false;
            return true;
        }

        // Positions of the four corners of sprite 0.
        public static void Corners(object batch, out float[] xs, out float[] ys)
        {
            Array v = (Array) batch.GetType().GetField("vertexInfo", All).GetValue(batch);
            object quad = v.GetValue(0);
            xs = new float[4]; ys = new float[4];
            for (int k = 0; k < 4; k++)
            {
                object p = quad.GetType().GetField("Position" + k).GetValue(quad);
                xs[k] = (float) p.GetType().GetField("X").GetValue(p);
                ys[k] = (float) p.GetType().GetField("Y").GetValue(p);
            }
        }

        public static object SpriteBatch
        {
            get { return Game.GetType("Monocle.Draw", true).GetProperty("SpriteBatch", All).GetValue(null, null); }
            set { Game.GetType("Monocle.Draw", true).GetProperty("SpriteBatch", All).GetSetMethod(true).Invoke(null, new[] { value }); }
        }

        // An MTexture over a fake 1024x512 Texture2D with a trimmed subregion.
        public static object Texture(int x, int y, int w, int h, float offsetX, float offsetY)
        {
            Assembly game = Game, fna = Fna;
            Type t2d = fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D", true);
            object texture = FormatterServices.GetUninitializedObject(t2d);
            GC.SuppressFinalize(texture);
            t2d.GetProperty("Width").GetSetMethod(true).Invoke(texture, new object[] { 1024 });
            t2d.GetProperty("Height").GetSetMethod(true).Invoke(texture, new object[] { 512 });
            Type vt = game.GetType("Monocle.VirtualTexture", true);
            object virtualTexture = FormatterServices.GetUninitializedObject(vt);
            GC.SuppressFinalize(virtualTexture);
            vt.GetField("Texture").SetValue(virtualTexture, texture);
            Type mt = game.GetType("Monocle.MTexture", true);
            object m = FormatterServices.GetUninitializedObject(mt);
            mt.GetProperty("Texture").GetSetMethod(true).Invoke(m, new[] { virtualTexture });
            Type rect = fna.GetType("Microsoft.Xna.Framework.Rectangle", true);
            mt.GetProperty("ClipRect").GetSetMethod(true).Invoke(m, new[] { Activator.CreateInstance(rect, x, y, w, h) });
            mt.GetProperty("DrawOffset").GetSetMethod(true).Invoke(m, new[] { Vector(offsetX, offsetY) });
            return m;
        }

        public static object Vector(float x, float y)
        {
            return Activator.CreateInstance(Fna.GetType("Microsoft.Xna.Framework.Vector2", true), x, y);
        }

        public static object Color(uint packed)
        {
            Type color = Fna.GetType("Microsoft.Xna.Framework.Color", true);
            object c = Activator.CreateInstance(color);
            color.GetProperty("PackedValue").SetValue(c, packed, null);
            return c;
        }

        // An Image with varied geometry, optionally owned by an entity.
        public static object Image(Random rng, int i, object entity)
        {
            Assembly game = Game;
            Type imageType = game.GetType("Monocle.Image", true);
            object texture = Texture(rng.Next(0, 900), rng.Next(0, 400), 1 + rng.Next(0, 40), 1 + rng.Next(0, 40),
                i % 3 == 0 ? 0f : rng.Next(-4, 4), i % 3 == 0 ? 0f : rng.Next(-4, 4));
            object image = Activator.CreateInstance(imageType, texture);
            Type gc = game.GetType("Monocle.GraphicsComponent", true);
            imageType.GetField("Texture").SetValue(image, texture);
            float[] angles = { 0f, -0f, (float) Math.PI / 2f, 2f * ((float) Math.PI / 2f), 3f * ((float) Math.PI / 2f), 0.3f, -2.7f };
            gc.GetField("Position").SetValue(image, Vector((float) Math.Round(rng.NextDouble() * 64 - 32, i % 2 == 0 ? 0 : 1), (float) Math.Round(rng.NextDouble() * 64 - 32, i % 2 == 0 ? 0 : 1)));
            gc.GetField("Origin").SetValue(image, Vector(rng.Next(0, 24) / (i % 4 == 0 ? 2f : 1f), rng.Next(0, 24)));
            gc.GetField("Scale").SetValue(image, i % 3 == 1 ? Vector(-1f, 1f) : i % 7 == 2 ? Vector(1.5f, 0.75f) : Vector(1f, 1f));
            gc.GetField("Rotation").SetValue(image, angles[i % angles.Length]);
            gc.GetField("Color").SetValue(image, Color((uint) rng.Next() | (i % 2 == 0 ? 0xff000000u : 0u)));
            gc.GetField("Effects").SetValue(image, Enum.ToObject(gc.GetField("Effects").FieldType, i % 4));
            if (entity != null)
                game.GetType("Monocle.Entity", true).GetMethod("Add", new[] { game.GetType("Monocle.Component", true) }).Invoke(entity, new[] { image });
            return image;
        }

        public static object Entity(float x, float y)
        {
            return Activator.CreateInstance(Game.GetType("Monocle.Entity", true), Vector(x, y));
        }
    }

    public static class CompiledImageRender
    {
        static MethodInfo original, replacement, reference;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.ImageFast");
                if (fast == null)
                {
                    Console.WriteLine("image-render: compiled hooks not installed");
                    return new IntPtr[0];
                }
                Assembly game = FakeBatch.Game;
                Type image = game.GetType("Monocle.Image", true), mtexture = game.GetType("Monocle.MTexture", true);
                Type fna = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
                Type color = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Color", true);
                Type effects = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteEffects", true);
                original = image.GetMethod("Render", Type.EmptyTypes);
                reference = mtexture.GetMethod("Draw", new[] { fna, fna, color, fna, typeof(float), effects });
                RuntimeShape.RequireHash(original, "d9d6e1d5eeb9c10c03cb953e5433c165e1a8201a5740698c1909b1b6da3966a4");
                RuntimeShape.RequireHash(reference, "aea131106c70d658533153afb4bdc73d034c2fcf5f407d90a15a5b0874a9cfc3");
                RuntimeShape.RequireHash(game.GetType("Monocle.GraphicsComponent", true).GetProperty("RenderPosition").GetGetMethod(),
                    "3f3f5cace911c968bc7686c1034c6471d26ea5b0650405399c74e5fcf8a1e418");
                replacement = fast.GetMethod("Render");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("image-render: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        // MTexture.Draw with Image.Render's arguments, which is what Render does.
        static void Expected(object image)
        {
            Type gc = FakeBatch.Game.GetType("Monocle.GraphicsComponent", true);
            object texture = FakeBatch.Game.GetType("Monocle.Image", true).GetField("Texture").GetValue(image);
            if (texture == null)
                return;
            reference.Invoke(texture, new[] {
                gc.GetProperty("RenderPosition").GetValue(image, null), gc.GetField("Origin").GetValue(image),
                gc.GetField("Color").GetValue(image), gc.GetField("Scale").GetValue(image),
                gc.GetField("Rotation").GetValue(image), gc.GetField("Effects").GetValue(image) });
        }

        static void Check(bool patched)
        {
            object saved = FakeBatch.SpriteBatch;
            try
            {
                var rng = new Random(9127);
                for (int i = 0; i < 96; i++)
                {
                    object entity = i % 3 == 2 ? null : FakeBatch.Entity(rng.Next(-5000, 30000), rng.Next(-20000, 500) + (i % 4 == 1 ? 0.5f : 0f));
                    object image = FakeBatch.Image(rng, i, entity);
                    object want = FakeBatch.New(4), got = FakeBatch.New(4);
                    FakeBatch.SpriteBatch = want;
                    Expected(image);
                    FakeBatch.SpriteBatch = got;
                    if (patched) original.Invoke(image, null);
                    else replacement.Invoke(null, new[] { image });
                    FakeBatch.Compare(want, got, "image-render case " + i);
                }
            }
            finally
            {
                FakeBatch.SpriteBatch = saved;
            }
        }

        public static void VerifyReference() { Check(false); }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("image-render: compiled Image.Render matches MTexture.Draw in 96 cases");
            if (System.IO.File.Exists("ux0:data/Celeste/decal-cull.txt"))
                EnableCulling();
        }

        // decal-cull.txt also skips images that cannot reach the render target.
        // Checked here against the real device's viewport: the culled output must be
        // the full output minus sprites lying wholly outside it.
        static void EnableCulling()
        {
            Assembly game = FakeBatch.Game;
            Type fast = CompiledHooks.Type("CelesteVita.Fast.ImageFast");
            FieldInfo flag = fast.GetField("CullOffTarget");
            object device = null;
            try
            {
                object graphics = game.GetType("Monocle.Engine", true).GetProperty("Graphics").GetValue(null, null);
                if (graphics != null) device = graphics.GetType().GetProperty("GraphicsDevice").GetValue(graphics, null);
            }
            catch (Exception) { }
            if (device == null)
            {
                Console.WriteLine("image-render: no graphics device yet; off-target culling left off");
                return;
            }
            const BindingFlags all = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;
            FieldInfo graphicsDevice = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Graphics.GraphicsResource", true).GetField("graphicsDevice", all);
            FieldInfo transform = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch", true).GetField("transformMatrix", all);
            Type matrix = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Matrix", true);
            const float cx = 76848f, cy = -10612f;
            object translation = matrix.GetMethod("CreateTranslation", new[] { typeof(float), typeof(float), typeof(float) })
                .Invoke(null, new object[] { -cx, -cy, 0f });
            object viewport = device.GetType().GetProperty("Viewport").GetValue(device, null);
            float vw = (int) viewport.GetType().GetProperty("Width").GetValue(viewport, null);
            float vh = (int) viewport.GetType().GetProperty("Height").GetValue(viewport, null);
            object saved = FakeBatch.SpriteBatch;
            flag.SetValue(null, true);
            int kept = 0, culled = 0;
            try
            {
                var rng = new Random(4242);
                for (int i = 0; i < 200; i++)
                {
                    object entity = FakeBatch.Entity(cx - 100 + rng.Next(0, (int) vw + 200), cy - 100 + rng.Next(0, (int) vh + 200));
                    object image = FakeBatch.Image(rng, i, entity);
                    object want = FakeBatch.New(4), got = FakeBatch.New(4);
                    foreach (object b in new[] { want, got })
                    {
                        graphicsDevice.SetValue(b, device);
                        transform.SetValue(b, translation);
                    }
                    FakeBatch.SpriteBatch = want;
                    Expected(image);
                    FakeBatch.SpriteBatch = got;
                    original.Invoke(image, null);
                    int k, c;
                    FakeBatch.CompareSubset(want, got, cx, cy, vw, vh, "image-render culling case " + i, out k, out c);
                    kept += k; culled += c;
                }
                if (kept == 0 || culled == 0)
                    throw new Exception("image-render culling check exercised " + kept + " drawn and " + culled + " culled images");
                Console.WriteLine("image-render: off-target culling enabled (" + kept + " drawn, " + culled + " culled in the device check)");
            }
            catch (Exception e)
            {
                flag.SetValue(null, false);
                Console.WriteLine("image-render: off-target culling left off: " + e.Message);
            }
            finally
            {
                FakeBatch.SpriteBatch = saved;
            }
        }
    }

    public static class CompiledCrystalBorder
    {
        static MethodInfo original, replacement;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.ImageFast");
                if (fast == null)
                {
                    Console.WriteLine("crystal-border-render: compiled hooks not installed");
                    return new IntPtr[0];
                }
                Type border = FakeBatch.Game.GetType("Celeste.CrystalStaticSpinner+Border", true);
                original = border.GetMethod("Render", Type.EmptyTypes);
                RuntimeShape.RequireHash(original, "6950b838e0bd58870f8b774b420dc1fb6af65639f9443049394b8587e8b1ac43");
                RuntimeShape.RequireHash(border.GetMethod("DrawBorder", BindingFlags.Instance | BindingFlags.NonPublic),
                    "7540924a03fee7ea90bb6b0520a56ddac4889e9420bf7a3cc8c1ab757b2b821f");
                replacement = fast.GetMethod("CrystalBorderRender");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("crystal-border-render: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        static object NewBorder(Random rng, int i, out object parent)
        {
            Type border = FakeBatch.Game.GetType("Celeste.CrystalStaticSpinner+Border", true);
            parent = FakeBatch.Entity(rng.Next(0, 30000), rng.Next(-20000, 0));
            object filler = i % 3 == 0 ? null : FakeBatch.Entity(rng.Next(0, 30000), rng.Next(-20000, 0));
            for (int k = 0; k < 1 + i % 5; k++)
                FakeBatch.Image(rng, i * 7 + k, parent);
            if (filler != null)
                for (int k = 0; k < i % 4; k++)
                    FakeBatch.Image(rng, i * 11 + k, filler);
            return Activator.CreateInstance(border, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic,
                null, new[] { parent, filler }, null);
        }

        // The game's DrawBorder sequence, run through reflection on a copy.
        static void Check(bool patched)
        {
            object saved = FakeBatch.SpriteBatch;
            Type entityType = FakeBatch.Game.GetType("Monocle.Entity", true);
            try
            {
                for (int i = 0; i < 48; i++)
                {
                    object parent;
                    object want = FakeBatch.New(512), got = FakeBatch.New(512);
                    object a = NewBorder(new Random(i * 31 + 7), i, out parent);
                    entityType.GetField("Visible").SetValue(parent, i % 9 != 8);
                    object b = a;   // rendering leaves the border and its images unchanged
                    FakeBatch.SpriteBatch = want;
                    if (patched) ManualBorder(a);
                    else original.Invoke(a, null);
                    FakeBatch.SpriteBatch = got;
                    if (patched) original.Invoke(b, null);
                    else replacement.Invoke(null, new[] { b });
                    FakeBatch.Compare(want, got, "crystal-border-render case " + i);
                }
            }
            finally
            {
                FakeBatch.SpriteBatch = saved;
            }
        }

        static void ManualBorder(object border)
        {
            MethodInfo draw = border.GetType().GetMethod("DrawBorder", BindingFlags.Instance | BindingFlags.NonPublic);
            Array drawing = (Array) border.GetType().GetField("drawing", BindingFlags.Instance | BindingFlags.NonPublic).GetValue(border);
            if (!(bool) FakeBatch.Game.GetType("Monocle.Entity", true).GetField("Visible").GetValue(drawing.GetValue(0)))
                return;
            draw.Invoke(border, new[] { drawing.GetValue(0) });
            draw.Invoke(border, new[] { drawing.GetValue(1) });
        }

        public static void VerifyReference() { Check(false); }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("crystal-border-render: compiled outline matches the game's in 48 cases");
            if (System.IO.File.Exists("ux0:data/Celeste/crystal-silhouette.txt"))
            {
                CompiledHooks.Type("CelesteVita.Fast.ImageFast").GetField("Silhouettes").SetValue(null, true);
                Console.WriteLine("crystal-border-render: one-sprite silhouettes enabled");
            }
        }
    }

    public static class CompiledDecalRender
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original, replacement;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.DecalFast");
                if (fast == null)
                {
                    Console.WriteLine("decal-cull: compiled hooks not installed");
                    return new IntPtr[0];
                }
                Assembly game = FakeBatch.Game;
                Type decal = game.GetType("Celeste.Decal", true);
                Type fna = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
                Type color = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Color", true);
                original = decal.GetMethod("Render", Type.EmptyTypes);
                RuntimeShape.RequireHash(original, "6819702f1945611c8b69ffda1805ff5b7cbfeb381d0898ca676def0170625ee0");
                RuntimeShape.RequireHash(game.GetType("Monocle.Entity", true).GetMethod("Render", Type.EmptyTypes),
                    "62a73157e6af2ed882b519e59307990b826d5bf942919b7d88a0683656a5f82c");
                RuntimeShape.RequireHash(decal.GetNestedType("DecalImage", All).GetMethod("Render", Type.EmptyTypes),
                    "fb05540c6a50d615171d022315eb4dccc829928a1f97295313a38e2b1ad5179e");
                RuntimeShape.RequireHash(game.GetType("Monocle.MTexture", true).GetMethod("DrawCentered", new[] { fna, color, fna }),
                    "3d71d2d74344ce7813f89fd2e7c67289215915a7245a061133c229872e411673");
                replacement = fast.GetMethod("Render");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("decal-cull: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        // A Decal built without its constructor (which needs the loaded atlas):
        // one decal image, a texture list, scale and frame; in a Level whose camera
        // sits at a fixed position, or in no scene.
        static object NewDecal(Random rng, int i, object level, float x, float y)
        {
            Assembly game = FakeBatch.Game;
            Type decal = game.GetType("Celeste.Decal", true), entity = game.GetType("Monocle.Entity", true);
            object d = FormatterServices.GetUninitializedObject(decal);
            entity.GetConstructor(new[] { FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true) })
                .Invoke(d, new[] { FakeBatch.Vector(x, y) });
            var textures = (System.Collections.IList) Activator.CreateInstance(
                typeof(List<>).MakeGenericType(game.GetType("Monocle.MTexture", true)));
            for (int k = 0; k < 3; k++)
            {
                object t = FakeBatch.Texture(rng.Next(0, 900), rng.Next(0, 400), 1 + rng.Next(0, 60), 1 + rng.Next(0, 60),
                    k == 1 ? rng.Next(0, 6) : 0f, k == 1 ? rng.Next(0, 6) : 0f);
                Type mt = t.GetType();
                var clip = mt.GetProperty("ClipRect").GetValue(t, null);
                int w = (int) clip.GetType().GetField("Width").GetValue(clip) + (k == 1 ? 8 : 0);
                int h = (int) clip.GetType().GetField("Height").GetValue(clip) + (k == 1 ? 6 : 0);
                mt.GetProperty("Width").GetSetMethod(true).Invoke(t, new object[] { w });
                mt.GetProperty("Height").GetSetMethod(true).Invoke(t, new object[] { h });
                mt.GetProperty("Center").GetSetMethod(true).Invoke(t, new[] { FakeBatch.Vector(w * 0.5f, h * 0.5f) });
                textures.Add(t);
            }
            decal.GetField("textures", All).SetValue(d, textures);
            decal.GetField("frame", All).SetValue(d, (float) (i % 3) + 0.25f);
            decal.GetField("scale", All).SetValue(d, i % 4 == 1 ? FakeBatch.Vector(-1f, 1f) : i % 4 == 2 ? FakeBatch.Vector(1.5f, -0.5f) : FakeBatch.Vector(1f, 1f));
            object image = Activator.CreateInstance(decal.GetNestedType("DecalImage", All), true);
            decal.GetField("image", All).SetValue(d, image);
            entity.GetMethod("Add", new[] { game.GetType("Monocle.Component", true) }).Invoke(d, new[] { image });
            if (level != null)
                entity.GetProperty("Scene").GetSetMethod(true).Invoke(d, new[] { level });
            return d;
        }

        static object NewLevel(float cx, float cy)
        {
            Assembly game = FakeBatch.Game;
            object level = FormatterServices.GetUninitializedObject(game.GetType("Celeste.Level", true));
            object camera = Activator.CreateInstance(game.GetType("Monocle.Camera", true), 320, 180);
            camera.GetType().GetProperty("Position").SetValue(camera, FakeBatch.Vector(cx, cy), null);
            level.GetType().GetField("Camera").SetValue(level, camera);
            return level;
        }

        static void Check(bool patched)
        {
            object saved = FakeBatch.SpriteBatch;
            Type decal = FakeBatch.Game.GetType("Celeste.Decal", true);
            Type vector = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
            int culled = 0, drawn = 0;
            try
            {
                const float cx = 27168f, cy = -20306f;
                object level = NewLevel(cx, cy);
                for (int i = 0; i < 160; i++)
                {
                    var rng = new Random(i * 7919 + 3);
                    // Around and beyond the view, with some exactly at its edges.
                    float x = cx + (float) Math.Round(rng.NextDouble() * 520 - 100);
                    float y = cy + (float) Math.Round(rng.NextDouble() * 380 - 100);
                    object d = NewDecal(rng, i, i % 10 == 9 ? null : level, x, y);
                    object want = FakeBatch.New(4), got = FakeBatch.New(4);
                    FakeBatch.SpriteBatch = want;
                    // The game's sequence, without its Render (patched or not):
                    // DecalImage.Render at the same position.
                    object image = decal.GetField("image", All).GetValue(d);
                    image.GetType().GetMethod("Render").Invoke(image, null);
                    FakeBatch.SpriteBatch = got;
                    if (patched) original.Invoke(d, null);
                    else replacement.Invoke(null, new[] { d });
                    if (FakeBatch.Count(got) == 1)
                    {
                        FakeBatch.Compare(want, got, "decal-cull case " + i);
                        drawn++;
                        continue;
                    }
                    if (FakeBatch.Count(got) != 0 || FakeBatch.Count(want) != 1)
                        throw new Exception("decal-cull case " + i + ": " + FakeBatch.Count(got) + " sprites");
                    // Culled: the game's quad must lie wholly outside the 320x180 view.
                    float[] xs, ys;
                    FakeBatch.Corners(want, out xs, out ys);
                    bool outside = Array.TrueForAll(xs, v => v < cx) || Array.TrueForAll(xs, v => v > cx + 320) ||
                                   Array.TrueForAll(ys, v => v < cy) || Array.TrueForAll(ys, v => v > cy + 180);
                    if (!outside)
                        throw new Exception("decal-cull case " + i + ": culled a decal that reaches the view");
                    culled++;
                }
            }
            finally
            {
                FakeBatch.SpriteBatch = saved;
            }
            if (culled == 0 || drawn == 0)
                throw new Exception("decal-cull: check exercised " + culled + " culled and " + drawn + " drawn cases");
            last = culled + " culled, " + drawn + " drawn";
        }

        static string last;

        public static void VerifyReference() { Check(false); }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("decal-cull: compiled Decal.Render matches the game (" + last + "; culled quads lie off-view)");
        }
    }

    public static class CompiledPlayerCollider
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original, replacement;
        static int calls;

        public static void Count(object player) { calls++; }

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.PlayerColliderFast");
                if (fast == null)
                {
                    Console.WriteLine("player-collider: compiled hooks not installed");
                    return new IntPtr[0];
                }
                Assembly game = FakeBatch.Game;
                Type pc = game.GetType("Celeste.PlayerCollider", true), entity = game.GetType("Monocle.Entity", true);
                original = pc.GetMethod("Check");
                RuntimeShape.RequireHash(original, "c045652c141fc3468ab8577ec8fe0d4b8035744685a39baa2508985da22a051b");
                RuntimeShape.RequireHash(entity.GetMethod("CollideCheck", new[] { entity }),
                    "f45083aed3f37a084c4c2c6d4a043399ddbb7898a3680ca5520cf05d4f06d0f3");
                RuntimeShape.RequireHash(game.GetType("Monocle.Collide", true).GetMethod("Check", new[] { entity, entity }),
                    "fa20dbb64e1832c9ea83df86a4782d2c748fcfd5875199a54903b8dcd4433ee2");
                replacement = fast.GetMethod("Check");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("player-collider: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        static void Check(bool patched)
        {
            Assembly game = FakeBatch.Game;
            Type entity = game.GetType("Monocle.Entity", true), player = game.GetType("Celeste.Player", true);
            Type pcType = game.GetType("Celeste.PlayerCollider", true), hitbox = game.GetType("Monocle.Hitbox", true);
            Type circle = game.GetType("Monocle.Circle", true), sm = game.GetType("Monocle.StateMachine", true);
            Type vector = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
            PropertyInfo colliderProp = entity.GetProperty("Collider");
            Delegate counter = Delegate.CreateDelegate(pcType.GetField("OnCollide").FieldType,
                typeof(CompiledPlayerCollider).GetMethod("Count"));
            var rng = new Random(1123);
            int hits = 0, skipped = 0;
            for (int i = 0; i < 400; i++)
            {
                object p = FormatterServices.GetUninitializedObject(player);
                entity.GetConstructor(new[] { vector }).Invoke(p, new[] { FakeBatch.Vector(rng.Next(-16, 16), rng.Next(-16, 16)) });
                colliderProp.SetValue(p, Activator.CreateInstance(hitbox, 8f, 11f, -4f, -11f), null);
                object machine = FormatterServices.GetUninitializedObject(sm);
                sm.GetField("state", All).SetValue(machine, i % 7 == 0 ? 19 : 0);
                player.GetField("StateMachine").SetValue(p, machine);

                object e = Activator.CreateInstance(entity, FakeBatch.Vector(rng.Next(-12, 12), rng.Next(-12, 12)));
                colliderProp.SetValue(e, i % 3 == 0 ? Activator.CreateInstance(circle, 6f, 0f, 0f)
                                                    : Activator.CreateInstance(hitbox, 16f, 4f, -8f, -3f), null);
                entity.GetField("Collidable").SetValue(e, rng.Next(3) != 0);
                object pc = Activator.CreateInstance(pcType, counter, i % 5 == 0 ? Activator.CreateInstance(hitbox, 6f, 6f, 0f, 0f) : null,
                    i % 7 == 0 ? Activator.CreateInstance(circle, 9f, 0f, 0f) : null);
                entity.GetMethod("Add", new[] { game.GetType("Monocle.Component", true) }).Invoke(e, new[] { pc });

                object before = colliderProp.GetValue(e, null);
                calls = 0;
                bool want = (bool) original.Invoke(pc, new[] { p });   // the game's (or, once patched, the hook)
                int wantCalls = calls;
                calls = 0;
                bool got = patched ? Reference(pc, p, entity, colliderProp) : (bool) replacement.Invoke(null, new[] { pc, p });
                if (want != got || wantCalls != calls || colliderProp.GetValue(e, null) != before)
                    throw new Exception("player-collider case " + i + ": " + want + "/" + got + ", calls " + wantCalls + "/" + calls);
                if (want) hits++;
                if (!(bool) entity.GetField("Collidable").GetValue(e)) skipped++;
            }
            if (hits == 0 || skipped == 0)
                throw new Exception("player-collider: check exercised " + hits + " hits, " + skipped + " non-collidable");
        }

        // The game's Check, written out through reflection, for the post-install comparison.
        static bool Reference(object pc, object p, Type entity, PropertyInfo colliderProp)
        {
            Type pcType = pc.GetType();
            object collider = pcType.GetField("Collider").GetValue(pc);
            object feather = pcType.GetField("FeatherCollider").GetValue(pc);
            object machine = p.GetType().GetField("StateMachine").GetValue(p);
            if (feather != null && (int) machine.GetType().GetProperty("State").GetValue(machine, null) == 19)
                collider = feather;
            object e = pcType.GetProperty("Entity").GetValue(pc, null);
            MethodInfo collideCheck = entity.GetMethod("CollideCheck", new[] { entity });
            bool hit;
            if (collider == null)
                hit = (bool) collideCheck.Invoke(p, new[] { e });
            else
            {
                object previous = colliderProp.GetValue(e, null);
                colliderProp.SetValue(e, collider, null);
                hit = (bool) collideCheck.Invoke(p, new[] { e });
                colliderProp.SetValue(e, previous, null);
            }
            if (hit)
                ((Delegate) pcType.GetField("OnCollide").GetValue(pc)).DynamicInvoke(p);
            return hit;
        }

        public static void VerifyReference() { Check(false); }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("player-collider: compiled PlayerCollider.Check matches the game in 400 cases");
        }
    }

    public static class CompiledBarrierRender
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original, replacement;
        static System.Reflection.Emit.DynamicMethod scalarReference;
        static string last;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.SeekerBarrierFast");
                if (fast == null)
                {
                    Console.WriteLine("barrier-render: compiled hooks not installed");
                    return new IntPtr[0];
                }
                Assembly game = FakeBatch.Game;
                Type vector = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
                Type color = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Color", true);
                original = game.GetType("Celeste.SeekerBarrier", true).GetMethod("Render", Type.EmptyTypes);
                RuntimeShape.RequireHash(original, "fc554d7591f9128dbb2fbecdccc6fbcdf46ca9d1e4c3005ebfc12172f2d8fedc");
                RuntimeShape.RequireHash(game.GetType("Monocle.MTexture", true).GetMethod("Draw", new[] { vector, vector, color }),
                    "ff0929a987865a9b94cffaeee4dedf398a5f3dc24069bd06672364874a1c11e0");
                replacement = fast.GetMethod("Render");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("barrier-render: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        static void Check(bool patched)
        {
            Assembly game = FakeBatch.Game;
            Type barrier = game.GetType("Celeste.SeekerBarrier", true), entity = game.GetType("Monocle.Entity", true);
            Type vector = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
            Type draw = game.GetType("Monocle.Draw", true);
            object savedBatch = FakeBatch.SpriteBatch;
            object savedPixel = draw.GetField("Pixel").GetValue(null);
            int kept = 0, culled = 0;
            try
            {
                draw.GetField("Pixel").SetValue(null, FakeBatch.Texture(1, 1, 1, 1, 0f, 0f));
                const float cx = 76848f, cy = -10612f;
                for (int i = 0; i < 16; i++)
                {
                    var rng = new Random(i * 31 + 5);
                    float w = 16 + rng.Next(0, 6) * 8, h = 16 + rng.Next(0, 6) * 8;
                    // Half straddle the view's edges, half lie anywhere around it.
                    float x = i % 2 == 0 ? cx - w / 2 : cx + 320 - w / 2, y = i % 3 == 0 ? cy - h / 2 : cy + 90;
                    if (i >= 8) { x = cx - 200 + rng.Next(0, 640); y = cy - 150 + rng.Next(0, 420); }
                    object b = barrier.GetConstructor(new[] { vector, typeof(float), typeof(float) })
                        .Invoke(new object[] { FakeBatch.Vector(x, y), w, h });
                    if (i % 4 != 3)
                    {
                        object level = FormatterServices.GetUninitializedObject(game.GetType("Celeste.Level", true));
                        object camera = Activator.CreateInstance(game.GetType("Monocle.Camera", true), 320, 180);
                        camera.GetType().GetProperty("Position").SetValue(camera, FakeBatch.Vector(cx, cy), null);
                        level.GetType().GetField("Camera").SetValue(level, camera);
                        entity.GetProperty("Scene").GetSetMethod(true).Invoke(b, new[] { level });
                    }
                    int n = ((System.Collections.ICollection) barrier.GetField("particles", All).GetValue(b)).Count;
                    object want = FakeBatch.New(n + 2), got = FakeBatch.New(n + 2);
                    FakeBatch.SpriteBatch = want;
                    // Expected sprites: what Pixel.Draw(Position + particle, Vector2.Zero,
                    // White * 0.5) queues -- MTexture.Draw's arguments through the
                    // reference SpriteBatch.Draw generator, which sprite-fast has just
                    // checked against draws made from the game's own code.
                    var particles = (System.Collections.IList) barrier.GetField("particles", All).GetValue(b);
                    object pixel = draw.GetField("Pixel").GetValue(null);
                    Type mt = pixel.GetType(), colorType = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Color", true);
                    object white = colorType.GetProperty("White").GetValue(null, null);
                    object half = colorType.GetMethod("op_Multiply", new[] { colorType, typeof(float) }).Invoke(null, new[] { white, (object) 0.5f });
                    object pos = entity.GetField("Position").GetValue(b);
                    MethodInfo add = vector.GetMethod("op_Addition", new[] { vector, vector });
                    object vt = mt.GetProperty("Texture").GetValue(pixel, null);
                    object t2d = vt.GetType().GetField("Texture").GetValue(vt);
                    object clip = mt.GetProperty("ClipRect").GetValue(pixel, null);
                    object origin = vector.GetMethod("op_Subtraction", new[] { vector, vector })
                        .Invoke(null, new[] { FakeBatch.Vector(0f, 0f), mt.GetProperty("DrawOffset").GetValue(pixel, null) });
                    if (scalarReference == null)
                        foreach (MethodInfo m in SpriteFastPath.FindMethods(FakeBatch.Fna))
                            if (m.GetParameters()[6].ParameterType == typeof(float))
                                scalarReference = SpriteFastPath.Generate(m, true);
                    object none = Enum.ToObject(scalarReference.GetParameters()[8].ParameterType, 0);
                    foreach (object particle in particles)
                        scalarReference.Invoke(null, new[] { want, t2d, add.Invoke(null, new[] { pos, particle }), clip, half,
                                                             (object) 0f, origin, (object) 1f, none, (object) 0f });
                    FakeBatch.SpriteBatch = got;
                    if (patched) original.Invoke(b, null);
                    else replacement.Invoke(null, new[] { b });
                    int k, c;
                    FakeBatch.CompareSubset(want, got, cx, cy, "barrier-render case " + i, out k, out c);
                    kept += k; culled += c;
                }
            }
            finally
            {
                FakeBatch.SpriteBatch = savedBatch;
                draw.GetField("Pixel").SetValue(null, savedPixel);
            }
            if (kept == 0 || culled == 0)
                throw new Exception("barrier-render: check exercised " + kept + " drawn and " + culled + " culled particles");
            last = kept + " drawn, " + culled + " culled";
        }

        public static void VerifyReference() { Check(false); }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("barrier-render: compiled SeekerBarrier.Render matches the game (" + last + " particles; culled ones off-view)");
        }
    }

    public static class CompiledWindSnow
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original, replacement;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.WindSnowFast");
                if (fast == null)
                {
                    Console.WriteLine("wind-snow: compiled hooks not installed");
                    return new IntPtr[0];
                }
                Assembly game = FakeBatch.Game;
                Type vector = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
                Type color = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Color", true);
                original = game.GetType("Celeste.WindSnowFG", true).GetMethod("Render", new[] { game.GetType("Monocle.Scene", true) });
                RuntimeShape.RequireHash(original, "b769f9b71009786a5e56e039d1f3d683f8bc32702daadc7a720bed7c3a9fe88c");
                RuntimeShape.RequireHash(game.GetType("Monocle.Atlas", true).GetProperty("Item").GetGetMethod(),
                    "aa309493cefd1485097460c3a137f13e73d7a5aad93471cca6d60a33b7a3eea1");
                RuntimeShape.RequireHash(game.GetType("Monocle.MTexture", true).GetMethod("DrawCentered", new[] { vector, color, vector, typeof(float) }),
                    "b7f939711ed17f89f96190228b3db85c0b1ee599790e6d07804925f69ebf1a01");
                replacement = fast.GetMethod("Render");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("wind-snow: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        // A real WindSnowFG (its constructor scatters 240 flakes), drawn into fake
        // batches against a fake level and a fake atlas holding particles/snow.
        static void Check(bool patched)
        {
            Assembly game = FakeBatch.Game;
            Type snow = game.GetType("Celeste.WindSnowFG", true), gfx = game.GetType("Celeste.GFX", true);
            Type atlas = game.GetType("Monocle.Atlas", true), mtexture = game.GetType("Monocle.MTexture", true);
            FieldInfo gameAtlas = gfx.GetField("Game");
            object savedBatch = FakeBatch.SpriteBatch, savedAtlas = gameAtlas.GetValue(null);
            try
            {
                object fakeAtlas = FormatterServices.GetUninitializedObject(atlas);
                var textures = (System.Collections.IDictionary) Activator.CreateInstance(
                    typeof(Dictionary<,>).MakeGenericType(typeof(string), mtexture), StringComparer.OrdinalIgnoreCase);
                object flake = FakeBatch.Texture(40, 60, 5, 5, 1f, 0f);
                foreach (string p in new[] { "Width", "Height" })
                    mtexture.GetProperty(p).GetSetMethod(true).Invoke(flake, new object[] { 7 });
                mtexture.GetProperty("Center").GetSetMethod(true).Invoke(flake, new[] { FakeBatch.Vector(3.5f, 3.5f) });
                textures["particles/snow"] = flake;
                atlas.GetField("textures", All).SetValue(fakeAtlas, textures);
                gameAtlas.SetValue(null, fakeAtlas);
                for (int i = 0; i < 6; i++)
                {
                    object fg = Activator.CreateInstance(snow);
                    snow.GetField("rotation", All).SetValue(fg, i == 0 ? 0f : i * 0.7f - 2f);
                    snow.GetField("scale", All).SetValue(fg, FakeBatch.Vector(1f + i * 0.25f, 1f));
                    snow.GetField("visibleFade", All).SetValue(fg, 1f - i * 0.1f);
                    object level = FormatterServices.GetUninitializedObject(game.GetType("Celeste.Level", true));
                    object camera = Activator.CreateInstance(game.GetType("Monocle.Camera", true), 320, 180);
                    camera.GetType().GetProperty("Position").SetValue(camera, FakeBatch.Vector(27168f + i * 13.5f, -20306f - i * 7f), null);
                    level.GetType().GetField("Camera").SetValue(level, camera);
                    level.GetType().GetField("Wind").SetValue(level, FakeBatch.Vector(i, i % 2 == 0 ? 0f : 40f));
                    object want = FakeBatch.New(256), got = FakeBatch.New(256);
                    FakeBatch.SpriteBatch = want;
                    if (patched) Reference(fg, level);
                    else original.Invoke(fg, new[] { level });
                    FakeBatch.SpriteBatch = got;
                    if (patched) original.Invoke(fg, new[] { level });
                    else replacement.Invoke(null, new[] { fg, level });
                    if (FakeBatch.Count(want) == 0)
                        throw new Exception("wind-snow: case " + i + " drew nothing");
                    FakeBatch.Compare(want, got, "wind-snow case " + i);
                }
            }
            finally
            {
                FakeBatch.SpriteBatch = savedBatch;
                gameAtlas.SetValue(null, savedAtlas);
            }
        }

        // The game's Render, written out through reflection (for after the detour).
        static void Reference(object fg, object level)
        {
            Assembly game = FakeBatch.Game;
            Type snow = fg.GetType(), vector = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
            Type color = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Color", true);
            if ((float) snow.GetField("Alpha").GetValue(fg) <= 0f) return;
            MethodInfo mul = color.GetMethod("op_Multiply", new[] { color, typeof(float) });
            object c = mul.Invoke(null, new[] { mul.Invoke(null, new[] { snow.GetField("Color").GetValue(fg), snow.GetField("visibleFade", All).GetValue(fg) }),
                                                snow.GetField("Alpha").GetValue(fg) });
            var positions = (Array) snow.GetField("positions", All).GetValue(fg);
            object wind = level.GetType().GetField("Wind").GetValue(level);
            int num = (int) ((float) vector.GetField("Y").GetValue(wind) == 0f ? (float) positions.Length : (float) positions.Length * 0.6f);
            object camera = level.GetType().GetField("Camera").GetValue(level);
            object offset = snow.GetField("CameraOffset").GetValue(fg);
            float lh = (float) snow.GetField("loopHeight", All).GetValue(fg), lw = (float) snow.GetField("loopWidth", All).GetValue(fg);
            object tex = game.GetType("Monocle.Atlas", true).GetProperty("Item").GetValue(game.GetType("Celeste.GFX", true).GetField("Game").GetValue(null), new object[] { "particles/snow" });
            MethodInfo draw = tex.GetType().GetMethod("DrawCentered", new[] { vector, color, vector, typeof(float) });
            for (int i = 0; i < positions.Length; i++)
            {
                object p = positions.GetValue(i);
                float x = (float) vector.GetField("X").GetValue(p), y = (float) vector.GetField("Y").GetValue(p);
                y -= (float) camera.GetType().GetProperty("Y").GetValue(camera, null) + (float) vector.GetField("Y").GetValue(offset);
                y %= lh; if (y < 0f) y += lh;
                x -= (float) camera.GetType().GetProperty("X").GetValue(camera, null) + (float) vector.GetField("X").GetValue(offset);
                x %= lw; if (x < 0f) x += lw;
                if (i < num)
                    draw.Invoke(tex, new[] { FakeBatch.Vector(x, y), c, snow.GetField("scale", All).GetValue(fg), snow.GetField("rotation", All).GetValue(fg) });
            }
        }

        public static void VerifyReference() { Check(false); }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("wind-snow: compiled WindSnowFG.Render matches the game in 6 cases");
        }
    }

    // FloatySpaceBlock.MoveToTarget (src/fasthook/FloatyFast.cs). Hooks install
    // before the game builds its Tracker tables, so no world can be assembled
    // here; equivalence is established on the desktop against the player's
    // assemblies (tools/tests/fasthook/check-floaty.cs: 300 worlds x 90 steps),
    // and this guards every game body that argument relies on by IL hash.
    public static class CompiledFloaty
    {
        static MethodInfo original, replacement;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.FloatyFast");
                Type rider = CompiledHooks.Type("CelesteVita.Fast.RiderFast");
                if (fast == null || rider == null)
                {
                    Console.WriteLine("floaty-moves: compiled hooks not installed");
                    return new IntPtr[0];
                }
                Assembly game = FakeBatch.Game;
                Type floaty = game.GetType("Celeste.FloatySpaceBlock", true), player = game.GetType("Celeste.Player", true);
                Type theo = game.GetType("Celeste.TheoCrystal", true);
                Type solid = game.GetType("Celeste.Solid", true), jump = game.GetType("Celeste.JumpThru", true);
                original = floaty.GetMethod("MoveToTarget", BindingFlags.Instance | BindingFlags.NonPublic);
                RuntimeShape.RequireHash(original, "1c01d0a539750e810098f6faf7d63d277bf59354dacb180c29fbd23857dde9a9");
                // Pure rider queries (state, speed and collision checks only).
                RuntimeShape.RequireHash(player.GetMethod("IsRiding", new[] { solid }),
                    "ceb1e3a40ea9cb6cc2b9ef980a8f9640d7811b087ad9bfb531edf4cf89310d38");
                RuntimeShape.RequireHash(player.GetMethod("IsRiding", new[] { jump }),
                    "a642f45279f8545954142a1cabeb50ca3dd5692d5dcb8225f4b12436257ce930");
                RuntimeShape.RequireHash(theo.GetMethod("IsRiding", new[] { solid }),
                    "ae810ec98b1e95814852477484f72c13f0ac83b100cd5d3e82a317d266212046");
                rider.GetField("PureOverrides").SetValue(null, new[] { player, theo });
                if (!System.IO.File.Exists(CompiledHooks.Root + "rider-candidates-off.txt"))
                {
                    fast.GetField("UseCandidates").SetValue(null, true);
                    Console.WriteLine("floaty-moves: per-group rider candidates enabled");
                }
                replacement = fast.GetMethod("MoveToTarget");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("floaty-moves: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        public static void VerifyPatched()
        {
            Console.WriteLine("floaty-moves: compiled MoveToTarget installed (rider answers reused when nothing moved)");
        }
    }

    // String.StartsWith(string) / EndsWith(string) (src/fasthook/StringFast.cs).
    // Build returns two (original, replacement) pairs for vita_string_hooks_install.
    public static class CompiledStrings
    {
        static MethodInfo[] originals, replacements;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.StringFast");
                if (fast == null)
                    return new IntPtr[0];
                originals = new[] { typeof(string).GetMethod("StartsWith", new[] { typeof(string) }),
                                    typeof(string).GetMethod("EndsWith", new[] { typeof(string) }) };
                RuntimeShape.RequireHash(originals[0], "fb11c99f3daae8c5b03b65b21052c678099ada0f464cecec5186c5b5e59609e8");
                RuntimeShape.RequireHash(originals[1], "8f8044be0a71af80bc26afa39fa4d544705a98949edcd2990e7e6217ac9e7b6e");
                replacements = new[] { fast.GetMethod("StartsWith"), fast.GetMethod("EndsWith") };
                Check(false);
                return new[] { originals[0].MethodHandle.Value, replacements[0].MethodHandle.Value,
                               originals[1].MethodHandle.Value, replacements[1].MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("string-prefix: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        static string Random(Random rng)
        {
            const string simple = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
            const string other = "-' .\u00e9\u0301\u00df\u0130\u00c5\u2010";
            var c = new char[rng.Next(0, 10)];
            for (int i = 0; i < c.Length; i++)
                c[i] = rng.Next(12) == 0 ? other[rng.Next(other.Length)] : simple[rng.Next(simple.Length)];
            return new string(c);
        }

        // Before the detour: compiled vs the original method; after: the
        // (patched) method vs the comparison overload the original calls.
        static void Check(bool patched)
        {
            var rng = new Random(77);
            for (int i = 0; i < 4000; i++)
            {
                string s = Random(rng), p = rng.Next(3) == 0 && s.Length > 0 ? s.Substring(0, rng.Next(s.Length + 1)) : Random(rng);
                if (rng.Next(4) == 0 && s.Length >= p.Length) p = s.Substring(s.Length - p.Length);
                for (int k = 0; k < 2; k++)
                {
                    bool want = patched ? (k == 0 ? s.StartsWith(p, StringComparison.CurrentCulture) : s.EndsWith(p, StringComparison.CurrentCulture))
                                        : (bool) originals[k].Invoke(s, new object[] { p });
                    bool got = patched ? (bool) originals[k].Invoke(s, new object[] { p })
                                       : (bool) replacements[k].Invoke(null, new object[] { s, p });
                    if (want != got)
                        throw new Exception("string-prefix: '" + s + "' / '" + p + "' differs (" + (k == 0 ? "StartsWith" : "EndsWith") + ")");
                }
            }
        }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("string-prefix: culture-sensitive StartsWith/EndsWith take the ordinal path for plain ASCII names (" +
                              System.Globalization.CultureInfo.CurrentCulture.Name + ")");
        }
    }

    public static class CompiledTileGrid
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        static MethodInfo original, replacement;
        static string last;

        public static IntPtr[] Build()
        {
            try
            {
                Type fast = CompiledHooks.Type("CelesteVita.Fast.TileGridFast");
                if (fast == null)
                    return new IntPtr[0];
                Type grid = FakeBatch.Game.GetType("Monocle.TileGrid", true);
                original = grid.GetMethod("Render", Type.EmptyTypes);
                RuntimeShape.RequireHash(original, "eacc0b44e2441f942ca3413edbb67c91729e23cfed135f0d4d619d4f8895842e");
                RuntimeShape.RequireHash(grid.GetMethod("GetClippedRenderTiles"), "ab1edaf92c0bbca4e6559a960d9f45a4b836622091e0193777febd6dfa83775e");
                RuntimeShape.RequireHash(grid.GetMethod("RenderAt"), "62c21bf34d42e692318fd46f7e3d8d811580721f44af69861dc5d332132cbebe");
                replacement = fast.GetMethod("Render");
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("tilegrid-clip: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        static void Check(bool patched)
        {
            Assembly game = FakeBatch.Game;
            Type grid = game.GetType("Monocle.TileGrid", true), entity = game.GetType("Monocle.Entity", true);
            object saved = FakeBatch.SpriteBatch;
            int empty = 0, drawn = 0, culledTiles = 0;
            Type batchType = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch", true);
            FieldInfo graphicsDevice = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Graphics.GraphicsResource", true).GetField("graphicsDevice", All);
            FieldInfo transform = batchType.GetField("transformMatrix", All);
            object device = null;
            try
            {
                object graphics = game.GetType("Monocle.Engine", true).GetProperty("Graphics").GetValue(null, null);
                if (graphics != null) device = graphics.GetType().GetProperty("GraphicsDevice").GetValue(graphics, null);
            }
            catch (Exception) { device = null; }
            Type matrix = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Matrix", true);
            try
            {
                const float cx = 76848f, cy = -10612f;
                object translation = matrix.GetMethod("CreateTranslation", new[] { typeof(float), typeof(float), typeof(float) })
                    .Invoke(null, new object[] { -cx, -cy, 0f });
                object camera = Activator.CreateInstance(game.GetType("Monocle.Camera", true), 320, 180);
                camera.GetType().GetProperty("Position").SetValue(camera, FakeBatch.Vector(cx, cy), null);
                for (int i = 0; i < 48; i++)
                {
                    var rng = new Random(i * 13 + 1);
                    int tx = 1 + rng.Next(12), ty = 1 + rng.Next(8);
                    object g = Activator.CreateInstance(grid, 8, 8, tx, ty);
                    object tiles = grid.GetField("Tiles").GetValue(g);
                    MethodInfo set = tiles.GetType().GetMethod("set_Item", new[] { typeof(int), typeof(int), game.GetType("Monocle.MTexture", true) });
                    for (int x = 0; x < tx; x++)
                        for (int y = 0; y < ty; y++)
                            if (rng.Next(3) != 0)
                                set.Invoke(tiles, new object[] { x, y, FakeBatch.Texture(rng.Next(0, 200), rng.Next(0, 200), 8, 8, 0f, 0f) });
                    grid.GetField("ClipCamera").SetValue(g, i % 6 == 5 ? null : camera);
                    grid.GetField("VisualExtend").SetValue(g, i % 4);
                    grid.GetField("Alpha").SetValue(g, i % 7 == 6 ? 0f : 1f);
                    // On, straddling and well off the 320x180 view.
                    float ex = cx - 140 + rng.Next(0, 600), ey = cy - 100 + rng.Next(0, 380);
                    object e = FakeBatch.Entity(ex, ey);
                    entity.GetMethod("Add", new[] { game.GetType("Monocle.Component", true) }).Invoke(e, new[] { g });
                    object want = FakeBatch.New(256), got = FakeBatch.New(256);
                    float vw = 0f, vh = 0f;
                    if (i % 6 == 5 && device != null)
                    {
                        // No clip camera: the compiled path culls against the real
                        // device's viewport under a camera-style translation.
                        foreach (object b in new[] { want, got })
                        {
                            graphicsDevice.SetValue(b, device);
                            transform.SetValue(b, translation);
                        }
                        object viewport = device.GetType().GetProperty("Viewport").GetValue(device, null);
                        vw = (int) viewport.GetType().GetProperty("Width").GetValue(viewport, null);
                        vh = (int) viewport.GetType().GetProperty("Height").GetValue(viewport, null);
                    }
                    FakeBatch.SpriteBatch = want;
                    if (patched)
                    {
                        // Render's own call: RenderAt(Entity.Position + Position).
                        Type vec = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
                        object at = vec.GetMethod("op_Addition", new[] { vec, vec }).Invoke(null,
                            new[] { entity.GetField("Position").GetValue(e), grid.GetField("Position").GetValue(g) });
                        grid.GetMethod("RenderAt").Invoke(g, new[] { at });
                    }
                    else original.Invoke(g, null);
                    FakeBatch.SpriteBatch = got;
                    if (patched) original.Invoke(g, null);
                    else replacement.Invoke(null, new[] { g });
                    if (vw > 0f)
                    {
                        int k, c;
                        FakeBatch.CompareSubset(want, got, cx, cy, vw, vh, "tilegrid-clip case " + i, out k, out c);
                        culledTiles += c;
                    }
                    else
                        FakeBatch.Compare(want, got, "tilegrid-clip case " + i);
                    if (FakeBatch.Count(want) == 0) empty++; else drawn++;
                }
            }
            finally
            {
                FakeBatch.SpriteBatch = saved;
            }
            if (empty == 0 || drawn == 0)
                throw new Exception("tilegrid-clip: check exercised " + empty + " empty and " + drawn + " drawn grids");
            last = empty + " empty, " + drawn + " drawn, " + culledTiles + " off-view tiles of unclipped grids omitted" +
                   (device == null ? " (no device: unclipped culling not exercised)" : "");
        }

        public static void VerifyReference() { Check(false); }

        public static void VerifyPatched()
        {
            Check(true);
            Console.WriteLine("tilegrid-clip: compiled TileGrid.Render matches the game (" + last + ")");
        }
    }
}

namespace CelesteVita
{
    // AnimatedTiles.Update and RenderAt (src/fasthook/AnimatedTilesFast.cs). The
    // check builds real AnimatedTiles over maps spanning several 50x50 segments,
    // some of them empty, clipped by cameras on, across and off the map, and
    // compares every tile's frame after an update and every queued vertex of a
    // render with the game's own result.
    static class AnimatedTilesCheck
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
        public static MethodInfo Update, RenderAt, FastUpdate, FastRenderAt, GameUpdate, GameRenderAt;

        public static bool Prepare(string tag)
        {
            Type fast = CompiledHooks.Type("CelesteVita.Fast.AnimatedTilesFast");
            if (fast == null)
            {
                Console.WriteLine(tag + ": compiled hooks not installed");
                return false;
            }
            Assembly game = FakeBatch.Game;
            Type tiles = game.GetType("Celeste.AnimatedTiles", true), vector = FakeBatch.Fna.GetType("Microsoft.Xna.Framework.Vector2", true);
            Update = tiles.GetMethod("Update", Type.EmptyTypes);
            RenderAt = tiles.GetMethod("RenderAt", new[] { vector });
            RuntimeShape.RequireHash(Update, "061ef60862e8a637291f267035c81f60ce47ce5499c07e3bb8780b17b7717248");
            RuntimeShape.RequireHash(RenderAt, "708e482a82f2e76cf60e02ce7124dcef77455b6a933fdedcc106420f1e22f89b");
            RuntimeShape.RequireHash(tiles.GetMethod("GetClippedRenderTiles"), "6bb9d30de3c5c2ed1e29acedba5a904ca60f50af59b046af7365475731e82a11");
            Type map = game.GetType("Monocle.VirtualMap`1", true);
            RuntimeShape.RequireHash(map.GetMethod("get_Item", new[] { typeof(int), typeof(int) }), "7ad897f6d176eb0f6215ccc993255549d05cbef6f1918ee745539aed4eac7ec3");
            RuntimeShape.RequireHash(map.GetConstructor(new[] { typeof(int), typeof(int), map.GetGenericArguments()[0] }), "dfc1aabe3731eb128d2e04127801a059d0162570d9afaa4c6f1d0bf6dd18616f");
            FastUpdate = fast.GetMethod("Update");
            FastRenderAt = fast.GetMethod("RenderAt");
            GameUpdate = fast.GetMethod("UpdateGame");
            GameRenderAt = fast.GetMethod("RenderAtGame");
            return true;
        }

        // patched: the game methods are detoured; the reference is then the
        // game's text compiled alongside (UpdateGame/RenderAtGame).
        public static string Check(bool patched)
        {
            Assembly game = FakeBatch.Game;
            Type tilesType = game.GetType("Celeste.AnimatedTiles", true), bankType = game.GetType("Celeste.AnimatedTilesBank", true);
            Type mtexture = game.GetType("Monocle.MTexture", true), entityType = game.GetType("Monocle.Entity", true);
            Type tileType = tilesType.GetNestedType("Tile", All);
            Type engine = game.GetType("Monocle.Engine", true);
            PropertyInfo deltaTime = engine.GetProperty("DeltaTime", All);
            object savedBatch = FakeBatch.SpriteBatch;
            float savedDelta = (float) deltaTime.GetValue(null, null);
            int cells = 0, updated = 0, drawn = 0;
            try
            {
                object bank = Activator.CreateInstance(bankType);
                MethodInfo add = bankType.GetMethod("Add");
                Type listType = typeof(List<>).MakeGenericType(mtexture);
                for (int a = 0; a < 4; a++)
                {
                    var frames = (System.Collections.IList) Activator.CreateInstance(listType);
                    for (int f = 0; f <= a; f++)
                        frames.Add(FakeBatch.Texture(16 * f, 8 * a, 8, 8, a == 2 ? 1f : 0f, 0f));
                    add.Invoke(bank, new object[] { "anim" + a, 0.07f + 0.05f * a, FakeBatch.Vector(a, -a), FakeBatch.Vector(4f, 4f + a), frames });
                }
                MethodInfo set = tilesType.GetMethod("Set");
                FieldInfo clipCamera = tilesType.GetField("ClipCamera"), tilesField = tilesType.GetField("tiles", All);
                FieldInfo frame = tileType.GetField("Frame");
                Type cameraType = game.GetType("Monocle.Camera", true);
                for (int c = 0; c < 10; c++)
                {
                    var rng = new Random(c * 7919 + 3);
                    int columns = 40 + rng.Next(0, 90), rows = 30 + rng.Next(0, 90);
                    object tiles = Activator.CreateInstance(tilesType, columns, rows, bank);
                    // Animated cells in a few blobs, leaving whole segments empty.
                    for (int b = 0; b < 4; b++)
                    {
                        int bx = rng.Next(0, columns), by = rng.Next(0, rows);
                        for (int n = 0; n < 40; n++)
                        {
                            int x = Math.Min(columns - 1, Math.Max(0, bx + rng.Next(-12, 13)));
                            int y = Math.Min(rows - 1, Math.Max(0, by + rng.Next(-12, 13)));
                            set.Invoke(tiles, new object[] { x, y, "anim" + rng.Next(0, 4), rng.Next(2) == 0 ? 1f : -1f, 1f });
                        }
                    }
                    object entity = FakeBatch.Entity(rng.Next(-40, 40) * 8f, rng.Next(-40, 40) * 8f);
                    entityType.GetMethod("Add", new[] { game.GetType("Monocle.Component", true) }).Invoke(entity, new[] { tiles });
                    if (c % 5 != 4)
                    {
                        object camera = Activator.CreateInstance(cameraType, 320, 180);
                        cameraType.GetProperty("Position").SetValue(camera, FakeBatch.Vector(rng.Next(-500, columns * 8) + 0.5f * rng.Next(0, 2), rng.Next(-300, rows * 8)), null);
                        clipCamera.SetValue(tiles, camera);
                    }
                    var all = new List<object>();
                    var segments = (Array) tilesField.GetValue(tiles).GetType().GetField("segments", All).GetValue(tilesField.GetValue(tiles));
                    foreach (object segment in segments)
                        if (segment != null)
                            foreach (object list in (Array) segment)
                                if (list != null)
                                    foreach (object tile in (System.Collections.IList) list)
                                        all.Add(tile);
                    cells += all.Count;
                    // Update: the same start frames, two steps each way.
                    var start = new float[all.Count];
                    for (int t = 0; t < all.Count; t++) start[t] = (float) frame.GetValue(all[t]);
                    var want = new float[all.Count];
                    for (int pass = 0; pass < 2; pass++)
                    {
                        deltaTime.GetSetMethod(true).Invoke(null, new object[] { pass == 0 ? 0.016666668f : 0.0333f + c * 0.001f });
                        for (int t = 0; t < all.Count; t++) frame.SetValue(all[t], start[t]);
                        if (patched) GameUpdate.Invoke(null, new[] { tiles }); else Update.Invoke(tiles, null);
                        for (int t = 0; t < all.Count; t++) { want[t] = (float) frame.GetValue(all[t]); frame.SetValue(all[t], start[t]); }
                        if (patched) Update.Invoke(tiles, null); else FastUpdate.Invoke(null, new[] { tiles });
                        for (int t = 0; t < all.Count; t++)
                        {
                            float got = (float) frame.GetValue(all[t]);
                            if (BitConverter.DoubleToInt64Bits(got) != BitConverter.DoubleToInt64Bits(want[t]))
                                throw new Exception("animated-tiles: case " + c + " tile " + t + " frame " + got + ", expected " + want[t]);
                            if (want[t] != start[t]) updated++;
                        }
                    }
                    // Render at a non-integral position.
                    object at = FakeBatch.Vector(rng.Next(-30, 30) + 0.25f, rng.Next(-30, 30) - 0.5f);
                    object wantBatch = FakeBatch.New(1024), gotBatch = FakeBatch.New(1024);
                    FakeBatch.SpriteBatch = wantBatch;
                    if (patched) GameRenderAt.Invoke(null, new[] { tiles, at }); else RenderAt.Invoke(tiles, new[] { at });
                    FakeBatch.SpriteBatch = gotBatch;
                    if (patched) RenderAt.Invoke(tiles, new[] { at }); else FastRenderAt.Invoke(null, new[] { tiles, at });
                    FakeBatch.Compare(wantBatch, gotBatch, "animated-tiles case " + c);
                    drawn += FakeBatch.Count(wantBatch);
                }
            }
            finally
            {
                FakeBatch.SpriteBatch = savedBatch;
                deltaTime.GetSetMethod(true).Invoke(null, new object[] { savedDelta });
            }
            if (updated == 0 || drawn == 0)
                throw new Exception("animated-tiles: check advanced " + updated + " frames and drew " + drawn + " tiles");
            return cells + " tiles, " + updated + " frame advances, " + drawn + " drawn";
        }
    }

    public static class CompiledAnimatedTilesUpdate
    {
        public static IntPtr[] Build()
        {
            try
            {
                if (!AnimatedTilesCheck.Prepare("animated-tiles"))
                    return new IntPtr[0];
                return new[] { AnimatedTilesCheck.Update.MethodHandle.Value, AnimatedTilesCheck.FastUpdate.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("animated-tiles: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        public static void VerifyReference() { AnimatedTilesCheck.Check(false); }

        public static void VerifyPatched()
        {
            Console.WriteLine("animated-tiles: compiled AnimatedTiles.Update matches the game (" + AnimatedTilesCheck.Check(true) + ")");
        }
    }

    public static class CompiledAnimatedTilesRender
    {
        public static IntPtr[] Build()
        {
            try
            {
                if (!AnimatedTilesCheck.Prepare("animated-tiles-render"))
                    return new IntPtr[0];
                return new[] { AnimatedTilesCheck.RenderAt.MethodHandle.Value, AnimatedTilesCheck.FastRenderAt.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine("animated-tiles-render: setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        public static void VerifyReference() { AnimatedTilesCheck.Check(false); }

        public static void VerifyPatched()
        {
            Console.WriteLine("animated-tiles-render: compiled AnimatedTiles.RenderAt matches the game (" + AnimatedTilesCheck.Check(true) + ")");
        }
    }
}
