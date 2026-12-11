// Entity and component list traversal (Monocle's EntityList.Update/RenderExcept
// and ComponentList.Update/Render) as compiled code. The runtime-generated
// versions (src/contenthook/UpdateLists.cs) already replace these with indexed
// loops, but as DynamicMethods they run as ARM32 JIT code and sit in the middle
// of every frame. Same behaviour: foreach over the same List keeps the
// modified-collection check (List<T>'s own version field, read directly via a
// publicized mscorlib), the Active/Visible and tag tests and callback order
// are unchanged, and ComponentList's lock is cycled through its own setter
// whenever lifecycle changes are queued. The installer guards the game methods
// by IL hash and selects the options below from the same markers as before.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using Monocle;

namespace CelesteVita.Fast
{
    public static class ListsFast
    {
        // component-idle.txt: an open, empty-queued list holding nothing or one
        // inactive component has nothing to update.
        public static bool IdleComponents;
        // component-locks.txt: with both queues empty the setter only stores the mode.
        public static bool FastLocks;

        public static void EntityListUpdate(EntityList self)
        {
            if (Timing && (++updates & 7) == 0)
            {
                TimedUpdate(self);
                return;
            }
            List<Entity> list = self.entities;
            int version = list._version;
            for (int i = 0; ; i++)
            {
                if (version != list._version)
                    throw Modified();
                if (i >= list._size)
                    break;
                Entity entity = list._items[i];
                if (entity.Active)
                {
                    if ((object) entity.GetType() == (object) HiddenSpinner && !entity.Visible &&
                        StaysHidden((Celeste.CrystalStaticSpinner) entity))
                        continue;
                    entity.Update();
                }
            }
        }

        // hidden-spinners.txt: CrystalStaticSpinner (exactly that type) when
        // invisible. Its Update is then "Collidable = false; if (InView()) {...};
        // if (filler != null) filler.Position = Position;". When the spinner is
        // still out of view that is done here, in the loop, with InView's own
        // comparisons; a spinner coming into view runs the game's Update. Summit
        // g-01 has ~1,000 such spinners each simulation step. Set by the
        // installer once the game bodies match by IL hash.
        public static Type HiddenSpinner;

        public static bool StaysHidden(Celeste.CrystalStaticSpinner self)
        {
            Celeste.Level level = self.Scene as Celeste.Level;
            if (level == null || level.Camera == null)
                return false;   // the game's Update meets the same null
            Camera camera = level.Camera;
            float x = self.Position.X, y = self.Position.Y;
            if (x > camera.position.X - 16f && y > camera.position.Y - 16f && x < camera.position.X + 320f + 16f &&
                y < camera.position.Y + 180f + 16f)
                return false;   // comes into view: the game's Update
            self.Collidable = false;
            Entity filler = self.filler;
            if (filler != null)
                filler.Position = self.Position;
            return true;
        }

        // List<T>.Enumerator's exception, raised at the same points: the loops
        // below index the list's array directly (no MoveNext/Current calls per
        // element) and check its version exactly where the enumerator does.
        static InvalidOperationException Modified()
        {
            return new InvalidOperationException("Collection was modified; enumeration operation may not execute.");
        }

        public static void EntityListRenderExcept(EntityList self, int excludeTags)
        {
            if (Timing && (++renders & 7) == 0)
            {
                TimedRender(self, excludeTags);
                return;
            }
            List<Entity> list = self.entities;
            int version = list._version;
            for (int i = 0; ; i++)
            {
                if (version != list._version)
                    throw Modified();
                if (i >= list._size)
                    break;
                Entity entity = list._items[i];
                if (entity.Visible && (entity.tag & excludeTags) == 0)   // !TagCheck(excludeTags)
                    entity.Render();
            }
        }

        // entity-timing.txt (diagnostic): every 8th update and render pass is
        // timed per entity type; the totals are logged every 10 seconds.
        public static bool Timing;
        static int updates, renders;
        static long lastReport;
        static readonly Dictionary<string, long[]> updateTime = new Dictionary<string, long[]>();
        static readonly Dictionary<string, long[]> renderTime = new Dictionary<string, long[]>();

