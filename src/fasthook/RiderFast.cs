// Celeste's Solid.HasRider and JumpThru.HasRider, as compiled code.
//
// Both ask every actor in the level whether it rides the platform. Farewell's
// final room does this about 200 times per simulation step (each floating block
// group checks every block twice), against ~20 actors, through a virtual
// IsRiding, Entity.CollideCheck and Collide.Check: about a third of a step.
//
// Same loop, same order, same result. What changes is how each actor is asked,
// decided once per actor type:
//   * IsRiding is Actor's own: its body is inlined here (CollideCheck at
//     Position + UnitY for a solid; IgnoreJumpThrus, then CollideCheckOutside
//     for a jump-through), calling the compiled collision checks directly;
//   * IsRiding is overridden with exactly "return false" (Puffer, Seeker): the
//     answer is false, no call;
//   * anything else (Player, TheoCrystal, ...): the virtual call, as before.
// The installer guards the game bodies this relies on by IL hash.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Reflection;
using Celeste;
using Microsoft.Xna.Framework;
using Monocle;

namespace CelesteVita.Fast
{
    public static class RiderFast
    {
        const int Virtual = 0, Base = 1, Never = 2, KnownPure = 3;
        // Set when a scan consulted an IsRiding override not known to be a pure
        // query (FloatyFast reuses rider answers only when this stays false).
        public static bool ImpureSeen;
        // Overrides checked by IL hash at install time (Player, TheoCrystal):
        // state, speed and collision queries only.
        public static Type[] PureOverrides = new Type[0];
        static Type[] solidTypes = new Type[32], jumpTypes = new Type[32];
        static int[] solidKinds = new int[32], jumpKinds = new int[32];
        static int solidCount, jumpCount;

        static int Classify(Type actor, Type platform)
        {
            MethodInfo m = actor.GetMethod("IsRiding", BindingFlags.Instance | BindingFlags.Public, null, new[] { platform }, null);
            if (m == null)
                return Virtual;
            if (m.DeclaringType == typeof(Actor))
                return Base;
            byte[] il = m.GetMethodBody().GetILAsByteArray();
            if (il.Length == 2 && il[0] == 0x16 && il[1] == 0x2a)   // ldc.i4.0; ret
                return Never;
            if (Array.IndexOf(PureOverrides, m.DeclaringType) >= 0)
                return KnownPure;
            return Virtual;
        }

        static int Kind(Type t, Type[] types, int[] kinds, ref int count, Type platform)
        {
            for (int i = 0; i < count; i++)
                if ((object) types[i] == (object) t)
                    return kinds[i];
            int kind = Classify(t, platform);
            if (count < types.Length)
            {
                types[count] = t;
                kinds[count] = kind;
                count++;
            }
            return kind;
        }

        // True when the actor's and platform's plain hitboxes are more than two
        // pixels apart on some axis. Every IsRiding this file trusts (Actor's own,
        // "return false", Player's and TheoCrystal's) tests the actor's collider
        // at an offset of at most one pixel (UnitY, Facing, a climb direction of
        // -1/0/1), so a far actor cannot be riding. Anything else is not "far".
        static readonly Type HitboxType = typeof(Hitbox), PlayerType = typeof(Player);

        static bool Far(Actor actor, Platform platform)
        {
            Hitbox a = actor.collider as Hitbox, p = platform.collider as Hitbox;
            if (a == null || p == null || a.GetType() != HitboxType || p.GetType() != HitboxType ||
                a.Entity != actor || p.Entity != platform || a.width < 0f || a.height < 0f || p.width < 0f || p.height < 0f)
                return false;
            if (actor.GetType() == PlayerType)
            {
                int climb = ((Player) actor).climbTriggerDir;
                if (climb > 1 || climb < -1)
                    return false;
            }
            float al = a.Position.X + actor.Position.X, at = a.Position.Y + actor.Position.Y;
            float pl = p.Position.X + platform.Position.X, pt = p.Position.Y + platform.Position.Y;
            return al + a.width + 2f < pl || al - 2f > pl + p.width ||
                   at + a.height + 2f < pt || at - 2f > pt + p.height;
        }

        public static int SolidKindOf(Type actor)
        {
            return Kind(actor, solidTypes, solidKinds, ref solidCount, typeof(Solid));
        }

        public static int JumpKindOf(Type actor)
        {
            return Kind(actor, jumpTypes, jumpKinds, ref jumpCount, typeof(JumpThru));
        }

        public static bool IsVirtual(int kind) { return kind == Virtual; }

