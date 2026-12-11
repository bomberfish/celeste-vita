// Factories for the compiled tracker-list collision scans
// (src/fasthook/CollideListFast.cs): Collide.Check/First/All(Entity,
// IEnumerable<Entity>[, into]). Guarded by IL hash, then compared with the
// game's own methods (before and after the detour) on random lists of real
// entities with hitboxes -- overlapping, touching, apart, non-collidable, the
// querying entity itself -- and on a non-List sequence.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;

namespace CelesteVita
{
    static class CollisionListCheck_
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static;

        public static MethodInfo Original(string name)
        {
            Assembly game = FakeBatch.Game;
            Type entity = game.GetType("Monocle.Entity", true);
            Type seq = typeof(IEnumerable<>).MakeGenericType(entity);
            Type list = typeof(List<>).MakeGenericType(entity);
            Type collide = game.GetType("Monocle.Collide", true);
            return name == "All" ? collide.GetMethod("All", new[] { entity, seq, list })
                                 : collide.GetMethod(name, new[] { entity, seq });
        }

        public static IntPtr[] Build(string name, string hash, string tag)
        {
            try
            {
                if (System.IO.File.Exists(CompiledHooks.Root + "collision-lists-off.txt"))
                {
                    Console.WriteLine(tag + ": disabled by collision-lists-off.txt");
                    return new IntPtr[0];
                }
                Type fast = CompiledHooks.Type("CelesteVita.Fast.CollideListFast");
                if (fast == null)
                {
                    Console.WriteLine(tag + ": compiled hooks not installed");
                    return new IntPtr[0];
                }
                Assembly game = FakeBatch.Game;
                if (CollisionFast.ShapeHash(game) != "a91b8aafdcade07589c6ba5c88cdf8fd4542517048ee7c2394bf52abd83687b8")
                    throw new NotSupportedException("Unrecognized hitbox collision implementation");
                MethodInfo original = Original(name);
                RuntimeShape.RequireHash(original, hash);
                // The pair check the scans call, and the offset forms that call the scans.
                Type entity = game.GetType("Monocle.Entity", true);
                Type collide = game.GetType("Monocle.Collide", true);
                RuntimeShape.RequireHash(collide.GetMethod("Check", new[] { entity, entity }),
                    "fa20dbb64e1832c9ea83df86a4782d2c748fcfd5875199a54903b8dcd4433ee2");
                MethodInfo replacement = fast.GetMethod(name);
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception e)
            {
                Console.WriteLine(tag + ": setup failed; original retained: " + e);
                return new IntPtr[0];
            }
        }

