// Opt-in checkpoint loading for repeatable hardware measurements. Runs on the
// existing main-thread callback and uses Celeste's separate debug save slot.

using System;
using System.Collections;
using System.Globalization;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Xml.Serialization;

namespace CelesteVita
{
    public static class DebugScene
    {
        const string RequestPath = "ux0:data/Celeste/debug-scene.txt";
        const BindingFlags Static = BindingFlags.Static | BindingFlags.Public |
                                    BindingFlags.NonPublic;
        const BindingFlags Instance = BindingFlags.Instance | BindingFlags.Public |
                                      BindingFlags.NonPublic;

        static bool checkedRequest;
        static bool disabled;
        static bool loading;
        static bool ready;
        static int lastPoll;
        static bool polled;
        static int renderedFrames;
        static float observedFps;
        static Request request;
        static object session;
        static PropertyInfo engineScene;
        static string lastState;
        static bool motionReplay;
        static Request[] route;
        static int routeIndex;
        static DateTime readySince;
        static XmlSerializer sessionSerializer;
        static string lifecycleTest;
        static bool fallTest;
        static Action<Assembly, object> traceTick;
        static Action<Assembly, object> dialogueTick;
        static string lastSceneType;
        static bool completeTriggered;

        [DllImport("__Internal", CallingConvention = CallingConvention.Cdecl)]
        static extern int vita_lifecycle_open_livearea();

        internal sealed class Request
        {
            internal int Area;
            internal int Mode;
            internal string Checkpoint;
            internal string Room;
            internal string Text;

            internal static Request Parse(string text)
            {
                string[] fields = text.Trim().Split('|');
                int area, mode;
                if (fields.Length != 4 || !int.TryParse(fields[0], out area) ||
                    !int.TryParse(fields[1], out mode) || area < 0 ||
                    mode < 0 || mode > 2)
                {
                    throw new ArgumentException("Expected area|mode|checkpoint|room");
                }
                for (int i = 2; i < fields.Length; i++)
                {
                    foreach (char c in fields[i])
                    {
                        if (!char.IsLetterOrDigit(c) && c != '-' && c != '_')
                            throw new ArgumentException("Invalid checkpoint or room name");
                    }
                }
                return new Request {
                    Area = area,
                    Mode = mode,
                    Checkpoint = fields[2].Length == 0 ? null : fields[2],
                    Room = fields[3].Length == 0 ? null : fields[3],
                    Text = area + "|" + mode + "|" + fields[2] + "|" + fields[3]
                };
            }
        }

