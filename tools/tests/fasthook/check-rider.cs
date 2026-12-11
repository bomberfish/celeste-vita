// Randomized comparison of the compiled HasRider (Solid and JumpThru) with the
// game's own, on real Trackers holding plain actors, Puffers (IsRiding = false),
// Players (state-dependent override) and TheoCrystals (Speed-dependent override).
using System;
using System.Reflection;
using System.Runtime.Serialization;

class CheckRider
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;

    static int Main()
    {
        Assembly game = Assembly.Load("Celeste"), fna = Assembly.Load("FNA");
        Type vector = fna.GetType("Microsoft.Xna.Framework.Vector2", true);
        Type entity = game.GetType("Monocle.Entity", true), tracker = game.GetType("Monocle.Tracker", true);
        Type actor = game.GetType("Celeste.Actor", true), solid = game.GetType("Celeste.Solid", true);
        Type jump = game.GetType("Celeste.JumpThru", true), level = game.GetType("Celeste.Level", true);
        Type hitbox = game.GetType("Monocle.Hitbox", true), sm = game.GetType("Monocle.StateMachine", true);
        Type fast = Assembly.Load("CelesteVitaFast").GetType("CelesteVita.Fast.RiderFast", true);
        // Tracker.Initialize scans the calling assembly; describe the tracked types
        // this test uses directly (Actor is tracked with its subclasses).
        var tracked = new System.Collections.Generic.Dictionary<Type, System.Collections.Generic.List<Type>>();
        foreach (string name in new[] { "Celeste.Actor", "Celeste.Puffer", "Celeste.Player", "Celeste.TheoCrystal" })
            tracked[game.GetType(name, true)] = new System.Collections.Generic.List<Type> { actor };
        tracker.GetProperty("TrackedEntityTypes").GetSetMethod(true).Invoke(null, new object[] { tracked });
        tracker.GetProperty("TrackedComponentTypes").GetSetMethod(true).Invoke(null,
            new object[] { new System.Collections.Generic.Dictionary<Type, System.Collections.Generic.List<Type>>() });
        tracker.GetProperty("StoredEntityTypes").GetSetMethod(true).Invoke(null, new object[] { new System.Collections.Generic.HashSet<Type> { actor } });
        tracker.GetProperty("StoredComponentTypes").GetSetMethod(true).Invoke(null, new object[] { new System.Collections.Generic.HashSet<Type>() });
        Func<float, float, object> V = (x, y) => Activator.CreateInstance(vector, x, y);
        var rng = new Random(2024);
        int rides = 0, n = 60000;
        for (int c = 0; c < n; c++)
        {
            object scene = FormatterServices.GetUninitializedObject(level);
            object t = Activator.CreateInstance(tracker, true);
            game.GetType("Monocle.Scene", true).GetProperty("Tracker").GetSetMethod(true).Invoke(scene, new[] { t });
            object platform = c % 2 == 0
                ? Activator.CreateInstance(solid, V(rng.Next(-8, 8), rng.Next(-8, 8)), (float) rng.Next(8, 32), (float) rng.Next(8, 24), false)
                : Activator.CreateInstance(jump, V(rng.Next(-8, 8), rng.Next(-8, 8)), rng.Next(8, 32), false);
            entity.GetProperty("Scene").GetSetMethod(true).Invoke(platform, new[] { scene });
            entity.GetField("Collidable").SetValue(platform, rng.Next(8) != 0);
            int count = rng.Next(0, 6);
            for (int k = 0; k < count; k++)
            {
                object a;
                int kind = rng.Next(4);
                Type at = kind == 0 ? actor : game.GetType(kind == 1 ? "Celeste.Puffer" : kind == 2 ? "Celeste.Player" : "Celeste.TheoCrystal", true);
                a = FormatterServices.GetUninitializedObject(at);
                int range = rng.Next(3) == 0 ? 80 : 24;
                actor.GetConstructor(new[] { vector }).Invoke(a, new[] { V(rng.Next(-range, range), rng.Next(-range, range) + (rng.Next(6) == 0 ? 0.5f : 0f)) });
                entity.GetProperty("Collider").SetValue(a, Activator.CreateInstance(hitbox, (float) rng.Next(4, 12), (float) rng.Next(4, 12), 0f, 0f), null);
                actor.GetField("IgnoreJumpThrus").SetValue(a, rng.Next(5) == 0);
                if (kind == 2)
                {
                    object machine = FormatterServices.GetUninitializedObject(sm);
                    int[] states = { 0, 1, 6, 9, 23, 0 };
                    sm.GetField("state", All).SetValue(machine, states[rng.Next(states.Length)]);
                    at.GetField("StateMachine").SetValue(a, machine);
                    at.GetField("Facing").SetValue(a, Enum.ToObject(at.GetField("Facing").FieldType, rng.Next(2) == 0 ? -1 : 1));
                    at.GetField("climbTriggerDir", All).SetValue(a, rng.Next(3) - 1);
                    at.GetField("Speed").SetValue(a, V(0f, rng.Next(3) - 1));
                }
                if (kind == 3)
                    at.GetField("Speed").SetValue(a, V(0f, rng.Next(2) == 0 ? 0f : 1f));
                tracker.GetMethod("EntityAdded", All).Invoke(t, new[] { a });
            }
            bool want = (bool) platform.GetType().GetMethod("HasRider").Invoke(platform, null);
            bool got = (bool) fast.GetMethod(c % 2 == 0 ? "SolidHasRider" : "JumpThruHasRider").Invoke(null, new[] { platform });
            if (want != got)
            {
                Console.WriteLine("rider mismatch at case " + c + ": game " + want + ", compiled " + got);
                return 1;
            }
            if (want) rides++;
        }
        Console.WriteLine(n + " rider queries match (" + rides + " ridden)");
        return 0;
    }
}