        // The actor-box test Far() applies, against a box instead of a platform:
        // true only when the actor's plain hitbox lies more than two pixels from
        // it on some axis (so it is also "far" from every platform inside it).
        public static bool FarFromBox(Actor actor, float l, float t, float r, float b)
        {
            Hitbox a = actor.collider as Hitbox;
            if (a == null || a.GetType() != HitboxType || a.Entity != actor || a.width < 0f || a.height < 0f)
                return false;
            if (actor.GetType() == PlayerType)
            {
                int climb = ((Player) actor).climbTriggerDir;
                if (climb > 1 || climb < -1)
                    return false;
            }
            float al = a.Position.X + actor.Position.X, at = a.Position.Y + actor.Position.Y;
            return al + a.width + 2f < l || al - 2f > r || at + a.height + 2f < t || at - 2f > b;
        }

        // SolidHasRider / JumpThruHasRider over a subset of the actor list (in
        // list order) whose complement is known to be Far from this platform and
        // to have no untrusted IsRiding override; see FloatyFast.
        public static bool SolidHasRiderAmong(Solid self, Actor[] actors, int count)
        {
            for (int i = 0; i < count; i++)
            {
                Actor actor = actors[i];
                int kind = Kind(actor.GetType(), solidTypes, solidKinds, ref solidCount, typeof(Solid));
                if (Far(actor, self))
                    continue;
                bool rides;
                if (kind == Base)
                    rides = CollideFast.CheckAt(actor, self, actor.Position + Vector2.UnitY);
                else if (kind == Never)
                    rides = false;
                else
                    rides = actor.IsRiding(self);
                if (rides)
                    return true;
            }
            return false;
        }

        public static bool JumpThruHasRiderAmong(JumpThru self, Actor[] actors, int count)
        {
            for (int i = 0; i < count; i++)
            {
                Actor actor = actors[i];
                int kind = Kind(actor.GetType(), jumpTypes, jumpKinds, ref jumpCount, typeof(JumpThru));
                if (Far(actor, self))
                    continue;
                bool rides;
                if (kind == Base)
                    rides = !actor.IgnoreJumpThrus && !CollideFast.Check(actor, self) &&
                            CollideFast.CheckAt(actor, self, actor.Position + Vector2.UnitY);
                else if (kind == Never)
                    rides = false;
                else
                    rides = actor.IsRiding(self);
                if (rides)
                    return true;
            }
            return false;
        }

        // entity-timing diagnostic: time spent fetching the actor list.
        public static long FetchTicks, Fetches;

        public static List<Entity> Actors(Platform self)
        {
            if (!ListsFast.Timing)
                return self.Scene.Tracker.GetEntities<Actor>();
            long t0 = Stopwatch.GetTimestamp();
            List<Entity> list = self.Scene.Tracker.GetEntities<Actor>();
            FetchTicks += Stopwatch.GetTimestamp() - t0;
            Fetches++;
            return list;
        }

        public static bool SolidHasRider(Solid self)
        {
            List<Entity> actors = Actors(self);
            int version = actors._version;
            for (int i = 0; ; i++)
            {
                if (version != actors._version)
                    throw new InvalidOperationException("Collection was modified; enumeration operation may not execute.");
                if (i >= actors._size)
                    break;
                Actor actor = (Actor) actors._items[i];
                int kind = Kind(actor.GetType(), solidTypes, solidKinds, ref solidCount, typeof(Solid));
                if (kind != Virtual && Far(actor, self))
                    continue;
                bool rides;
                if (kind == Base)
                    rides = CollideFast.CheckAt(actor, self, actor.Position + Vector2.UnitY);
                else if (kind == Never)
                    rides = false;
                else
                {
                    if (kind == Virtual) ImpureSeen = true;
                    rides = actor.IsRiding(self);
                }
                if (rides)
                    return true;
            }
            return false;
        }

        public static bool JumpThruHasRider(JumpThru self)
        {
            List<Entity> actors = Actors(self);
            int version = actors._version;
            for (int i = 0; ; i++)
            {
                if (version != actors._version)
                    throw new InvalidOperationException("Collection was modified; enumeration operation may not execute.");
                if (i >= actors._size)
                    break;
                Actor actor = (Actor) actors._items[i];
                int kind = Kind(actor.GetType(), jumpTypes, jumpKinds, ref jumpCount, typeof(JumpThru));
                if (kind != Virtual && Far(actor, self))
                    continue;
                bool rides;
                if (kind == Base)
                    rides = !actor.IgnoreJumpThrus && !CollideFast.Check(actor, self) &&
                            CollideFast.CheckAt(actor, self, actor.Position + Vector2.UnitY);
                else if (kind == Never)
                    rides = false;
                else
                {
                    if (kind == Virtual) ImpureSeen = true;
                    rides = actor.IsRiding(self);
                }
                if (rides)
                    return true;
            }
            return false;
        }
    }
}