        public static void Tick(Assembly game)
        {
            if (disabled)
                return;

            try
            {
                if (!checkedRequest)
                {
                    checkedRequest = true;
                    if (!File.Exists(RequestPath))
                    {
                        disabled = true;
                        return;
                    }
                    request = Request.Parse(File.ReadAllText(RequestPath));
                    const string lifecyclePath = "ux0:data/Celeste/debug-lifecycle.txt";
                    if (File.Exists(lifecyclePath))
                    {
                        lifecycleTest = File.ReadAllText(lifecyclePath).Trim();
                        if (lifecycleTest != "livearea" && lifecycleTest != "exit")
                            throw new ArgumentException("Unknown lifecycle test");
                    }
                    const string routePath = "ux0:data/Celeste/debug-route.txt";
                    if (File.Exists(routePath))
                    {
                        string[] lines = File.ReadAllLines(routePath);
                        route = new Request[lines.Length];
                        for (int i = 0; i < lines.Length; i++)
                            route[i] = Request.Parse(lines[i]);
                        Console.WriteLine("[debug-route] enabled; " + route.Length + " additional loads");
                    }
                    if (File.Exists("ux0:data/Celeste/debug-seeker-trace.txt"))
                        traceTick = (Action<Assembly, object>) Delegate.CreateDelegate(
                            typeof(Action<Assembly, object>), typeof(DebugScene).Assembly
                                .GetType("CelesteVita.DebugSeekerTrace", true).GetMethod("Tick"));
                    motionReplay = File.Exists("ux0:data/Celeste/autoinput-from-level.txt");
                    if (File.Exists("ux0:data/Celeste/debug-dialogue.txt"))
                        dialogueTick = DebugDialogue.Tick;
                    fallTest = File.Exists("ux0:data/Celeste/debug-reflection-fall.txt");
                    engineScene = game.GetType("Monocle.Engine", true)
                        .GetProperty("Scene", Static);
                    Console.WriteLine("[debug-scene] requested " + request.Text);
                }

                // Use elapsed time so very slow rooms still report movement.
                // Unsigned subtraction also handles TickCount wrapping.
                if (ready && traceTick != null)
                {
                    traceTick(game, engineScene.GetValue(null, null));
                    return;
                }
                if (ready && dialogueTick != null)
                    dialogueTick(game, engineScene.GetValue(null, null));
                int now = Environment.TickCount;
                renderedFrames++;
                if (polled && unchecked((uint) (now - lastPoll)) < 1000)
                    return;
                if (polled)
                    observedFps = renderedFrames * 1000f / unchecked((uint) (now - lastPoll));
                renderedFrames = 0;
                lastPoll = now;
                polled = true;

                object scene = engineScene.GetValue(null, null);
                if (scene == null)
                    return;
                // Every scene change, so a run that stops partway through a
                // transition (level exit, chapter-complete screen) says where.
                string sceneType = scene.GetType().FullName;
                if (sceneType != lastSceneType)
                {
                    Console.WriteLine("[debug-scene] scene " + (lastSceneType ?? "-") + " -> " + sceneType +
                                      " (" + observedFps.ToString("0.0") + " fps)");
                    lastSceneType = sceneType;
                }
                else if (completeTriggered)
                    Console.WriteLine("[debug-scene] in " + sceneType + " (" + observedFps.ToString("0.0") + " fps)");
                if (!loading)
                {
                    // The overworld exists only after maps, audio and save data load.
                    if (scene.GetType().FullName == "Celeste.Overworld")
                        Load(game);
                    return;
                }
                if (scene.GetType().FullName != "Celeste.Level" ||
                    !ReferenceEquals(Read(scene, "Session"), session))
                    return;
                if (!ready && Read(scene, "Wipe") != null)
                    return;
                if (!ready && File.Exists("ux0:data/Celeste/debug-crystals-expanded.txt") &&
                    !DebugCrystalExpand.Prepare(game, scene))
                    return;

                string state = "room=" + Read(session, "Level") +
                    " deaths=" + Read(session, "Deaths") +
                    " music=" + game.GetType("Celeste.Audio", true)
                        .GetField("CurrentMusic", Static).GetValue(null);
                state += DescribeTiming(game);
                if (motionReplay)
                    state += DescribeMotion(game, scene);
                if (!ready)
                {
                    if (File.Exists("ux0:data/Celeste/debug-pathfinder.txt"))
                        typeof(DebugScene).Assembly.GetType("CelesteVita.PathfinderGrid", true)
                            .GetMethod("Benchmark").Invoke(null, new[] { scene });
                    ready = true;
                    readySince = DateTime.UtcNow;
                    Console.WriteLine("[debug-scene] ready " + request.Text);
                    DescribeClutter(scene);
                }
                if (state != lastState)
                {
                    lastState = state;
                    Console.WriteLine("[debug-scene] state " + state);
                }
                if (File.Exists("ux0:data/Celeste/debug-crystal-cycle.txt"))
                    DebugCrystalCycle.Tick(game, scene);
                if (lifecycleTest != null && (DateTime.UtcNow - readySince).TotalSeconds >= 15)
                    TestLifecycle(game);
                if (fallTest && (DateTime.UtcNow - readySince).TotalSeconds >= 8)
                    TestReflectionFall(game, scene);
                // debug-complete.txt: finish the chapter the way the game does
                // (Level.CompleteArea: wipe, LevelExit, then the complete screen).
                if (!completeTriggered && File.Exists("ux0:data/Celeste/debug-complete.txt") &&
                    (DateTime.UtcNow - readySince).TotalSeconds >= 8)
                {
                    completeTriggered = true;
                    Console.WriteLine("[debug-complete] Level.CompleteArea()");
                    scene.GetType().GetMethod("CompleteArea", Instance)
                        .Invoke(scene, new object[] { false, false, false });
                }
                if (route != null && (DateTime.UtcNow - readySince).TotalSeconds >= 20)
                {
                    // Exercise real chapter unload/load paths, including GPU
                    // target recreation. The route never selects normal saves.
                    if (routeIndex == route.Length)
                    {
                        route = null;
                        Console.WriteLine("[debug-route] complete");
                        return;
                    }
                    request = route[routeIndex++];
                    ready = false;
                    lastState = null;
                    Console.WriteLine("[debug-scene] requested " + request.Text);
                    Load(game);
                }
            }
            catch (Exception error)
            {
                disabled = true;
                Exception cause = error.InnerException ?? error;
                Console.WriteLine("[debug-scene] failed: " + cause.Message);
            }
        }

