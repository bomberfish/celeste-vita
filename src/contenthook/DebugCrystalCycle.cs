// Debug-slot regression for Core's repeated crystal artwork replacement.
// Exercise the original mode setter, then check the children after an update.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;

namespace CelesteVita
{
    public static class DebugCrystalCycle
    {
        const BindingFlags All = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;

        sealed class Before
        {
            public object Crystal;
            public object Filler;
            public bool Rebuild;
        }

        static object level;
        static int started, changed, phase = -1;
        static int checkedPhases, rebuiltChildren;
        static bool pending, complete;
        static string expected;
        static readonly List<Before> before = new List<Before>();

        public static void Tick(Assembly game, object scene)
        {
            if (!ReferenceEquals(level, scene))
            {
                object save = game.GetType("Celeste.SaveData", true).GetField("Instance").GetValue(null);
                if (save == null || !(bool) save.GetType().GetField("DebugMode").GetValue(save) ||
                    (int) save.GetType().GetField("FileSlot").GetValue(save) != 4)
                    throw new InvalidOperationException("Crystal cycle requires debug slot 4");
                object session = scene.GetType().GetField("Session").GetValue(scene);
                object area = session.GetType().GetField("Area").GetValue(session);
                if ((int) area.GetType().GetField("ID").GetValue(area) != 9)
                    throw new InvalidOperationException("Crystal cycle requires Core");
                level = scene;
                started = Environment.TickCount;
                phase = -1;
                checkedPhases = rebuiltChildren = 0;
                pending = complete = false;
                before.Clear();
            }
            if (complete) return;
            int now = Environment.TickCount;
            if (pending && unchecked((uint) (now - changed)) >= 1500)
                CheckChildren();
            int next = (int) (unchecked((uint) (now - started)) / 12000);
            if (next == phase) return;
            if (next >= 4)
            {
                if (checkedPhases != 4 || rebuiltChildren == 0)
                    throw new InvalidOperationException("Crystal cycle did not exercise every rebuild");
                complete = true;
                before.Clear();
                Console.WriteLine("[debug-crystals] core cycle complete; rebuilt=" + rebuiltChildren);
                return;
            }
            if (pending || next != phase + 1)
                throw new InvalidOperationException("Crystal cycle missed a phase");
            phase = next;
            expected = (phase & 1) == 0 ? "Red" : "Blue";
            before.Clear();
            Type crystalType = game.GetType("Celeste.CrystalStaticSpinner", true);
            object tracker = scene.GetType().GetProperty("Tracker").GetValue(scene, null);
            var entities = (IDictionary) tracker.GetType().GetProperty("Entities").GetValue(tracker, null);
            foreach (object crystal in (IEnumerable) entities[crystalType])
            {
                if (!(bool) crystalType.GetField("Visible").GetValue(crystal)) continue;
                before.Add(new Before {
                    Crystal = crystal,
                    Filler = crystalType.GetField("filler", All).GetValue(crystal),
                    Rebuild = crystalType.GetField("color", All).GetValue(crystal).ToString() != expected
                });
            }
            if (before.Count == 0)
                throw new InvalidOperationException("No visible crystals in the Core fixture");
            PropertyInfo mode = scene.GetType().GetProperty("CoreMode");
            mode.SetValue(scene, Enum.Parse(mode.PropertyType, (phase & 1) == 0 ? "Hot" : "Cold"), null);
            changed = now;
            pending = true;
        }

        static void CheckChildren()
        {
            Type marker = typeof(DebugCrystalCycle).Assembly.GetType("CelesteVita.ICrystalFiller", true);
            int rebuilt = 0;
            foreach (Before item in before)
            {
                Type type = item.Crystal.GetType();
                if (type.GetField("color", All).GetValue(item.Crystal).ToString() != expected)
                    throw new InvalidOperationException("Crystal parent did not change colour");
                object filler = type.GetField("filler", All).GetValue(item.Crystal);
                object border = type.GetField("border", All).GetValue(item.Crystal);
                foreach (object child in new[] { filler, border })
                {
                    if (child == null) continue;
                    if ((bool) child.GetType().GetField("Active").GetValue(child) ||
                        !ReferenceEquals(child.GetType().GetProperty("Scene").GetValue(child, null), level))
                        throw new InvalidOperationException("Rebuilt crystal child has incorrect lifecycle state");
                }
                if (filler != null && !marker.IsInstanceOfType(filler))
                    throw new InvalidOperationException("Rebuilt filler lost its rendering identity");
                if (filler != null && System.IO.File.Exists("ux0:data/Celeste/crystal-geometry.txt") &&
                    !(bool) filler.GetType().GetField("GeometryReady").GetValue(filler))
                    throw new InvalidOperationException("Rebuilt filler did not capture its new local shape");
                if (item.Rebuild && item.Filler != null)
                {
                    if (filler == null || ReferenceEquals(filler, item.Filler) ||
                        item.Filler.GetType().GetProperty("Scene").GetValue(item.Filler, null) != null)
                        throw new InvalidOperationException("Old filler survived the colour change");
                    rebuilt++;
                }
            }
            rebuiltChildren += rebuilt;
            checkedPhases++;
            pending = false;
            Console.WriteLine("[debug-crystals] core phase=" + phase + " colour=" + expected +
                " checked=" + before.Count + " rebuilt=" + rebuilt);
        }
    }
}