        static readonly Dictionary<Type, string> names = new Dictionary<Type, string>();

        // Keyed by type name; floating-block group masters (which move the whole
        // group) are charged separately from ordinary blocks. Slot 2 is the worst call.
        static string KeyOf(Entity entity)
        {
            Type type = entity.GetType();
            string key;
            if (!names.TryGetValue(type, out key))
                names[type] = key = type.FullName;
            Celeste.FloatySpaceBlock floaty = entity as Celeste.FloatySpaceBlock;
            if (floaty != null && floaty.MasterOfGroup)
                key = "Celeste.FloatySpaceBlock (group master)";
            return key;
        }

        static void Charge(Dictionary<string, long[]> table, Entity entity, long ticks)
        {
            string key = KeyOf(entity);
            long[] slot;
            if (!table.TryGetValue(key, out slot))
                table[key] = slot = new long[3];
            slot[0] += ticks;
            slot[1]++;
            if (ticks > slot[2]) slot[2] = ticks;
        }

        // Consecutive entities of the same kind are timed as one run, so the
        // clock is read at run boundaries only (a per-entity read costs about as
        // much as a hidden spinner's whole update). Spinners are split by
        // visibility before the update.
        static int sampledUpdates, sampledRenders;

        static void TimedUpdate(EntityList self)
        {
            MaybeReport();
            sampledUpdates++;
            Type runType = null;
            bool runHidden = false;
            Entity runFirst = null;
            int runCount = 0;
            long runStart = 0;
            foreach (Entity entity in self.entities)
            {
                if (entity.Active)
                {
                    Type type = entity.GetType();
                    bool hidden = type == typeof(Celeste.CrystalStaticSpinner) && !entity.Visible;
                    if (type != runType || hidden != runHidden || entity is Celeste.FloatySpaceBlock)
                    {
                        long now = Stopwatch.GetTimestamp();
                        if (runFirst != null)
                            ChargeRun(updateTime, runFirst, runHidden, now - runStart, runCount);
                        runType = type;
                        runHidden = hidden;
                        runFirst = entity;
                        runCount = 0;
                        runStart = Stopwatch.GetTimestamp();
                    }
                    if (!(hidden && HiddenSpinner != null && StaysHidden((Celeste.CrystalStaticSpinner) entity)))
                        entity.Update();
                    runCount++;
                }
            }
            if (runFirst != null)
                ChargeRun(updateTime, runFirst, runHidden, Stopwatch.GetTimestamp() - runStart, runCount);
        }

        static void ChargeRun(Dictionary<string, long[]> table, Entity first, bool hidden, long ticks, int count)
        {
            if (!hidden)
            {
                Charge(table, first, ticks);
                table[KeyOf(first)][1] += count - 1;
                return;
            }
            long[] slot;
            if (!table.TryGetValue("Celeste.CrystalStaticSpinner (hidden)", out slot))
                table["Celeste.CrystalStaticSpinner (hidden)"] = slot = new long[3];
            slot[0] += ticks;
            slot[1] += count;
            if (ticks > slot[2]) slot[2] = ticks;
        }

        static void TimedRender(EntityList self, int excludeTags)
        {
            sampledRenders++;
            foreach (Entity entity in self.entities)
                if (entity.Visible && (entity.tag & excludeTags) == 0)
                {
                    long t0 = Stopwatch.GetTimestamp();
                    entity.Render();
                    Charge(renderTime, entity, Stopwatch.GetTimestamp() - t0);
                }
        }

