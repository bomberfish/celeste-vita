// Monocle's Collide.Check/First/All(Entity, IEnumerable<Entity>[, into]) -- the
// scans behind Entity.CollideCheck<T>, CollideFirst<T> and CollideAll<T>, as
// compiled code.
//
// Every actor pixel-move asks CollideFirst<Solid> (Farewell's final room has
// ~130 solids), and the player and puffers ask several more a step. The game
// walks the tracker's List<Entity> through IEnumerable: a boxed enumerator
// allocated per call and two interface calls per element, around a call to the
// pair check. Here a List<Entity> is indexed directly, with the version checked
// exactly where List<T>.Enumerator checks it (so modifying the list during the
// scan throws the same exception at the same point), and each pair goes
// straight to the compiled pair check (CollideFast) the game's call would reach.
// Same order, same first match, same additions to `into`. Any other sequence
// type takes the game's foreach. Installed only with the compiled pair check;
// the installer guards the game bodies by IL hash.
using System;
using System.Collections.Generic;
using Monocle;

namespace CelesteVita.Fast
{
    public static class CollideListFast
    {
        static InvalidOperationException Modified()
        {
            return new InvalidOperationException("Collection was modified; enumeration operation may not execute.");
        }

        public static bool Check(Entity a, IEnumerable<Entity> b)
        {
            List<Entity> list = b as List<Entity>;
            if (list == null || list.GetType() != typeof(List<Entity>))
            {
                foreach (Entity item in b)
                    if (CollideFast.Check(a, item))
                        return true;
                return false;
            }
            int version = list._version;
            for (int i = 0; ; i++)
            {
                if (version != list._version)
                    throw Modified();
                if (i >= list._size)
                    return false;
                if (CollideFast.Check(a, list._items[i]))
                    return true;
            }
        }

        public static Entity First(Entity a, IEnumerable<Entity> b)
        {
            List<Entity> list = b as List<Entity>;
            if (list == null || list.GetType() != typeof(List<Entity>))
            {
                foreach (Entity item in b)
                    if (CollideFast.Check(a, item))
                        return item;
                return null;
            }
            int version = list._version;
            for (int i = 0; ; i++)
            {
                if (version != list._version)
                    throw Modified();
                if (i >= list._size)
                    return null;
                Entity item = list._items[i];
                if (CollideFast.Check(a, item))
                    return item;
            }
        }

        public static List<Entity> All(Entity a, IEnumerable<Entity> b, List<Entity> into)
        {
            List<Entity> list = b as List<Entity>;
            if (list == null || list.GetType() != typeof(List<Entity>))
            {
                foreach (Entity item in b)
                    if (CollideFast.Check(a, item))
                        into.Add(item);
                return into;
            }
            int version = list._version;
            for (int i = 0; ; i++)
            {
                if (version != list._version)
                    throw Modified();
                if (i >= list._size)
                    return into;
                Entity item = list._items[i];
                if (CollideFast.Check(a, item))
                    into.Add(item);
            }
        }
    }
}
