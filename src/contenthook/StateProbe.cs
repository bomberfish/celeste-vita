// A window into the game's own state, printed from inside the process.
//
// The port can see everything the driver does and nothing the game thinks. That
// gap cost real time: the title screen showed the mountain but neither the logo
// nor the version text, and from outside there was no way to tell "the scene is
// not drawing its UI" from "the UI is drawn and the driver loses it" -- two very
// different bugs. Draw counts cannot separate them either.
//
// So a background thread prints what Monocle believes is on screen: the current
// scene, the Overworld's current Oui, the screen matrix the HUD is drawn with,
// and how many entities carry the HUD tag. Console output is captured into
// launcher.log, so this needs no plumbing of its own.
//
// Everything is reflection: the port is built without Celeste.exe or FNA.dll,
// which belong to the player. Nothing here may throw into the game, and nothing
// here may change game state -- it only reads.

using System;
using System.Collections;
using System.Reflection;
using System.Threading;

namespace CelesteVita
{
    public static class StateProbe
    {
        static bool started;
        static string lastLine = "";
        static long padSeen;

        /// Idempotent; called from the content hook, which the game reaches
        /// early and often.
        public static void Start()
        {
            if (started)
            {
                return;
            }
            started = true;

            // OPT-IN, because this thread has been caught crashing shutdown.
            //
            // A load test run died with:
            //
            //   suspend-state failure on thread ('CV_STATE_PROBE'),
            //     state ASYNC_SUSPEND_REQUESTED
            //   mono FATAL Cannot read suspend state when target ... is in the
            //     ASYNC_SUSPEND_REQUESTED state
            //
            // Mono's shutdown path suspends every other thread through
            // mono_thread_info_safe_suspend_and_run, which is the PREEMPTIVE
            // mechanism; this port is cooperative-only, so reading a target's
            // suspend state before it has reached a poll point is fatal. Any managed
            // thread can be the target -- the probe is not uniquely at fault -- but
            // it is the one thread here that exists purely to observe, so it should
            // not be adding a thread to that path in an ordinary run.
            //
            // The underlying issue is a runtime one and is recorded in
            // docs/mono-port.md; this only stops a diagnostic from contributing to it.
            //
            // Enable with ux0:data/Celeste/state-probe.txt.
            try
            {
                if (!System.IO.File.Exists("ux0:data/Celeste/state-probe.txt"))
                {
                    Console.WriteLine("[probe] disabled (create "
                                      + "ux0:data/Celeste/state-probe.txt to enable)");
                    return;
                }
            }
            catch (Exception)
            {
                return;
            }
            try
            {
                // Sub-step trace. The step trace in VirtualTextureLoader.Reload showed
                // the process dying inside this method on hardware -- it logs
                // "StateProbe.Start" and nothing after, and the native stub's
                // "managed replacement returned" never appears. This method does four
                // separable things, and managed thread CREATION goes through the port's
                // own thread backend (vita_thread.c) while setting Name goes through
                // mono_native_thread_set_name, which is a different surface entirely.
                // One line each, once, to say which.
                Console.WriteLine("[probe] step: new Thread");
                Thread t = new Thread(Loop);
                Console.WriteLine("[probe] step: IsBackground");
                t.IsBackground = true;
                Console.WriteLine("[probe] step: set Name");
                t.Name = "CV_STATE_PROBE";
                Console.WriteLine("[probe] step: Start");
                t.Start();
                Console.WriteLine("[probe] step: started ok");
                Console.WriteLine("[probe] map-stall dump is "
                                  + (dumpOnMapStall ? "ARMED" : "disarmed")
                                  + " (ux0:data/Celeste/dump-on-map-stall.txt)");
            }
            catch (Exception e)
            {
                Console.WriteLine("[probe] could not start: " + e.Message);
            }
        }

