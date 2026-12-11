// Celeste.FloatySpaceBlock.MoveToTarget (Farewell's floating blocks), as
// compiled code.
//
// Each group master runs two passes over its platforms. Pass 0 moves the
// platforms that have a rider; pass 1 moves the rest. Both passes ask every
// platform HasRider(), which scans every actor in the level -- in Farewell's
// final room, 60 masters per step, a few milliseconds.
//
// When pass 0 finds no platform with a rider, it moves nothing, so pass 1 asks
// the same questions of an unchanged world and gets the same answers: those
// answers are reused -- until some platform's move in pass 1 shifts it by a
// whole pixel (which can carry or push actors); then the rest are asked again.
// Sub-pixel moves only accumulate a remainder and touch no actor. That holds because rider queries are pure (Actor's own
// IsRiding, overrides that return false, and the hash-checked Player and
// TheoCrystal overrides); if a scan consulted any other override, or pass 0
// moved anything, pass 1 asks again exactly as the game does. Everything else --
// order, arithmetic, the easing and sine calls, the moves -- is the game's.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using Celeste;
using Microsoft.Xna.Framework;
using Monocle;

namespace CelesteVita.Fast
{
    public static class FloatyFast
    {
        static bool[] answers = new bool[64];
        // rider-candidates (set by the installer; rider-candidates-off.txt clears it).
        public static bool UseCandidates;

        // entity-timing.txt diagnostic: where a master's step goes.
        public static long RiderTicks, MoveTicks, TotalTicks, Calls, Queries, Moves;

        static bool HasRider(Platform key)
        {
            if (ListsFast.Timing)
            {
                long t0 = Stopwatch.GetTimestamp();
                bool r = HasRiderCore(key);
                RiderTicks += Stopwatch.GetTimestamp() - t0;
                Queries++;
                return r;
            }
            return HasRiderCore(key);
        }

        static bool HasRiderCore(Platform key)
        {
            JumpThru jumpThru = key as JumpThru;
            Solid solid = key as Solid;
            if (candidatesValid && candidateSource._version == candidateVersion)
                return (jumpThru != null && RiderFast.JumpThruHasRiderAmong(jumpThru, candidates, candidateCount)) ||
                       (solid != null && RiderFast.SolidHasRiderAmong(solid, candidates, candidateCount));
            return (jumpThru != null && RiderFast.JumpThruHasRider(jumpThru)) ||
                   (solid != null && RiderFast.SolidHasRider(solid));
        }

        // Rider candidates for one group (one call, until something moves by a
        // whole pixel): the actors, in list order, that are not more than two
        // pixels from the box around all of the group's platforms. Every other
        // actor is "far" from each platform, which HasRider skips anyway -- valid
        // only when every actor's IsRiding is one HasRider may skip (Actor's own,
        // "return false", or the hash-checked pure overrides) and every platform
        // has a plain hitbox. Otherwise no candidates: the full scans run.
        static Actor[] candidates = new Actor[64];
        static int candidateCount, candidateVersion;
        static List<Entity> candidateSource;
        static bool candidatesValid;
        static readonly Type HitboxType = typeof(Hitbox);

        static void BuildCandidates(Dictionary<Platform, Vector2> moves)
        {
            candidatesValid = false;
            float l = float.PositiveInfinity, t = float.PositiveInfinity, r = float.NegativeInfinity, b = float.NegativeInfinity;
            Platform any = null;
            foreach (KeyValuePair<Platform, Vector2> move in moves)
            {
                Platform p = move.Key;
                Hitbox h = p.collider as Hitbox;
                if (h == null || h.GetType() != HitboxType || h.Entity != p || h.width < 0f || h.height < 0f)
                    return;
                float pl = h.Position.X + p.Position.X, pt = h.Position.Y + p.Position.Y;
                if (pl < l) l = pl;
                if (pt < t) t = pt;
                if (pl + h.width > r) r = pl + h.width;
                if (pt + h.height > b) b = pt + h.height;
                any = p;
            }
            if (any == null || any.Scene == null)
                return;
            List<Entity> actors = RiderFast.Actors(any);
            int n = 0;
            for (int i = 0; i < actors._size; i++)
            {
                Actor actor = (Actor) actors._items[i];
                Type type = actor.GetType();
                if (RiderFast.IsVirtual(RiderFast.SolidKindOf(type)) || RiderFast.IsVirtual(RiderFast.JumpKindOf(type)))
                    return;
                if (RiderFast.FarFromBox(actor, l, t, r, b))
                    continue;
                if (n == candidates.Length)
                    return;
                candidates[n++] = actor;
            }
            candidateCount = n;
            candidateSource = actors;
            candidateVersion = actors._version;
            candidatesValid = true;
        }

        public static void MoveToTarget(FloatySpaceBlock self)
        {
            if (ListsFast.Timing)
            {
                long t0 = Stopwatch.GetTimestamp();
                MoveToTargetCore(self);
                TotalTicks += Stopwatch.GetTimestamp() - t0;
                Calls++;
                return;
            }
            MoveToTargetCore(self);
        }

        static void MoveToTargetCore(FloatySpaceBlock self)
        {
            float num = (float) Math.Sin(self.sineWave) * 4f;
            Vector2 vector = Calc.YoYo(Ease.QuadIn(self.dashEase)) * self.dashDirection * 8f;
            Dictionary<Platform, Vector2> moves = self.Moves;
            if (answers.Length < moves.Count)
                answers = new bool[moves.Count * 2];
            bool[] flags = answers;
            bool reuse = true;
            RiderFast.ImpureSeen = false;
            if (UseCandidates)
                BuildCandidates(moves);
            for (int i = 0; i < 2; i++)
            {
                int k = 0;
                foreach (KeyValuePair<Platform, Vector2> move in moves)
                {
                    Platform key = move.Key;
                    bool flag;
                    if (i == 1 && reuse)
                        flag = flags[k];
                    else
                    {
                        flag = HasRider(key);
                        if (i == 0)
                            flags[k] = flag;
                    }
                    if ((flag || i != 0) && (!flag || i != 1))
                    {
                        if (i == 0)
                            reuse = false;   // pass 0 moved something
                        Vector2 value = move.Value;
                        Vector2 before = key.Position;
                        long m0 = ListsFast.Timing ? Stopwatch.GetTimestamp() : 0;
                        float num2 = MathHelper.Lerp(value.Y, value.Y + 12f, Ease.SineInOut(self.yLerp)) + num;
                        key.MoveToY(num2 + vector.Y);
                        key.MoveToX(value.X + vector.X);
                        if (ListsFast.Timing) { MoveTicks += Stopwatch.GetTimestamp() - m0; Moves++; }
                        // A whole-pixel move can carry or push actors, which can
                        // change later answers: from here on, ask again.
                        if (key.Position != before)
                        {
                            reuse = false;
                            // Actors may have been carried or pushed.
                            if (UseCandidates)
                                BuildCandidates(moves);
                        }
                    }
                    k++;
                }
                if (i == 0 && RiderFast.ImpureSeen)
                    reuse = false;
            }
            candidatesValid = false;
            candidateSource = null;
        }
    }
}
