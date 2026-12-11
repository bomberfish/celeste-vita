// Opt-in worst-case render fixture: create the crystals' normal graphics as
// though the camera had visited the room. Never runs in an ordinary save slot.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;

namespace CelesteVita
{
    public static class DebugCrystalExpand
    {
        static object previousScene;
        static readonly List<object> crystals = new List<object>();
        static MethodInfo instantiate;
        static int index;
        static bool settling;

        public static bool Prepare(Assembly game, object scene)
        {
            if (!ReferenceEquals(scene, previousScene))
            {
                object save = game.GetType("Celeste.SaveData", true).GetField("Instance").GetValue(null);
                if (save == null || !(bool) save.GetType().GetField("DebugMode").GetValue(save) ||
                    (int) save.GetType().GetField("FileSlot").GetValue(save) != 4)
                    throw new InvalidOperationException("Crystal fixture requires debug slot 4");
                Type crystal = game.GetType("Celeste.CrystalStaticSpinner", true);
                object tracker = scene.GetType().GetProperty("Tracker").GetValue(scene, null);
                var entities = (IDictionary) tracker.GetType().GetProperty("Entities").GetValue(tracker, null);
                crystals.Clear();
                foreach (object item in (IEnumerable) entities[crystal]) crystals.Add(item);
                instantiate = crystal.GetMethod("ForceInstantiate");
                index = 0;
                settling = false;
                previousScene = scene;
                Console.WriteLine("[debug-crystals] preparing " + crystals.Count + " crystal graphics");
            }
            int end = Math.Min(crystals.Count, index + 80);
            while (index < end) instantiate.Invoke(crystals[index++], null);
            if (index != crystals.Count) return false;
            // Let the last batch join the scene and run its normal visibility
            // update before inspecting the accumulated graphics.
            if (!settling)
            {
                settling = true;
                return false;
            }
            int visible = 0, children = 0, active = 0, outside = 0;
            const BindingFlags flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
            Type fillerHook = typeof(DebugCrystalExpand).Assembly.GetType("CelesteVita.CrystalFillers");
            MethodInfo culled = fillerHook == null ? null : fillerHook.GetMethod("Outside");
            foreach (object crystal in crystals)
            {
                Type type = crystal.GetType();
                if ((bool) type.GetField("Visible").GetValue(crystal)) visible++;
                object filler = type.GetField("filler", flags).GetValue(crystal);
                if (filler == null) continue;
                children++;
                if ((bool) filler.GetType().GetField("Active").GetValue(filler)) active++;
                if (culled != null && (bool) culled.Invoke(null, new[] { filler })) outside++;
            }
            Console.WriteLine("[debug-crystals] visible=" + visible + " fillers=" + children +
                " active-fillers=" + active + " culled-fillers=" + outside);
            Console.WriteLine("[debug-crystals] populated " + crystals.Count + " crystal graphics");
            return true;
        }
    }
}