        static void MaybeReport()
        {
            long now = Stopwatch.GetTimestamp();
            if (lastReport == 0)
                lastReport = now;
            if (now - lastReport < 10 * Stopwatch.Frequency)
                return;
            lastReport = now;
            Report("update", updateTime);
            Report("render", renderTime);
            if (FloatyFast.Calls > 0)
            {
                long f = Stopwatch.Frequency;
                Console.WriteLine("entity-timing: MoveToTarget " + FloatyFast.Calls + " calls, total " + (FloatyFast.TotalTicks * 1000000 / f) +
                    "us; rider queries " + FloatyFast.Queries + " taking " + (FloatyFast.RiderTicks * 1000000 / f) + "us; moves " +
                    FloatyFast.Moves + " taking " + (FloatyFast.MoveTicks * 1000000 / f) + "us");
                FloatyFast.Calls = FloatyFast.TotalTicks = FloatyFast.RiderTicks = FloatyFast.MoveTicks = FloatyFast.Queries = FloatyFast.Moves = 0;
                Console.WriteLine("entity-timing: actor-list fetches " + RiderFast.Fetches + " taking " + (RiderFast.FetchTicks * 1000000 / f) + "us");
                RiderFast.Fetches = RiderFast.FetchTicks = 0;
            }
            if (ImageFast.Borders > 0)
            {
                long f = Stopwatch.Frequency;
                Console.WriteLine("entity-timing: crystal outline " + ImageFast.Borders + " borders, total " + (ImageFast.BorderTicks * 1000000 / f) +
                    "us; " + ImageFast.OutlineImages + " images, lookup " + (ImageFast.LookupTicks * 1000000 / f) + "us, draw " +
                    (ImageFast.DrawTicks * 1000000 / f) + "us");
                ImageFast.Borders = ImageFast.BorderTicks = ImageFast.OutlineImages = ImageFast.LookupTicks = ImageFast.DrawTicks = 0;
            }
        }

        static void Report(string what, Dictionary<string, long[]> table)
        {
            var rows = new List<KeyValuePair<string, long[]>>(table);
            rows.Sort((a, b) => b.Value[0].CompareTo(a.Value[0]));
            long total = 0;
            foreach (var r in rows) total += r.Value[0];
            Console.WriteLine("entity-timing: " + what + " total " + (total * 1000000 / Stopwatch.Frequency) + "us over " + (what == "update" ? sampledUpdates : sampledRenders) + " sampled passes");
            for (int i = 0; i < rows.Count && i < 16; i++)
                Console.WriteLine("entity-timing: " + what + " " + (rows[i].Value[0] * 1000000 / Stopwatch.Frequency) + "us " +
                                  rows[i].Value[1] + " calls, worst " + (rows[i].Value[2] * 1000000 / Stopwatch.Frequency) + "us " + rows[i].Key);
            table.Clear();
            if (what == "update") sampledUpdates = 0; else sampledRenders = 0;
        }

        static void SetLock(ComponentList self, ComponentList.LockModes mode)
        {
            if (FastLocks && self.toAdd._size == 0 && self.toRemove._size == 0)
                self.lockMode = mode;
            else
                self.LockMode = mode;
        }

        public static void ComponentListUpdate(ComponentList self)
        {
            List<Component> list = self.components;
            if (IdleComponents && self.lockMode == ComponentList.LockModes.Open &&
                self.toAdd._size == 0 && self.toRemove._size == 0 &&
                (list._size == 0 || (list._size == 1 && !list._items[0].Active)))
                return;
            SetLock(self, ComponentList.LockModes.Locked);
            int version = list._version;
            for (int i = 0; ; i++)
            {
                if (version != list._version)
                    throw Modified();
                if (i >= list._size)
                    break;
                Component component = list._items[i];
                if (component.Active)
                    component.Update();
            }
            SetLock(self, ComponentList.LockModes.Open);
        }

        public static void ComponentListRender(ComponentList self)
        {
            SetLock(self, ComponentList.LockModes.Error);
            List<Component> list = self.components;
            int version = list._version;
            for (int i = 0; ; i++)
            {
                if (version != list._version)
                    throw Modified();
                if (i >= list._size)
                    break;
                Component component = list._items[i];
                if (component.Visible)
                    component.Render();
            }
            SetLock(self, ComponentList.LockModes.Open);
        }
    }
}
