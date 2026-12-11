// Runtime-only game reflection: no compile-time FNA/Celeste reference.
// Only decorative backdrops are eligible. Gameplay particles are never visited.
using System;
using System.Collections;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;

namespace CelesteVita
{
    public static class DecorativeBudget
    {
        static bool checkedMarker, enabled, broken;
        static int ticks;
        static Type level, starsBG, dreamStars, stardustFG;
        static PropertyInfo engineScene;
        static Func<object> getScene;
        static FieldInfo background, foreground, backdrops, trails, stars, dust;
        static object lastScene;
        static object[] lastBackground, lastForeground;
        static bool reportedScan;

        public static void Tick(Assembly game)
        {
            if (broken) return;
            try
            {
                if (!checkedMarker)
                {
                    checkedMarker = true;
                    enabled = File.Exists("ux0:data/Celeste/decorative-lite.txt");
                    if (enabled)
                    {
                        Resolve(game);
                        Console.WriteLine("decorative-lite: enabled; trails=4 dream-stars=38 stardust=38");
                    }
                }
                if (enabled)
                    CheckScene(getScene());
            }
            catch (Exception e)
            {
                broken = true;
                Console.WriteLine("decorative-lite: failed; " + e);
            }
        }

        static void CheckScene(object scene)
        {
            // Apply new-level settings immediately, including at very low FPS.
            // Within a level, only the small backdrop lists need periodic scans.
            if (!Object.ReferenceEquals(scene, lastScene) || ticks++ % 120 == 0)
                ScanScene(scene);
        }

        static void Resolve(Assembly game)
        {
            level = game.GetType("Celeste.Level", true);
            starsBG = game.GetType("Celeste.StarsBG", true);
            dreamStars = game.GetType("Celeste.DreamStars", true);
            stardustFG = game.GetType("Celeste.StardustFG", true);
            engineScene = game.GetType("Monocle.Engine", true).GetProperty("Scene");
            background = level.GetField("Background");
            foreground = level.GetField("Foreground");
            backdrops = game.GetType("Celeste.BackdropRenderer", true).GetField("Backdrops");
            const BindingFlags flags = BindingFlags.Instance | BindingFlags.NonPublic;
            trails = starsBG.GetField("colors", flags);
            stars = dreamStars.GetField("stars", flags);
            dust = stardustFG.GetField("particles", flags);
            if (engineScene == null || background == null || foreground == null || backdrops == null
                || trails == null || stars == null || dust == null
                || !trails.FieldType.IsArray || !stars.FieldType.IsArray || !dust.FieldType.IsArray)
                throw new MissingMemberException("decorative backdrop layout changed");
            getScene = Expression.Lambda<Func<object>>(
                Expression.Convert(Expression.Property(null, engineScene), typeof(object))).Compile();
        }

        static void ScanScene(object scene)
        {
            if (!Object.ReferenceEquals(scene, lastScene))
            {
                lastScene = scene;
                lastBackground = lastForeground = null;
                reportedScan = false;
            }
            if (scene == null || !level.IsInstanceOfType(scene)) return;
            ScanList(background.GetValue(scene), ref lastBackground);
            ScanList(foreground.GetValue(scene), ref lastForeground);
            // City has no eligible star effects. A completed scan still confirms
            // that the requested policy ran, even when it changes nothing.
            if (!reportedScan && lastBackground != null && lastForeground != null)
            {
                reportedScan = true;
                Console.WriteLine("decorative-lite: checked level backdrops;");
            }
        }

        static void ScanList(object renderer, ref object[] previous)
        {
            IList list = renderer == null ? null : backdrops.GetValue(renderer) as IList;
            if (list == null) { previous = null; return; }
            bool same = previous != null && previous.Length == list.Count;
            if (same)
            {
                for (int i = 0; i < list.Count; i++)
                    if (!Object.ReferenceEquals(previous[i], list[i])) { same = false; break; }
            }
            if (same) return;
            previous = new object[list.Count];
            for (int i = 0; i < list.Count; i++)
            {
                previous[i] = list[i];
                Reduce(list[i]);
            }
        }

        static bool Reduce(object backdrop)
        {
            if (backdrop == null) return false;
            // Exact types keep subclasses/modded effects out of this policy.
            Type type = backdrop.GetType();
            if (type == starsBG) return Resize(backdrop, trails, 8, 4, "StarsBG trails");
            if (type == dreamStars) return Resize(backdrop, stars, 50, 38, "DreamStars particles");
            if (type == stardustFG) return Resize(backdrop, dust, 50, 38, "StardustFG particles");
            return false;
        }

        static bool Resize(object backdrop, FieldInfo field, int originalCount, int count, string label)
        {
            Array original = field.GetValue(backdrop) as Array;
            if (original == null || original.Length != originalCount) return false;
            Array reduced = Array.CreateInstance(field.FieldType.GetElementType(), count);
            // Preserve existing state and evenly sample the fade/population. In
            // particular StarsBG keeps all 100 stars: its renderer hardcodes 100.
            for (int i = 0; i < count; i++)
                reduced.SetValue(original.GetValue(i * originalCount / count), i);
            field.SetValue(backdrop, reduced);
            Console.WriteLine("decorative-lite: applied " + label + " " + originalCount + " -> " + count + ";");
            return true;
        }
    }
}
