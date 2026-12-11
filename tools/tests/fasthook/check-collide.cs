// Randomized comparison of the compiled Collide.Check / Check(at) against the
// game's own methods (unpatched, desktop): hitboxes, circles, collider lists,
// fractional/NaN positions, non-collidable targets, self checks.
using System;
using System.Reflection;

class CheckCollide
{
    static int Main()
    {
        Assembly game = Assembly.Load("Celeste"), fna = Assembly.Load("FNA");
        Type entity = game.GetType("Monocle.Entity", true), hitbox = game.GetType("Monocle.Hitbox", true);
        Type circle = game.GetType("Monocle.Circle", true), list = game.GetType("Monocle.ColliderList", true);
        Type collider = game.GetType("Monocle.Collider", true);
        Type vector = fna.GetType("Microsoft.Xna.Framework.Vector2", true);
        Type collide = game.GetType("Monocle.Collide", true);
        MethodInfo pair = collide.GetMethod("Check", new[] { entity, entity });
        MethodInfo at = collide.GetMethod("Check", new[] { entity, entity, vector });
        Type fast = Assembly.Load("CelesteVitaFast").GetType("CelesteVita.Fast.CollideFast", true);
        MethodInfo fpair = fast.GetMethod("Check"), fat = fast.GetMethod("CheckAt");
        var rng = new Random(77);
        Func<float> coord = () => rng.Next(12) == 0 ? (float) Math.Round(rng.NextDouble() * 40 - 20, 1)
                                                    : (float) rng.Next(-20, 20);
        Func<object> shape = () =>
        {
            int k = rng.Next(5);
            if (k == 3) return Activator.CreateInstance(circle, (float) rng.Next(1, 12), coord(), coord());
            if (k == 4) return Activator.CreateInstance(list, new object[] { new[] {
                Activator.CreateInstance(hitbox, (float) rng.Next(1, 16), (float) rng.Next(1, 16), coord(), coord()),
                Activator.CreateInstance(circle, 6f, 0f, 0f) }.CastTo(collider) });
            return Activator.CreateInstance(hitbox, (float) rng.Next(0, 24), (float) rng.Next(0, 24), coord(), coord());
        };
        int hits = 0, n = 200000;
        for (int i = 0; i < n; i++)
        {
            object a = Activator.CreateInstance(entity), b = i % 50 == 0 ? a : Activator.CreateInstance(entity);
            if (rng.Next(20) != 0) entity.GetProperty("Collider").SetValue(a, shape(), null);
            if (b != a && rng.Next(20) != 0) entity.GetProperty("Collider").SetValue(b, shape(), null);
            entity.GetField("Collidable").SetValue(b, rng.Next(4) != 0);
            entity.GetField("Position").SetValue(a, Activator.CreateInstance(vector, coord(), coord()));
            entity.GetField("Position").SetValue(b, Activator.CreateInstance(vector, i % 997 == 0 ? float.NaN : coord(), coord()));
            object where = Activator.CreateInstance(vector, coord(), coord());
            bool want = (bool) pair.Invoke(null, new[] { a, b }), got = (bool) fpair.Invoke(null, new[] { a, b });
            bool wantAt = (bool) at.Invoke(null, new[] { a, b, where }), gotAt = (bool) fat.Invoke(null, new[] { a, b, where });
            if (want != got || wantAt != gotAt)
            {
                Console.WriteLine("mismatch at case " + i);
                return 1;
            }
            if (want) hits++;
        }
        Console.WriteLine(n + " collision pairs match (" + hits + " hits)");
        return 0;
    }
}

static class Ext
{
    public static Array CastTo(this object[] items, Type element)
    {
        Array a = Array.CreateInstance(element, items.Length);
        for (int i = 0; i < items.Length; i++) a.SetValue(items[i], i);
        return a;
    }
}
