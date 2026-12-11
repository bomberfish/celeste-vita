// Preserve the original connector choices, including order and rounding edges.
using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Runtime.Serialization;
using Celeste;
using CelesteVita;
using Microsoft.Xna.Framework;
using Monocle;

static class CrystalNeighborsTest
{
    const BindingFlags All = BindingFlags.Instance | BindingFlags.Static |
                             BindingFlags.Public | BindingFlags.NonPublic;
    delegate float Length(ref Vector2 vector);
    static int checks;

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

    static void Check(bool valid)
    {
        checks++;
        if (!valid) throw new Exception("Neighbor check failed: " + checks);
    }

    static void Main()
    {
        var length = (Length) CrystalBorders.NeighborLength(typeof(Vector2)).CreateDelegate(typeof(Length));
        var random = new Random(9526);
        for (int i = 0; i < 100000; i++)
        {
            float radius = i < 50000 ? 24f + (i % 21 - 10) * 0.000001f : (float) random.NextDouble() * 100000;
            double angle = random.NextDouble() * Math.PI * 2;
            var vector = new Vector2(radius * (float) Math.Cos(angle), radius * (float) Math.Sin(angle));
            Check((vector.Length() < 24f) == (length(ref vector) < 24f));
        }
        foreach (float x in new[] { float.NaN, float.PositiveInfinity, float.NegativeInfinity, float.MaxValue, float.Epsilon, -0f, 24f, -24f })
        foreach (float y in new[] { float.NaN, 0f, float.PositiveInfinity, 24f })
        {
            var vector = new Vector2(x, y);
            Check((vector.Length() < 24f) == (length(ref vector) < 24f));
        }
        string previous = Environment.CurrentDirectory;
        string temporary = Path.Combine(Path.GetTempPath(), "crystal-neighbors-" + Guid.NewGuid());
        Directory.CreateDirectory(Path.Combine(temporary, "ux0:data/Celeste"));
        try
        {
            Environment.CurrentDirectory = temporary;
            File.WriteAllText("ux0:data/Celeste/crystal-neighbors.txt", "");
            CompareConstruction();
        }
        finally
        {
            Environment.CurrentDirectory = previous;
            Directory.Delete(temporary, true);
        }
        Console.WriteLine("Crystal neighbors passed: " + checks + " predicate and actual construction checks");
    }

    static void CompareConstruction()
    {
        Tags.Initialize();
        Tracker.Initialize();
        // The host entry assembly is this fixture, so register the two game
        // types that its real CreateSprites and SolidCheck methods query.
        foreach (Type type in new[] { typeof(CrystalStaticSpinner), typeof(Solid) })
        {
            Tracker.TrackedEntityTypes[type] = new List<Type> { type };
            Tracker.StoredEntityTypes.Add(type);
        }
        GFX.Game = (Atlas) Activator.CreateInstance(typeof(Atlas), true);
        foreach (string part in new[] { "fg", "bg" })
        {
            var texture = new MTexture();
            object storage = Empty(typeof(VirtualTexture));
            Set(storage, typeof(VirtualAsset), "Width", 24);
            Set(storage, typeof(VirtualAsset), "Height", 24);
            Set(texture, typeof(MTexture), "Texture", storage);
            Set(texture, typeof(MTexture), "Width", 24);
            Set(texture, typeof(MTexture), "Height", 24);
            Set(texture, typeof(MTexture), "ClipRect", new Rectangle(0, 0, 24, 24));
            GFX.Game["danger/crystal/" + part + "_blue00"] = texture;
        }
        Check(CrystalBorders.Build().Length == 2);
        CrystalBorders.VerifyReference();
        var candidate = (Delegate) typeof(CrystalBorders).GetField("root", All).GetValue(null);
        MethodInfo original = typeof(CrystalStaticSpinner).GetMethod("CreateSprites", All);
        var random = new Random(7256);
        for (int trial = 0; trial < 20; trial++)
        {
            var level = (Level) Empty(typeof(Level));
            Set(level, typeof(Scene), "Tracker", new Tracker());
            Set(level, typeof(Scene), "Entities", Activator.CreateInstance(typeof(EntityList), All,
                null, new object[] { level }, null));
            for (int i = 0; i < 120; i++)
            {
                var crystal = new CrystalStaticSpinner(new Vector2(random.Next(-60, 61), random.Next(-60, 61)),
                    i % 3 == 0, CrystalColor.Blue);
                typeof(Tracker).GetMethod("EntityAdded", All).Invoke(level.Tracker, new object[] { crystal });
            }
            CrystalStaticSpinner[] pair = new CrystalStaticSpinner[2];
            for (int i = 0; i < 2; i++)
            {
                Calc.Random = new Random(trial);
                pair[i] = new CrystalStaticSpinner(Vector2.Zero, trial % 2 == 0, CrystalColor.Blue);
                Set(pair[i], typeof(Entity), "Scene", level);
                if (i == 0) original.Invoke(pair[i], null);
                else candidate.DynamicInvoke(pair[i]);
            }
            FieldInfo filler = typeof(CrystalStaticSpinner).GetField("filler", All);
            Entity a = (Entity) filler.GetValue(pair[0]), b = (Entity) filler.GetValue(pair[1]);
            Check((a == null) == (b == null));
            if (a == null) continue;
            Check(a.Components.Count == b.Components.Count);
            for (int i = 0; i < a.Components.Count; i++)
            {
                var left = (Image) a.Components[i];
                var right = (Image) b.Components[i];
                Check(left.Texture == right.Texture && left.Position == right.Position &&
                      left.Rotation == right.Rotation && left.Origin == right.Origin &&
                      left.Color == right.Color && left.Scale == right.Scale);
            }
        }
    }
}
