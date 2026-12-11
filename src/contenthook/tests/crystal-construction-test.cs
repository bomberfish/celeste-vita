// Exercise the actual supplied AddSprite, including incremental construction.
using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.Serialization;
using Celeste;
using CelesteVita;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

static class CrystalConstructionTest
{
    const BindingFlags All = BindingFlags.Instance | BindingFlags.Static |
                             BindingFlags.Public | BindingFlags.NonPublic;

    static object Empty(Type type)
    {
        object value = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(value);
        return value;
    }

    static void Set(object value, Type owner, string name, object data)
    {
        owner.GetProperty(name, All).GetSetMethod(true).Invoke(value, new[] { data });
    }

    static Entity Filler(CrystalStaticSpinner spinner)
    {
        return (Entity) typeof(CrystalStaticSpinner).GetField("filler", All).GetValue(spinner);
    }

    static void Main()
    {
        string previous = Environment.CurrentDirectory;
        string temporary = Path.Combine(Path.GetTempPath(), "crystal-construction-" + Guid.NewGuid());
        Directory.CreateDirectory(Path.Combine(temporary, "ux0:data/Celeste"));
        try
        {
            Environment.CurrentDirectory = temporary;
            File.WriteAllText("ux0:data/Celeste/crystal-fillers.txt", "idle\n");
            File.WriteAllText("ux0:data/Celeste/crystal-geometry.txt", "");
            Run();
        }
        finally
        {
            Environment.CurrentDirectory = previous;
            Directory.Delete(temporary, true);
        }
    }

    static void Run()
    {
        Tags.Initialize();
        if (CrystalFillers.Build().Length != 2) throw new Exception("Construction hook failed");
        CrystalFillers.VerifyReference();
        var rewritten = (Delegate) typeof(CrystalFillers).GetField("root", All).GetValue(null);
        MethodInfo original = typeof(CrystalStaticSpinner).GetMethod("AddSprite", All);
        var liveBounds = CrystalFillers.GenerateBounds(typeof(Player).Assembly);
        var level = (Level) Empty(typeof(Level));
        level.Camera = new Camera(320, 180);
        object entities = Activator.CreateInstance(typeof(EntityList), All, null, new object[] { level }, null);
        Set(level, typeof(Scene), "Entities", entities);
        GFX.Game = (Atlas) Activator.CreateInstance(typeof(Atlas), true);
        var virtualTexture = (VirtualTexture) Empty(typeof(VirtualTexture));
        virtualTexture.Texture = (Texture2D) Empty(typeof(Texture2D));
        for (int i = 0; i < 3; i++)
        {
            var texture = new MTexture();
            Set(texture, typeof(MTexture), "Texture", virtualTexture);
            Set(texture, typeof(MTexture), "ClipRect", new Rectangle(i * 30, 0, 16 + i * 3, 24 - i * 2));
            Set(texture, typeof(MTexture), "DrawOffset", new Vector2(i - 1, i * 2));
            Set(texture, typeof(MTexture), "Width", 24);
            Set(texture, typeof(MTexture), "Height", 24);
            GFX.Game["danger/crystal/bg_blue" + i.ToString("00")] = texture;
        }
        var random = new Random(7267);
        int checks = 0;
        for (int trial = 0; trial < 250; trial++)
        {
            Vector2 position = new Vector2(random.Next(-100000, 100001), random.Next(-100000, 100001));
            var reference = new CrystalStaticSpinner(position, false, CrystalColor.Blue);
            var candidate = new CrystalStaticSpinner(position, false, CrystalColor.Blue);
            Set(reference, typeof(Entity), "Scene", level);
            Set(candidate, typeof(Entity), "Scene", level);
            int count = random.Next(1, 9);
            for (int i = 0; i < count; i++)
            {
                // AddSprite builds its child before Scene.UpdateLists adds it.
                if (Filler(reference) != null) Set(Filler(reference), typeof(Entity), "Scene", null);
                if (Filler(candidate) != null) Set(Filler(candidate), typeof(Entity), "Scene", null);
                var offset = new Vector2(random.Next(-12, 13), random.Next(-12, 13));
                int seed = random.Next();
                Calc.Random = new Random(seed);
                original.Invoke(reference, new object[] { offset });
                Calc.Random = new Random(seed);
                rewritten.DynamicInvoke(candidate, offset);
                Entity a = Filler(reference), b = Filler(candidate);
                Set(a, typeof(Entity), "Scene", level);
                Set(b, typeof(Entity), "Scene", level);
                if (!(b is ICrystalFiller) || b.Active ||
                    !(bool) b.GetType().GetField("GeometryReady").GetValue(b))
                    throw new Exception("Original construction did not seal an inactive connector");
                if (a.Components.Count != b.Components.Count || a.Depth != b.Depth)
                    throw new Exception("Connector construction changed layout or depth");
                for (int imageIndex = 0; imageIndex < a.Components.Count; imageIndex++)
                {
                    var left = (Image) a.Components[imageIndex];
                    var right = (Image) b.Components[imageIndex];
                    if (left.Texture != right.Texture || left.Position != right.Position ||
                        left.Rotation != right.Rotation || left.Origin != right.Origin ||
                        left.Scale != right.Scale || left.Color != right.Color)
                        throw new Exception("Connector artwork differs from original construction");
                }
                // Test each partial build: additional connectors must enlarge
                // the shape immediately, without waiting for the next frame.
                for (int movement = 0; movement < 16; movement++)
                {
                    b.Position = position + new Vector2(random.Next(-400, 401), random.Next(-400, 401));
                    level.Camera.Position = position + new Vector2(random.Next(-600, 601), random.Next(-600, 601));
                    if (CrystalFillers.Outside(b) && !liveBounds(b))
                        throw new Exception("Incremental construction or movement hid visible artwork");
                    checks++;
                }
                b.Position = position;
            }
        }
        Console.WriteLine("PASS: original connector artwork and " + checks + " incremental shape/movement checks");
    }
}