        static void Loop()
        {
            for (;;)
            {
                /* Two seconds, and no faster.
                 *
                 * This loop polled the pad at 20Hz for a while, to catch button
                 * taps that a two-second sample misses. It cost a run: Mono
                 * aborted with "Cannot read suspend state when target ... is in
                 * the ASYNC_SUSPEND_REQUESTED state" during a load, i.e. a
                 * managed thread waking 20 times a second and calling into
                 * reflection is enough to lose a race in this runtime's thread
                 * suspend machinery. A diagnostic that changes what it measures
                 * is worse than a coarse one; the latch below is the compromise
                 * -- a press held for more than one sample still shows up. */
                Thread.Sleep(2000);
                Heartbeat();
                ReportProgress(MapCount(), CurrentStages());

                string line;
                try
                {
                    line = Describe();
                }
                catch (Exception e)
                {
                    line = "probe failed: " + e.GetType().Name + ": " + e.Message;
                }

                // Only when it changes: this runs forever, and a steady state
                // repeated every two seconds would bury everything else.
                if (line != lastLine)
                {
                    lastLine = line;
                    Console.WriteLine("[probe] " + line);
                }
            }
        }

        static Type tEngine, tOverworld, tScene;
        static bool resolved;

        static void Resolve()
        {
            if (resolved)
            {
                return;
            }
            resolved = true;
            foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
            {
                if (tEngine == null)
                {
                    tEngine = a.GetType("Monocle.Engine");
                }
                if (tOverworld == null)
                {
                    tOverworld = a.GetType("Celeste.Overworld");
                }
                if (tScene == null)
                {
                    tScene = a.GetType("Monocle.Scene");
                }
            }
        }

