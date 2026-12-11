// Two identical worlds (same seed): floating-block groups -- the master plus
// extra solids and jump-throughs in Moves -- and actors in a real Tracker, some
// riding. One world runs the game's FloatySpaceBlock.MoveToTarget, the other the
// compiled one, for many steps of sine motion; every platform's and actor's
// exact position (position + movement remainder) must stay identical.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;
using System.Runtime.Serialization;

class CheckFloaty
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;
    static Assembly game, fna;
    static Type vector, entity, actor, solid, jump, floaty, platform, tracker, scene, level, hitbox;

    static object V(float x, float y) { return Activator.CreateInstance(vector, x, y); }

    static int Main()
    {
        game = Assembly.Load("Celeste"); fna = Assembly.Load("FNA");
        vector = fna.GetType("Microsoft.Xna.Framework.Vector2", true);
        entity = game.GetType("Monocle.Entity", true); actor = game.GetType("Celeste.Actor", true);
        solid = game.GetType("Celeste.Solid", true); jump = game.GetType("Celeste.JumpThru", true);
        floaty = game.GetType("Celeste.FloatySpaceBlock", true); platform = game.GetType("Celeste.Platform", true);
        tracker = game.GetType("Monocle.Tracker", true); scene = game.GetType("Monocle.Scene", true);
        level = game.GetType("Celeste.Level", true); hitbox = game.GetType("Monocle.Hitbox", true);
        Type puffer = game.GetType("Celeste.Puffer", true), theo = game.GetType("Celeste.TheoCrystal", true);
        var tracked = new Dictionary<Type, List<Type>> {
            { actor, new List<Type> { actor } }, { puffer, new List<Type> { actor } }, { theo, new List<Type> { actor } },
            { solid, new List<Type> { solid } }, { floaty, new List<Type> { solid } }, { jump, new List<Type> { jump } } };
        tracker.GetProperty("TrackedEntityTypes").GetSetMethod(true).Invoke(null, new object[] { tracked });
        tracker.GetProperty("TrackedComponentTypes").GetSetMethod(true).Invoke(null, new object[] { new Dictionary<Type, List<Type>>() });
        tracker.GetProperty("StoredEntityTypes").GetSetMethod(true).Invoke(null, new object[] { new HashSet<Type> { actor, solid, jump, game.GetType("Celeste.Player", true) } });
        tracker.GetProperty("StoredComponentTypes").GetSetMethod(true).Invoke(null, new object[] { new HashSet<Type>() });

        Type fast = Assembly.Load("CelesteVitaFast").GetType("CelesteVita.Fast.FloatyFast", true);
        Type rider = Assembly.Load("CelesteVitaFast").GetType("CelesteVita.Fast.RiderFast", true);
        rider.GetField("PureOverrides").SetValue(null, new[] { theo });
        MethodInfo original = floaty.GetMethod("MoveToTarget", All), compiled = fast.GetMethod("MoveToTarget");
        int worlds = 300;
        foreach (bool candidates in new[] { false, true })
        {
        fast.GetField("UseCandidates").SetValue(null, candidates);
        Console.Write(candidates ? "rider candidates on: " : "rider candidates off: ");
        int mismatches = 0, moved = 0;
        for (int w = 0; w < worlds; w++)
        {
            object[] a = Build(w), b = Build(w);
            for (int step = 0; step < 90; step++)
            {
                foreach (object[] world in new[] { a, b })
                {
                    object master = world[0];
                    floaty.GetField("sineWave", All).SetValue(master, (float) (step * 0.21 + w));
                    floaty.GetField("yLerp", All).SetValue(master, step % 30 < 15 ? 0f : 0.6f);
                    floaty.GetField("dashEase", All).SetValue(master, step % 17 == 3 ? 1f : 0f);
                    floaty.GetField("dashDirection", All).SetValue(master, V(step % 2 == 0 ? 1f : -1f, 0f));
                }
                original.Invoke(a[0], null);
                compiled.Invoke(null, new[] { b[0] });
                string sa = State(a), sb = State(b);
                if (sa != sb) { Console.WriteLine("world " + w + " step " + step + ":\n " + sa + "\n " + sb); mismatches++; break; }
            }
            if (State(a) != State(Build(w))) moved++;
        }
        Console.WriteLine(worlds + " floating-block worlds x 90 steps: " + (mismatches == 0 ? "identical" : mismatches + " mismatches") +
                          " (" + moved + " worlds moved)");
        if (mismatches != 0) return 1;
        }

        // Platform.MoveH/MoveV against PlatformFast: random sub-pixel and whole-pixel
        // moves (carrying and pushing actors), with a real frame time.
        game.GetType("Monocle.Engine", true).GetProperty("DeltaTime").GetSetMethod(true).Invoke(null, new object[] { 1f / 60f });
        Type pf = Assembly.Load("CelesteVitaFast").GetType("CelesteVita.Fast.PlatformFast", true);
        MethodInfo gh = platform.GetMethod("MoveH", new[] { typeof(float) }), gv = platform.GetMethod("MoveV", new[] { typeof(float) });
        MethodInfo fh = pf.GetMethod("MoveH"), fv = pf.GetMethod("MoveV");
        for (int w = 0; w < worlds; w++)
        {
            object[] a = Build(1000 + w), b = Build(1000 + w);
            var rng = new Random(w);
            for (int step = 0; step < 120; step++)
            {
                int k = rng.Next(a.Length);
                if (!platform.IsInstanceOfType(a[k])) continue;
                float amount = rng.Next(4) == 0 ? (float) Math.Round(rng.NextDouble() * 6 - 3) * 0.5f : (float) (rng.NextDouble() - 0.5) * 0.7f;
                bool h = rng.Next(2) == 0;
                (h ? gh : gv).Invoke(a[k], new object[] { amount });
                (h ? fh : fv).Invoke(null, new[] { b[k], (object) amount });
                if (State(a) != State(b))
                {
                    Console.WriteLine("platform move mismatch: world " + w + " step " + step);
                    return 1;
                }
            }
        }
        Console.WriteLine(worlds + " platform-move worlds x 120 moves: identical");
        return 0;
    }

    // world[0] master, then platforms, then actors
    static object[] Build(int seed)
    {
        var rng = new Random(seed);
        object sc = FormatterServices.GetUninitializedObject(level);
        object t = Activator.CreateInstance(tracker, true);
        scene.GetProperty("Tracker").GetSetMethod(true).Invoke(sc, new[] { t });
        MethodInfo added = tracker.GetMethod("EntityAdded", All);
        var items = new List<object>();
        object master = FormatterServices.GetUninitializedObject(floaty);
        solid.GetConstructor(new[] { vector, typeof(float), typeof(float), typeof(bool) }).Invoke(master, new[] { V(0, 0), (object) 24f, (object) 16f, (object) true });
        var moves = (IDictionary) Activator.CreateInstance(typeof(Dictionary<,>).MakeGenericType(platform, vector));
        floaty.GetField("Moves").SetValue(master, moves);
        items.Add(master);
        int n = 1 + rng.Next(5);
        for (int k = 0; k < n; k++)
        {
            object p;
            float x = k * 40 - 60, y = rng.Next(-20, 20);
            if (k == 0) p = master;
            else if (rng.Next(3) == 0) p = Activator.CreateInstance(jump, V(x, y), 24, true);
            else p = Activator.CreateInstance(solid, V(x, y), 24f, 16f, true);
            if (k != 0) items.Add(p);
            moves[p] = entity.GetField("Position").GetValue(p);
        }
        foreach (object p in items)
        {
            entity.GetProperty("Scene").GetSetMethod(true).Invoke(p, new[] { sc });
            added.Invoke(t, new[] { p });
        }
        int actors = rng.Next(5);
        for (int k = 0; k < actors; k++)
        {
            int kind = rng.Next(3);
            Type at = kind == 0 ? actor : kind == 1 ? game.GetType("Celeste.Puffer", true) : game.GetType("Celeste.TheoCrystal", true);
            object a = FormatterServices.GetUninitializedObject(at);
            object on = items[rng.Next(items.Count)];
            float ax = (float) entity.GetProperty("X").GetValue(on, null) + rng.Next(0, 16);
            float ay = rng.Next(4) == 0 ? 200f : (float) entity.GetProperty("Top").GetValue(on, null) - 8f;   // riding, or far below
            actor.GetConstructor(new[] { vector }).Invoke(a, new[] { V(ax, ay) });
            entity.GetProperty("Collider").SetValue(a, Activator.CreateInstance(hitbox, 8f, 8f, 0f, 0f), null);
            if (kind == 2) at.GetField("Speed").SetValue(a, V(0f, 0f));
            // Squishes happen (stacked platforms); count them instead of running
            // the game's scene-dependent handlers. Same callback in both worlds.
            FieldInfo squish = actor.GetField("SquishCallback");
            Type data = squish.FieldType.GetMethod("Invoke").GetParameters()[0].ParameterType;
            squish.SetValue(a, System.Linq.Expressions.Expression.Lambda(squish.FieldType,
                System.Linq.Expressions.Expression.Empty(), System.Linq.Expressions.Expression.Parameter(data)).Compile());
            entity.GetProperty("Scene").GetSetMethod(true).Invoke(a, new[] { sc });
            added.Invoke(t, new[] { a });
            items.Add(a);
        }
        return items.ToArray();
    }

    static string State(object[] world)
    {
        var sb = new System.Text.StringBuilder();
        foreach (object e in world)
        {
            sb.Append(entity.GetField("Position").GetValue(e)).Append(' ');
            FieldInfo mc = (platform.IsInstanceOfType(e) ? platform : actor).GetField("movementCounter", All);
            sb.Append(mc.GetValue(e)).Append(' ');
            if (platform.IsInstanceOfType(e)) sb.Append(platform.GetField("LiftSpeed").GetValue(e));
            sb.Append(" | ");
        }
        return sb.ToString();
    }
}