        static void TestLifecycle(Assembly game)
        {
            // A stale diagnostic marker must never exit a normal playthrough.
            object save = game.GetType("Celeste.SaveData", true)
                .GetField("Instance", Static).GetValue(null);
            if (save == null || !(bool) Read(save, "DebugMode") || (int) Read(save, "FileSlot") != 4)
                throw new InvalidOperationException("Lifecycle test requires the debug save");

            string action = lifecycleTest;
            lifecycleTest = null;
            Console.WriteLine("[debug-lifecycle] requesting " + action);
            if (action == "livearea")
            {
                int result = vita_lifecycle_open_livearea();
                Console.WriteLine("[debug-lifecycle] LiveArea result " + result);
            }
            else if (action == "exit")
            {
                Type engine = game.GetType("Monocle.Engine", true);
                object instance = engine.GetProperty("Instance", Static).GetValue(null, null);
                engine.GetMethod("Exit", Instance, null, Type.EmptyTypes, null).Invoke(instance, null);
            }
        }

        static void TestReflectionFall(Assembly game, object scene)
        {
            // Enter the real falling state in a copied debug session only.
            object save = game.GetType("Celeste.SaveData", true)
                .GetField("Instance", Static).GetValue(null);
            if (save == null || !(bool) Read(save, "DebugMode") || (int) Read(save, "FileSlot") != 4 ||
                request.Area != 6 || request.Mode != 0 || (string) Read(session, "Level") != "02b")
                throw new InvalidOperationException("Reflection fall test requires debug room 6A/02b");

            IDictionary entities = (IDictionary) Read(Read(scene, "Tracker"), "Entities");
            IList players = (IList) entities[game.GetType("Celeste.Player", true)];
            if (players.Count != 1)
                throw new InvalidOperationException("Reflection fall test requires one player");
            object player = players[0];
            FieldInfo position = player.GetType().GetField("Position", Instance);
            position.SetValue(player, Activator.CreateInstance(position.FieldType, -1112f, -2576f));
            FieldInfo speed = player.GetType().GetField("Speed", Instance);
            speed.SetValue(player, Activator.CreateInstance(speed.FieldType));
            object machine = Read(player, "StateMachine");
            machine.GetType().GetProperty("State", Instance).SetValue(machine, 18, null);
            fallTest = false;
            Console.WriteLine("[debug-fall] started original ReflectionFall state in debug slot");
        }

        static object Read(object value, string name)
        {
            Type type = value.GetType();
            FieldInfo field = type.GetField(name, Instance);
            if (field != null)
                return field.GetValue(value);
            return type.GetProperty(name, Instance).GetValue(value, null);
        }

        static void DescribeClutter(object scene)
        {
            int clouds = 0;
            int idleClouds = 0;
            int count = 0;
            int grounded = 0;
            int enclosedFloating = 0;
            foreach (object entity in (IEnumerable) Read(scene, "Entities"))
            {
                if (entity.GetType().FullName == "Celeste.Decal" &&
                    StaticClouds.IsCloudName((string) Read(entity, "Name")))
                {
                    clouds++;
                    if (!(bool) Read(entity, "Active")) idleClouds++;
                }
                if (entity.GetType().FullName != "Celeste.ClutterBlock")
                    continue;
                count++;
                if ((bool) Read(entity, "OnTheGround"))
                    grounded++;
                else if (!(bool) Read(entity, "TopSideOpen") &&
                         !(bool) Read(entity, "LeftSideOpen") &&
                         !(bool) Read(entity, "RightSideOpen"))
                    enclosedFloating++;
            }
            if (clouds > 0)
                Console.WriteLine("[debug-scene] static-clouds=" + clouds + " idle=" + idleClouds);
            if (count > 0)
                Console.WriteLine("[debug-scene] clutter=" + count + " grounded=" + grounded +
                    " enclosed-floating=" + enclosedFloating);
        }

