// Celeste.PlayerCollider.Check, as compiled code. The player calls it on every
// PlayerCollider in the level, every simulation step: 1,123 crystal spinners in
// Summit g-01, of which only those within 128 pixels are collidable. The body is
// the game's, plus one early return: with no override collider, the check is
// player.CollideCheck(Entity), which is false whenever that entity is not
// collidable (Collide.Check tests b.Collidable) and has no side effects. The
// override-collider branch, which swaps the entity's collider, is unchanged.
using Monocle;
using Celeste;

namespace CelesteVita.Fast
{
    public static class PlayerColliderFast
    {
        public static bool Check(PlayerCollider self, Player player)
        {
            Collider collider = self.Collider;
            if (self.FeatherCollider != null && player.StateMachine.State == 19)
                collider = self.FeatherCollider;
            Entity entity = self.Entity;
            if (collider == null)
            {
                if (!entity.Collidable)
                    return false;
                if (player.CollideCheck(entity))
                {
                    self.OnCollide(player);
                    return true;
                }
                return false;
            }
            Collider previous = entity.Collider;
            entity.Collider = collider;
            bool hit = player.CollideCheck(entity);
            entity.Collider = previous;
            if (hit)
            {
                self.OnCollide(player);
                return true;
            }
            return false;
        }
    }
}
