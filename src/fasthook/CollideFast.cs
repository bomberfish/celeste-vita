// Monocle's Collide.Check(Entity, Entity) and Collide.Check(Entity, Entity,
// Vector2), as compiled code: the same plain-hitbox fast path as the generated
// collision hook (src/contenthook/CollisionFast.cs) -- non-collidable targets
// rejected first, then the four hitbox edge comparisons with the game's own
// (local edge + entity position) float sums -- and the game's general path for
// everything else. These run thousands of times per simulation step in Farewell
// (moving blocks asking every actor whether it rides them) and Summit (the
// player against every spinner). The installer guards the game's bodies and
// the shape getters the fast path reads by IL hash.
using Microsoft.Xna.Framework;
using Monocle;

namespace CelesteVita.Fast
{
    public static class CollideFast
    {
        public static bool Check(Entity a, Entity b)
        {
            if (a != null && b != null)
            {
                if (a == b || !b.Collidable)
                    return false;
                Hitbox first = a.collider as Hitbox, second = b.collider as Hitbox;
                if (first != null && second != null && first.GetType() == typeof(Hitbox) &&
                    second.GetType() == typeof(Hitbox) && first.Entity == a && second.Entity == b)
                    return Overlap(first, a.Position, second, b.Position);
            }
            // The game's body.
            if (a.Collider == null || b.Collider == null)
                return false;
            if (a != b && b.Collidable)
                return a.Collider.Collide(b);
            return false;
        }

        public static bool CheckAt(Entity a, Entity b, Vector2 at)
        {
            if (a != null && b != null)
            {
                if (a == b || !b.Collidable)
                    return false;
                Hitbox first = a.collider as Hitbox, second = b.collider as Hitbox;
                if (first != null && second != null && first.GetType() == typeof(Hitbox) &&
                    second.GetType() == typeof(Hitbox) && first.Entity == a && second.Entity == b)
                    return Overlap(first, at, second, b.Position);
            }
            // The game's body (its inner Check is the method above once installed).
            Vector2 position = a.Position;
            a.Position = at;
            bool result = Collide.Check(a, b);
            a.Position = position;
            return result;
        }

        // Hitbox.Intersects on absolute edges, each formed as the game forms it.
        static bool Overlap(Hitbox first, Vector2 at, Hitbox second, Vector2 other)
        {
            if (!(first.Position.X + at.X < second.Position.X + second.width + other.X))
                return false;
            if (!(first.Position.X + first.width + at.X > second.Position.X + other.X))
                return false;
            if (!(first.Position.Y + first.height + at.Y > second.Position.Y + other.Y))
                return false;
            return first.Position.Y + at.Y < second.Position.Y + second.height + other.Y;
        }
    }
}