        // patched: Original is detoured, so the reference is the game's text
        // re-run here through the pair check (which is what it does).
        public static string Check(string name, bool patched)
        {
            Assembly game = FakeBatch.Game;
            Type entity = game.GetType("Monocle.Entity", true);
            Type hitbox = game.GetType("Monocle.Hitbox", true);
            Type listType = typeof(List<>).MakeGenericType(entity);
            MethodInfo original = Original(name);
            MethodInfo fast = CompiledHooks.Type("CelesteVita.Fast.CollideListFast").GetMethod(name);
            MethodInfo pair = game.GetType("Monocle.Collide", true).GetMethod("Check", new[] { entity, entity });
            PropertyInfo collider = entity.GetProperty("Collider");
            FieldInfo collidable = entity.GetField("Collidable");
            var rng = new Random(4242);
            int hits = 0, cases = 0;
            for (int c = 0; c < 300; c++)
            {
                object a = FakeBatch.Entity(rng.Next(0, 64), rng.Next(0, 64));
                collider.SetValue(a, Activator.CreateInstance(hitbox, (float) rng.Next(1, 16), (float) rng.Next(1, 16), (float) rng.Next(-4, 4), (float) rng.Next(-4, 4)), null);
                IList items = (IList) Activator.CreateInstance(listType);
                int n = rng.Next(0, 24);
                for (int i = 0; i < n; i++)
                {
                    object e = i == n / 2 && c % 5 == 0 ? a : FakeBatch.Entity(rng.Next(0, 80), rng.Next(0, 80));
                    if (e != a)
                    {
                        collider.SetValue(e, Activator.CreateInstance(hitbox, (float) rng.Next(1, 20), (float) rng.Next(1, 20), 0f, 0f), null);
                        if (rng.Next(6) == 0) collidable.SetValue(e, false);
                    }
                    items.Add(e);
                }
                object seq = c % 7 == 6 ? (object) Array.CreateInstance(entity, items.Count) : items;
                if (seq is Array) items.CopyTo((Array) seq, 0);
                object want, got;
                IList wantInto = (IList) Activator.CreateInstance(listType), gotInto = (IList) Activator.CreateInstance(listType);
                if (patched)
                {
                    // The game's loop, over the pair check.
                    want = null;
                    if (name == "Check") want = false;
                    foreach (object e in (IEnumerable) seq)
                        if ((bool) pair.Invoke(null, new[] { a, e }))
                        {
                            if (name == "Check") { want = true; break; }
                            if (name == "First") { want = e; break; }
                            wantInto.Add(e);
                        }
                    if (name == "All") want = wantInto;
                    got = original.Invoke(null, name == "All" ? new[] { a, seq, gotInto } : new[] { a, seq });
                }
                else
                {
                    want = original.Invoke(null, name == "All" ? new[] { a, seq, wantInto } : new[] { a, seq });
                    got = fast.Invoke(null, name == "All" ? new[] { a, seq, gotInto } : new[] { a, seq });
                }
                if (name == "All")
                {
                    IList w = (IList) want, g = (IList) got;
                    if (w.Count != g.Count) throw new Exception("collision-lists: All case " + c + " found " + g.Count + ", expected " + w.Count);
                    for (int i = 0; i < w.Count; i++)
                        if (!ReferenceEquals(w[i], g[i])) throw new Exception("collision-lists: All case " + c + " differs at " + i);
                    hits += w.Count;
                }
                else if (!Equals(want, got))
                    throw new Exception("collision-lists: " + name + " case " + c + " returned " + got + ", expected " + want);
                else if (want != null && !Equals(want, false)) hits++;
                cases++;
            }
            if (hits == 0) throw new Exception("collision-lists: " + name + " check found no overlaps");
            return cases + " cases, " + hits + " hits";
        }
    }

    public static class CollisionListCheck
    {
        public static IntPtr[] Build() { return CollisionListCheck_.Build("Check", "6bce4c4166ad66fe52188a1726932572c8e977410e2e764ad76c597ec0ada6cb", "collision-lists"); }
        public static void VerifyReference() { CollisionListCheck_.Check("Check", false); }
        public static void VerifyPatched() { Console.WriteLine("collision-lists: compiled Collide.Check(Entity, list) matches the game (" + CollisionListCheck_.Check("Check", true) + ")"); }
    }

    public static class CollisionListFirst
    {
        public static IntPtr[] Build() { return CollisionListCheck_.Build("First", "cd4ddcc8cefb639de38fca74176426db29733d05b528917c57de58dc54a6f09b", "collision-lists"); }
        public static void VerifyReference() { CollisionListCheck_.Check("First", false); }
        public static void VerifyPatched() { Console.WriteLine("collision-lists: compiled Collide.First(Entity, list) matches the game (" + CollisionListCheck_.Check("First", true) + ")"); }
    }

    public static class CollisionListAll
    {
        public static IntPtr[] Build() { return CollisionListCheck_.Build("All", "355bd0405dd0fc7332c597039325d5147e5585820fcd1aa7cead97985c3c430f", "collision-lists"); }
        public static void VerifyReference() { CollisionListCheck_.Check("All", false); }
        public static void VerifyPatched() { Console.WriteLine("collision-lists: compiled Collide.All(Entity, list, into) matches the game (" + CollisionListCheck_.Check("All", true) + ")"); }
    }
}
