// Compare actual Added/Update behavior and reject clouds with extra activity.
using System;
using System.Collections;
using System.Reflection;
using Celeste;
using CelesteVita;
using Microsoft.Xna.Framework;
using Monocle;

static class StaticCloudsTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Delegate rewritten;
    static int checks;

    sealed class Counter : Component
    {
        public int Calls;
        public Counter() : base(true, true) { }
        public override void Update() { Calls++; }
    }

    static void Check(bool condition)
    {
        checks++;
        if (!condition) throw new Exception("Cloud check failed: " + checks);
    }

    static Decal Make(string name, int frames = 1)
    {
        GFX.Game = (Atlas) Activator.CreateInstance(typeof(Atlas), true);
        for (int i = 0; i < frames; i++)
            GFX.Game["decals/" + name + i.ToString("00")] = new MTexture();
        return new Decal(name + "00.png", new Vector2(123, -45), new Vector2(-1, 1), 10);
    }

    static void Add(Decal decal, bool patched)
    {
        if (patched) rewritten.DynamicInvoke(decal, new Scene());
        else decal.Added(new Scene());
    }

    static void Main()
    {
        Tracker.Initialize();
        if (StaticClouds.Build().Length != 2) throw new Exception("Hook failed");
        StaticClouds.VerifyReference();
        rewritten = (Delegate) typeof(StaticClouds).GetField("root", All).GetValue(null);
        foreach (string family in new[] { "7-summit/", "10-farewell/clouds/" })
        foreach (string suffix in new[] { "a", "b", "bb", "bc", "bd", "c", "cb", "cc", "cd", "ce", "d", "db", "dc", "dd", "e", "f", "g", "h", "i", "j" })
        {
            string name = family + "cloud_" + suffix;
            Decal original = Make(name), candidate = Make(name);
            Add(original, false);
            Add(candidate, true);
            Check(original.Active && !candidate.Active);
            Check(candidate.Visible && candidate.Position == original.Position && candidate.Depth == original.Depth);
            Check(candidate.Components.Count == 1 && candidate.Components[0].GetType() == original.Components[0].GetType());
            foreach (string field in new[] { "scale", "frame", "animated", "parallax", "parallaxAmount" })
                Check(Equals(typeof(Decal).GetField(field, All).GetValue(original),
                             typeof(Decal).GetField(field, All).GetValue(candidate)));
            for (int i = 0; i < 100; i++) original.Update();
            Check((float) typeof(Decal).GetField("frame", All).GetValue(original) == 0f);
        }
        foreach (string name in new[] { "7-summit/cloud_a", "10-farewell/clouds/cloud_b", "other/cloud_a", "7-summit/cloud_custom" })
        {
            Decal animated = Make(name, 2);
            Add(animated, true);
            Check(animated.Active);
            Decal extra = Make(name);
            var counter = new Counter();
            extra.Add(counter);
            Add(extra, true);
            Check(extra.Active);
            extra.Update();
            Check(counter.Calls == 1);
        }
        Decal pending = Make("7-summit/cloud_a");
        Add(pending, false);
        PropertyInfo mode = typeof(ComponentList).GetProperty("LockMode", All);
        mode.SetValue(pending.Components, Enum.ToObject(mode.PropertyType, 1), null);
        pending.Add(new Counter());
        StaticClouds.AfterAdded(pending);
        Check(pending.Active);
        Check(!StaticClouds.IsCloudName("decals/10-farewell/finalflag"));
        Check(!StaticClouds.IsCloudName("decals/10-farewell/creature_a"));
        Console.WriteLine("Static clouds passed: " + checks + " construction and activity checks");
    }
}