        /// " maps=k/n" once AreaData.Load has begun, otherwise "".
        static string MapProgress()
        {
            try
            {
                Type tAreaData = null;
                foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
                {
                    tAreaData = a.GetType("Celeste.AreaData");
                    if (tAreaData != null)
                    {
                        break;
                    }
                }
                if (tAreaData == null)
                {
                    return "";
                }
                FieldInfo fAreas = tAreaData.GetField("Areas",
                    BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
                IList areas = fAreas == null ? null : fAreas.GetValue(null) as IList;
                if (areas == null)
                {
                    return "";
                }

                int withMap = 0;
                for (int i = 0; i < areas.Count; i++)
                {
                    object area = areas[i];
                    if (area == null)
                    {
                        continue;
                    }
                    // Mode[0].MapData is what AreaData.Load fills in.
                    object modes = Get(area.GetType(), area, "Mode");
                    IList modeList = modes as IList;
                    if (modeList == null || modeList.Count == 0 || modeList[0] == null)
                    {
                        continue;
                    }
                    if (Get(modeList[0].GetType(), modeList[0], "MapData") != null)
                    {
                        withMap += 1;
                    }
                }
                return " maps=" + withMap + "/" + areas.Count;
            }
            catch (Exception)
            {
                return "";
            }
        }

        [System.Runtime.InteropServices.DllImport("celestevita",
            EntryPoint = "vita_thread_force_fault")]
        static extern void vita_thread_force_fault();

        [System.Runtime.InteropServices.DllImport("celestevita",
            EntryPoint = "vita_thread_managed_heartbeat")]
        static extern void vita_thread_managed_heartbeat();

        [System.Runtime.InteropServices.DllImport("celestevita",
            EntryPoint = "vita_thread_managed_progress")]
        static extern void vita_thread_managed_progress(uint value);

        /// Reduce loading progress to a number the native watchdog can watch.
        ///
        /// The managed-side stall check this replaces never counted, for reasons not
        /// worth more time; the native watchdog is proven to work. So the split is:
        /// managed code reads the game state, native code decides when it has
        /// stopped.
        static void ReportProgress(int maps, string stages)
        {
            try
            {
                uint v = (uint) (maps + 1) * 8u;
                if (stages != null)
                {
                    if (stages.IndexOf('a') >= 0) v += 1;
                    if (stages.IndexOf('d') >= 0) v += 2;
                    if (stages.IndexOf('L') >= 0) v += 4;
                }
                vita_thread_managed_progress(v);
            }
            catch (Exception)
            {
                // Reported once by the heartbeat's own failure path; ignore here.
            }
        }

        /// Areas with a MapData, or -1 when AreaData.Load has not begun.
        static int MapCount()
        {
            try
            {
                Type tAreaData = null;
                foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
                {
                    tAreaData = a.GetType("Celeste.AreaData");
                    if (tAreaData != null) { break; }
                }
                if (tAreaData == null) { return -1; }
                FieldInfo fAreas = tAreaData.GetField("Areas",
                    BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static);
                IList areas = fAreas == null ? null : fAreas.GetValue(null) as IList;
                if (areas == null) { return -1; }
                int n = 0;
                for (int i = 0; i < areas.Count; i++)
                {
                    object area = areas[i];
                    if (area == null) { continue; }
                    IList modes = Get(area.GetType(), area, "Mode") as IList;
                    if (modes == null || modes.Count == 0 || modes[0] == null) { continue; }
                    if (Get(modes[0].GetType(), modes[0], "MapData") != null) { n += 1; }
                }
                return n;
            }
            catch (Exception)
            {
                return -1;
            }
        }

        static bool heartbeatUnavailable;

        /// Tell the native watchdog that managed code is still running.
        ///
        /// This probe cannot report its own stall: the failure freezes every managed
        /// thread at once, this one included. A counter read from a native thread
        /// can, because native threads keep running through a stop-the-world.
        static void Heartbeat()
        {
            if (heartbeatUnavailable)
            {
                return;
            }
            try
            {
                vita_thread_managed_heartbeat();
            }
            catch (Exception)
            {
                heartbeatUnavailable = true;
            }
        }

        // Map-load stall detection, opt-in via ux0:data/Celeste/dump-on-map-stall.txt.
        //
        // AreaData.Load stops advancing at the same area every run (maps=3/11,
        // area_3) with a completely static heap -- so the loader is blocked, not
        // grinding. The launcher's watchdog cannot catch it: it fires on "nothing
        // logged for 25s", and during the stall this probe and the game are both
        // still logging while only the loader is wedged. This probe is the thing
        // that knows progress stopped, so it asks for the dump itself.
        //
        // Marker-gated and off by default, because it deliberately kills a process
        // that from the outside looks alive.
        static string lastMaps = null;
        static int mapsUnchangedTicks;
        static bool dumpOnMapStall = System.IO.File.Exists("ux0:data/Celeste/dump-on-map-stall.txt");

        /// GameLoader's own stage flags, e.g. " load=a.d.-" .
        ///
        /// These exist from the moment the loader scene does, which is why the stall
        /// check watches them as well as the map counter: the map counter only comes
        /// into being once AreaData.Load has built Areas, and several observed stalls
        /// happen before that. audioLoaded / dialogLoaded / loaded are private, so
        /// this reads them by reflection like everything else here.
        /// Stage flags for whatever scene is current, or "" -- safe from any thread.
        static string CurrentStages()
        {
            try
            {
                Resolve();
                if (tEngine == null) { return ""; }
                return LoadStages(Get(tEngine, null, "Scene"));
            }
            catch (Exception)
            {
                return "";
            }
        }

        static string LoadStages(object scene)
        {
            try
            {
                if (scene == null || scene.GetType().Name != "GameLoader")
                {
                    return "";
                }
                string f = "";
                f += Flag(scene, "audioLoaded") ? "a" : "-";
                f += Flag(scene, "dialogLoaded") ? "d" : "-";
                f += Flag(scene, "loaded") ? "L" : "-";
                return " load=" + f;
            }
            catch (Exception)
            {
                return "";
            }
        }

        static bool Flag(object o, string name)
        {
            FieldInfo fi = o.GetType().GetField(name,
                BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance);
            object v = fi == null ? null : fi.GetValue(o);
            return v is bool && (bool) v;
        }

        static void CheckMapStall(string maps)
        {
            if (!dumpOnMapStall || maps == null || maps.Length == 0)
            {
                return;
            }
            if (maps != lastMaps)
            {
                lastMaps = maps;
                mapsUnchangedTicks = 0;
                return;
            }
            mapsUnchangedTicks += 1;
            // Say it is counting. Without this there is no way to tell "the marker
            // was never seen" from "the check is not being reached", and the first
            // attempt at this instrument failed silently for one of those two
            // reasons.
            if (mapsUnchangedTicks % 15 == 0)
            {
                Console.WriteLine("[probe] " + maps + " unchanged for "
                                  + (mapsUnchangedTicks * 2) + "s");
            }
            // 2s per tick; 45 ticks is 90 seconds of no new map. Generous, because
            // one slow map is not a stall and a false dump destroys a good run.
            if (mapsUnchangedTicks == 45)
            {
                Console.WriteLine("[probe] " + maps + " has not advanced for 90s -- "
                                  + "faulting on purpose to capture a coredump");
                try
                {
                    vita_thread_force_fault();
                }
                catch (Exception e)
                {
                    Console.WriteLine("[probe] could not force a fault: " + e.Message);
                }
            }
        }

        static string Describe()
        {
            Resolve();
            if (tEngine == null)
            {
                return "Monocle.Engine not loaded yet";
            }

            object scene = Get(tEngine, null, "Scene");
            if (scene == null)
            {
                // Still report map-load progress. AreaData.Areas is a static and
                // exists well before any scene does, and "no scene" is exactly the
                // state the loader sits in -- so returning early here is what made
                // the progress counter silent when it was needed. The whole point
                // of the counter is to distinguish a crawl from a stop during
                // loading, which is precisely when there is no scene.
                {
                    string mp = MapProgress();
                    // No scene yet: nothing loader-specific to watch, so do not
                    // let the stall timer run on an empty signal.
                    CheckMapStall(mp);
                    return "no scene" + mp;
                }
            }

            string text = scene.GetType().Name;

            // How far AreaData.Load() has got.
            //
            // Its last act is to construct a MapData per area (AreaData.cs:767),
            // and that is where the loader spends its time -- BinaryPacker plus
            // RunLengthEncoding, char-by-char into a StringBuilder, per tile of
            // every map. On hardware "LEVELS LOAD" has never appeared, and there
            // was no way to tell a crawl from a stop. Counting how many areas have
            // a MapData answers that directly: a number that keeps rising is slow,
            // a number that stops is stuck, and the difference decides whether the
            // fix is performance work or a deadlock hunt.
            {
                string mp = MapProgress();
                string stages = LoadStages(scene);
                // Composite: either the stage flags or the map count advancing is
                // progress. Watching only the latter missed every stall that
                // happened before AreaData.Load began.
                CheckMapStall(stages + mp);
                text += mp + stages;
            }

            // The HUD is drawn at 1920x1080 and scaled by this; a zero or absent
            // scale would explain an invisible HUD with healthy draw counts.
            object m = Get(tEngine, null, "ScreenMatrix");
            if (m != null)
            {
                text += " screen=" + Scale(m) + " view=" + Get(tEngine, null, "ViewWidth")
                        + "x" + Get(tEngine, null, "ViewHeight");
            }

            text += " pad=" + PadState();
            text += SaveState();
            text += ContentRootState();

            /* Whether a save has ever been attempted, and how it went. Saves/
             * being empty after a session means one of two very different
             * things -- the game never asked, or the write failed -- and
             * UserIO answers that directly: Saving is true while a save is in
             * flight, SavingResult is the outcome of the last one. */
            if (cachedUserIO != null)
            {
                object saving = Get(cachedUserIO, null, "Saving");
                object result = Get(cachedUserIO, null, "SavingResult");
                string now = "saving=" + saving + " result=" + result;
                if (now != lastSaving)
                {
                    lastSaving = now;
                    text += " " + now;
                }
            }

            text += LevelState(scene);

            if (tOverworld != null && tOverworld.IsInstanceOfType(scene))
            {
                object current = Get(tOverworld, scene, "Current");
                object next = Get(tOverworld, scene, "Next");
                text += " current=" + (current == null ? "<null>" : current.GetType().Name);
                if (next != null)
                {
                    text += " next=" + next.GetType().Name;
                }
                if (current != null)
                {
                    text += " visible=" + Get(current.GetType(), current, "Visible");

                    // What the title screen thinks it is painting. Its Render
                    // starts with an opaque black rectangle over the whole
                    // 1920x1080 area when fade is 1, and draws the logo at
                    // alpha; if those are 1 and the mountain is still visible,
                    // the draws are being lost below the game.
                    foreach (string f in new string[] { "alpha", "fade", "textY" })
                    {
                        object v = Get(current.GetType(), current, f);
                        if (v != null)
                        {
                            text += " " + f + "=" + v;
                        }
                    }
                }
                object uis = Get(tOverworld, scene, "UIs");
                text += " uis=" + Count(uis);
            }

            return text;
        }

        static string contentInfo;

        /// Where FNA decided the game's files are, and whether that is right.
        ///
        /// This is the single most valuable line in the log on hardware, because
        /// getting it wrong is silent until the first asset load and the failure
        /// then names a path nobody wrote: FNA builds TitleLocation.Path in
        /// SDL2_FNAPlatform.GetBaseDirectory, which uses
        /// AppDomain.CurrentDomain.BaseDirectory on the platforms it knows carry
        /// a CLR and SDL_GetBasePath everywhere else. This port is in the second
        /// group -- SDL reports the platform as "VITA" -- and its SDL_GetBasePath
        /// is overridden to the player's data directory, because BaseDirectory
        /// has to stay pointed at the runtime for mscorlib to load at all.
        ///
        /// A device run before that override existed looked for
        /// "app0:/Content/Monocle/MonocleDefault.xnb" and died on Celeste's first
        /// asset; the two values differ by exactly that override, so printing
        /// both says which one is in force rather than leaving it to be inferred
        /// from a stack trace. Reported once, since neither can change.
        static string ContentRootState()
        {
            if (contentInfo != null)
            {
                return contentInfo;
            }
            contentInfo = "";
            try
            {
                string title = null;
                foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
                {
                    Type t = a.GetType("Microsoft.Xna.Framework.TitleLocation");
                    if (t != null)
                    {
                        object v = Get(t, null, "Path");
                        title = v == null ? "<null>" : v.ToString();
                        break;
                    }
                }
                contentInfo = " title='" + (title ?? "<no TitleLocation>") + "'"
                            + " base='" + AppDomain.CurrentDomain.BaseDirectory + "'"
                            + " cwd='" + Environment.CurrentDirectory + "'";

                // Does an asset actually resolve from there? The answer is the
                // whole point, and it is one file check.
                if (title != null && title != "<null>")
                {
                    string probe = title;
                    if (!probe.EndsWith("/"))
                    {
                        probe += "/";
                    }
                    probe += "Content/Monocle/MonocleDefault.xnb";
                    contentInfo += System.IO.File.Exists(probe)
                        ? " (asset resolves)" : " (ASSET MISSING)";
                }
            }
            catch (Exception e)
            {
                contentInfo = " content=<probe failed: " + e.GetType().Name + ">";
            }
            contentInfo += ShellExecuteState();
            return contentInfo;
        }

        /// Whether Process.Start survives on this platform.
        ///
        /// Celeste calls it from Monocle.ErrorLog.Open, immediately after writing
        /// its crash report, from the outermost managed frame -- so if it throws,
        /// the second exception replaces the first and the runtime aborts with
        /// "FATAL * Assertion: should not be reached at exception.c:1299" instead
        /// of leaving the player the report that was just written. A console has
        /// no shell to hand a file to, so the port's Mono answers the request with
        /// success and a log line (patches/mono/0018).
        ///
        /// That path is only reached when the game has already crashed, which is
        /// the worst possible time to find out it is broken. So exercise it here,
        /// once, on a file that certainly exists, where a throw is caught and
        /// merely reported.
        static string ShellExecuteState()
        {
            try
            {
                Type proc = null;
                foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
                {
                    proc = a.GetType("System.Diagnostics.Process");
                    if (proc != null)
                    {
                        break;
                    }
                }
                if (proc == null)
                {
                    return " shellexec=<no Process type>";
                }
                MethodInfo start = proc.GetMethod("Start", new Type[] { typeof(string) });
                if (start == null)
                {
                    return " shellexec=<no Start(string)>";
                }
                start.Invoke(null, new object[] { "ux0:data/Celeste/launcher.log" });
                return " shellexec=ok";
            }
            catch (Exception e)
            {
                // Unwrap the reflection wrapper so the real failure is named.
                Exception inner = e is TargetInvocationException && e.InnerException != null
                    ? e.InnerException : e;
                return " shellexec=THROWS(" + inner.GetType().Name + ": "
                       + inner.Message + ")";
            }
        }

        /// What the game thinks is happening inside a level.
        ///
        /// Added to answer "did the character die?", which nothing else here can.
        /// The scene name stays "Level" across a death -- Celeste reloads the same
        /// scene -- and the save file only gains a death at a checkpoint, so a
        /// death mid-run is invisible from outside the process. Session.Deaths is
        /// the counter the game itself keeps, and the room name says where the
        /// character actually got to, which is what tells a scripted-input file
        /// that walks off a bridge from one that walks into a wall.
        static string LevelState(object scene)
        {
            try
            {
                Type tLevel = null;
                foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
                {
                    tLevel = a.GetType("Celeste.Level");
                    if (tLevel != null)
                    {
                        break;
                    }
                }
                if (tLevel == null || !tLevel.IsInstanceOfType(scene))
                {
                    return "";
                }
                object session = Get(tLevel, scene, "Session");
                if (session == null)
                {
                    return " session=<null>";
                }
                object deaths = Get(session.GetType(), session, "Deaths");
                object room = Get(session.GetType(), session, "Level");
                object time = Get(session.GetType(), session, "Time");
                string outp = " room='" + (room == null ? "?" : room.ToString()) + "'"
                            + " deaths=" + (deaths == null ? "?" : deaths.ToString());
                // Wall-clock in the level, so a stalled run is distinguishable
                // from a slow one.
                if (time != null)
                {
                    outp += " t=" + ((long) Convert.ToInt64(time) / 10000000L) + "s";
                }
                // The room's extent, so a scripted run can be aimed instead of
                // guessed. Two hand-written input scripts failed against geometry
                // inferred from screenshots; knowing where the room ends turns
                // "the character stopped" into "the character stopped 190px short
                // of the right edge", which is a different and answerable problem.
                object bounds = Get(tLevel, scene, "Bounds");
                if (bounds != null)
                {
                    outp += " bounds=" + Rect(bounds);
                }
                outp += PlayerState(scene);
                return outp;
            }
            catch (Exception e)
            {
                return " level=<probe failed: " + e.GetType().Name + ">";
            }
        }

        /// Where the character is and whether it is moving.
        ///
        /// Scripted input can be verified as far as "the button reached MInput",
        /// and that is not the same as "the character went anywhere". A death
        /// script was written twice against level geometry inferred from
        /// screenshots and failed both times -- the character was walking into a
        /// one-tile step it cannot walk up, which no amount of staring at a
        /// picture establishes. Position says where it got to; Speed separates
        /// "input is not arriving" from "input arrives and it is blocked", which
        /// are the two failures that look identical from outside.
        static string PlayerState(object scene)
        {
            try
            {
                object player = null;
                object entities = Get(scene.GetType(), scene, "Entities");
                IEnumerable e = entities as IEnumerable;
                if (e != null)
                {
                    foreach (object ent in e)
                    {
                        if (ent != null && ent.GetType().FullName == "Celeste.Player")
                        {
                            player = ent;
                            break;
                        }
                    }
                }
                if (player == null)
                {
                    return " player=<none>";
                }
                object pos = Get(player.GetType(), player, "Position");
                object spd = Get(player.GetType(), player, "Speed");
                return " pos=" + Vec(pos) + " spd=" + Vec(spd);
            }
            catch (Exception ex)
            {
                return " player=<probe failed: " + ex.GetType().Name + ">";
            }
        }

        /// An XNA Rectangle as x,y+WxH.
        static string Rect(object r)
        {
            try
            {
                return Convert.ToInt32(Get(r.GetType(), r, "X")) + ","
                     + Convert.ToInt32(Get(r.GetType(), r, "Y")) + "+"
                     + Convert.ToInt32(Get(r.GetType(), r, "Width")) + "x"
                     + Convert.ToInt32(Get(r.GetType(), r, "Height"));
            }
            catch (Exception)
            {
                return "?";
            }
        }

        /// An XNA Vector2, rounded — sub-pixel noise would make every sample differ
        /// and the probe only prints on change.
        static string Vec(object v)
        {
            if (v == null)
            {
                return "?";
            }
            object x = Get(v.GetType(), v, "X");
            object y = Get(v.GetType(), v, "Y");
            try
            {
                return ((int) Math.Round(Convert.ToDouble(x))) + ","
                     + ((int) Math.Round(Convert.ToDouble(y)));
            }
            catch (Exception)
            {
                return "?";
            }
        }

        static string savedInfo;
        static Type cachedUserIO;
        static string lastSaving = "";

        /// Where the game thinks its saves go, and whether that place exists.
        ///
        /// Nothing had been written to Saves/ after several runs that started a
        /// new file, while the port's own sceIo writes worked -- so the question
        /// is what Celeste computed for its save directory. It does not use the
        /// content directory: UserIO.GetSavePath sends every non-desktop platform
        /// through SDL_GetPrefPath, which this port has already had to override
        /// once for SDL_GetBasePath. Reported once, since it cannot change.
        static string SaveState()
        {
            if (savedInfo != null)
            {
                return savedInfo;
            }
            savedInfo = "";
            try
            {
                Type userIO = null;
                foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
                {
                    userIO = a.GetType("Celeste.UserIO");
                    if (userIO != null)
                    {
                        break;
                    }
                }
                if (userIO == null)
                {
                    return savedInfo;
                }
                cachedUserIO = userIO;
                object path = Get(userIO, null, "SavePath");
                if (path == null)
                {
                    savedInfo = " save=<null>";
                    return savedInfo;
                }
                string p = path.ToString();
                bool exists;
                try
                {
                    exists = System.IO.Directory.Exists(p);
                }
                catch (Exception)
                {
                    exists = false;
                }
                savedInfo = " save='" + p + "'" + (exists ? " (exists)" : " (MISSING)");
            }
            catch (Exception e)
            {
                savedInfo = " save=<probe failed: " + e.GetType().Name + ">";
            }
            return savedInfo;
        }

        /// Whether the game sees a gamepad, and which buttons it thinks are held.
        ///
        /// Every prompt in Celeste is a gamepad button, so "the port draws the
        /// title screen but nothing happens when you press cross" has two very
        /// different causes -- no pad, or a pad whose buttons never arrive -- and
        /// this line separates them.
        static string PadState()
        {
            Type mInput = null;
            foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
            {
                mInput = a.GetType("Monocle.MInput");
                if (mInput != null)
                {
                    break;
                }
            }
            if (mInput == null)
            {
                return "<no MInput>";
            }

            object pads = Get(mInput, null, "GamePads");
            Array padArray = pads as Array;
            if (padArray == null || padArray.Length == 0)
            {
                return "<none>";
            }

            object pad = padArray.GetValue(0);
            object attached = Get(pad.GetType(), pad, "Attached");
            object state = Get(pad.GetType(), pad, "CurrentState");
            string buttons = "?";
            if (state != null)
            {
                object b = Get(state.GetType(), state, "Buttons");
                if (b != null)
                {
                    // GamePadButtons keeps the pressed set in one private field.
                    foreach (FieldInfo f in b.GetType().GetFields(
                        BindingFlags.Instance | BindingFlags.NonPublic))
                    {
                        buttons = f.GetValue(b).ToString();
                        break;
                    }
                }
            }
            long mask;
            if (long.TryParse(buttons, out mask))
            {
                padSeen |= mask;
            }
            return (attached != null && (bool) attached ? "attached" : "detached")
                   + "/" + buttons + " seen=" + padSeen;
        }

        /// Property or field, static when instance is null, public or not.
        static object Get(Type type, object instance, string name)
        {
            BindingFlags flags = BindingFlags.Public | BindingFlags.NonPublic |
                                 (instance == null ? BindingFlags.Static : BindingFlags.Instance);
            PropertyInfo p = type.GetProperty(name, flags);
            if (p != null)
            {
                return p.GetValue(instance, null);
            }
            FieldInfo f = type.GetField(name, flags);
            if (f != null)
            {
                return f.GetValue(instance);
            }
            return null;
        }

        /// The X scale out of an XNA Matrix, which is a struct of named floats.
        static string Scale(object matrix)
        {
            object m11 = Get(matrix.GetType(), matrix, "M11");
            object m22 = Get(matrix.GetType(), matrix, "M22");
            return (m11 == null ? "?" : m11.ToString()) + "," +
                   (m22 == null ? "?" : m22.ToString());
        }

        static string Count(object enumerable)
        {
            if (enumerable == null)
            {
                return "<null>";
            }
            ICollection c = enumerable as ICollection;
            if (c != null)
            {
                return c.Count.ToString();
            }
            int n = 0;
            IEnumerable e = enumerable as IEnumerable;
            if (e == null)
            {
                return "?";
            }
            foreach (object ignored in e)
            {
                n += 1;
            }
            return n.ToString();
        }
    }
}