        static string DescribeMotion(Assembly game, object scene)
        {
            // Read tracked lists on the main thread. These establish that a soak
            // actually moves the player and, in Reflection, starts boss attacks.
            try
            {
                IDictionary entities = (IDictionary) Read(Read(scene, "Tracker"), "Entities");
                IList players = entities[game.GetType("Celeste.Player", true)] as IList;
                string player = players != null && players.Count > 0
                    ? Vector(Read(players[0], "Position")) : "absent";
                IList shots = entities[game.GetType("Celeste.FinalBossShot", true)] as IList;
                IList beams = entities[game.GetType("Celeste.FinalBossBeam", true)] as IList;
                IList chasers = entities[game.GetType("Celeste.BadelineOldsite", true)] as IList;
                IList seekers = entities[game.GetType("Celeste.Seeker", true)] as IList;
                int attacking = 0;
                if (seekers != null)
                    foreach (object seeker in seekers)
                        if ((bool) Read(seeker, "Attacking"))
                            attacking++;
                int following = 0;
                if (chasers != null)
                    foreach (object chaser in chasers)
                        if ((bool) Read(chaser, "following"))
                            following++;
                return " player=" + player + " camera=" +
                    Vector(Read(Read(scene, "Camera"), "Position")) +
                    " boss-shots=" + (shots == null ? 0 : shots.Count) +
                    " boss-beams=" + (beams == null ? 0 : beams.Count) +
                    " chaser-following=" + following +
                    " seekers=" + (seekers == null ? 0 : seekers.Count) +
                    " seeker-attacking=" + attacking +
                    " paused=" + ((bool) Read(scene, "Paused") ? 1 : 0) +
                    " cutscene=" + ((bool) Read(scene, "InCutscene") ? 1 : 0);
            }
            catch (Exception error)
            {
                return " motion-unavailable=" + error.GetType().Name;
            }
        }

        static string DescribeTiming(Assembly game)
        {
            Type engine = game.GetType("Monocle.Engine", true);
            PropertyInfo instanceProperty = engine.GetProperty("Instance", Static);
            if (instanceProperty == null)
                return "";
            object instance = instanceProperty.GetValue(null, null);
            Type frameworkGame = engine.BaseType;
            FieldInfo clock = frameworkGame.GetField("gameTime", Instance);
            if (instance == null || clock == null)
                return "";
            object frame = clock.GetValue(instance);
            TimeSpan elapsed = (TimeSpan) Read(frame, "ElapsedGameTime");
            TimeSpan total = (TimeSpan) Read(frame, "TotalGameTime");
            TimeSpan target = (TimeSpan) frameworkGame.GetProperty("TargetElapsedTime")
                .GetValue(instance, null);
            // Seekers deliberately slow simulation near the player. Record the
            // multiplier separately so it cannot be mistaken for an FPS drop.
            FieldInfo timeRate = engine.GetField("TimeRate", Static);
            string rate = timeRate == null ? "" : " time-rate=" +
                ((float) timeRate.GetValue(null)).ToString("F3", CultureInfo.InvariantCulture);
            return " updates=" + (target.Ticks == 0 ? 0 : elapsed.Ticks / target.Ticks) +
                " sim-time=" + total.TotalSeconds.ToString("F3", CultureInfo.InvariantCulture) + rate +
                " render-fps=" + observedFps.ToString("F1", CultureInfo.InvariantCulture);
        }

        static string Vector(object value)
        {
            return Math.Round((float) Read(value, "X")) + "," +
                   Math.Round((float) Read(value, "Y"));
        }

        static void Load(Assembly game)
        {
            Type areaType = game.GetType("Celeste.AreaData", true);
            IList areas = (IList) areaType.GetField("Areas", Static).GetValue(null);
            if (request.Area >= areas.Count)
                throw new ArgumentException("Area does not exist");

            Array modes = (Array) Read(areas[request.Area], "Mode");
            object mode = request.Mode < modes.Length ? modes.GetValue(request.Mode) : null;
            if (mode == null || Read(mode, "MapData") == null)
                throw new ArgumentException("Area mode does not exist");

            if (request.Checkpoint != null)
            {
                bool found = false;
                IEnumerable checkpoints = Read(mode, "Checkpoints") as IEnumerable;
                if (checkpoints != null)
                {
                    foreach (object checkpoint in checkpoints)
                        found |= (string) Read(checkpoint, "Level") == request.Checkpoint;
                }
                if (!found)
                    throw new ArgumentException("Checkpoint does not exist");
            }
            if (request.Room != null)
            {
                object map = Read(mode, "MapData");
                if (map.GetType().GetMethod("Get", new Type[] { typeof(string) })
                    .Invoke(map, new object[] { request.Room }) == null)
                    throw new ArgumentException("Room does not exist");
            }

            // Validate first: a typo must not switch the player's active save.
            Type saveType = game.GetType("Celeste.SaveData", true);
            saveType.GetMethod("InitializeDebugMode", Static)
                .Invoke(null, new object[] { true });
            object save = saveType.GetField("Instance", Static).GetValue(null);
            if (!(bool) Read(save, "DebugMode") || (int) Read(save, "FileSlot") != 4)
                throw new InvalidOperationException("Debug save was not selected");

            // Keep an attack soak alive without changing any normal save's assists.
            if (File.Exists("ux0:data/Celeste/debug-invincible.txt"))
            {
                FieldInfo assistsField = saveType.GetField("Assists", Instance);
                object assists = assistsField.GetValue(save);
                assists.GetType().GetField("Invincible").SetValue(assists, true);
                assistsField.SetValue(save, assists);
                Console.WriteLine("[debug-scene] invincibility enabled for debug attack soak");
            }

            Type keyType = game.GetType("Celeste.AreaKey", true);
            object key = Activator.CreateInstance(keyType, new object[] {
                request.Area, Enum.ToObject(game.GetType("Celeste.AreaMode", true), request.Mode)
            });
            saveType.GetField("LastArea", Instance).SetValue(save, key);

            // Session's checkpoint constructor applies inventory, flags and music.
            // Loading just a room would miss those (notably Old Site's dream state).
            Type sessionType = game.GetType("Celeste.Session", true);
            session = Activator.CreateInstance(sessionType, new object[] {
                key, request.Checkpoint, null
            });
            if (request.Room != null && request.Room != (string) Read(session, "Level"))
            {
                sessionType.GetField("Level", Instance).SetValue(session, request.Room);
                sessionType.GetField("FirstLevel", Instance).SetValue(session, false);
                sessionType.GetField("StartedFromBeginning", Instance).SetValue(session, false);
            }

            // Reproduce a player's continuation without selecting their save slot.
            // Only an explicitly supplied, matching session can replace the fixture.
            const string sessionPath = "ux0:data/Celeste/debug-session.xml";
            if (File.Exists(sessionPath))
            {
                if (sessionSerializer == null)
                    sessionSerializer = new XmlSerializer(sessionType);
                object savedSession;
                using (var input = File.OpenRead(sessionPath))
                    savedSession = sessionSerializer.Deserialize(input);
                object savedArea = Read(savedSession, "Area");
                if ((int) Read(savedArea, "ID") != request.Area ||
                    Convert.ToInt32(Read(savedArea, "Mode")) != request.Mode ||
                    (string) Read(savedSession, "Level") != request.Room)
                    throw new ArgumentException("Saved debug session does not match the requested room");
                session = savedSession;
                Console.WriteLine("[debug-scene] restored session copy in debug slot");
            }

            loading = true;
            Console.WriteLine("[debug-scene] loading " + request.Text);
            object loader = Activator.CreateInstance(game.GetType("Celeste.LevelLoader", true),
                new object[] { session, null });
            engineScene.SetValue(null, loader, null);
        }
    }
}
