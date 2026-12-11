using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using CelesteVita;

// A small game model checks save isolation and checkpoint semantics without
// loading proprietary assemblies or starting the native renderer.
namespace Monocle
{
    public class TestFrame
    {
        public TimeSpan ElapsedGameTime = TimeSpan.FromTicks(166667);
        public TimeSpan TotalGameTime = TimeSpan.FromSeconds(10);
    }

    public class TestGame
    {
        public TestFrame gameTime = new TestFrame();
        public TimeSpan TargetElapsedTime { get { return TimeSpan.FromTicks(166667); } }
        public int ExitCalls;
        public void Exit() { ExitCalls++; }
    }

    public class Engine : TestGame
    {
        public static object Scene { get; set; }
        public static Engine Instance { get; set; } = new Engine();
        public static float TimeRate = 1f;
    }
}

namespace Celeste
{
    public enum AreaMode { Normal, BSide, CSide }

    public struct AreaKey
    {
        public int ID;
        public AreaMode Mode;

        public AreaKey(int id, AreaMode mode) { ID = id; Mode = mode; }
    }

    public class CheckpointData { public string Level = "6"; }

    public class MapData
    {
        public object Get(string room) { return room == "6" || room == "7" ? this : null; }
    }

    public class ModeProperties
    {
        public MapData MapData = new MapData();
        public CheckpointData[] Checkpoints = { new CheckpointData() };
    }

    public class AreaData
    {
        public static List<AreaData> Areas = new List<AreaData> { new AreaData(), new AreaData() };
        public ModeProperties[] Mode = { new ModeProperties(), null, null };
    }

    public class SaveData
    {
        public static SaveData Instance;
        public static int DebugLoads;
        public bool DebugMode;
        public int FileSlot;
        public AreaKey LastArea;
        public Assists Assists;

        public static void InitializeDebugMode(bool loadExisting)
        {
            if (!loadExisting)
                throw new Exception("Existing debug progress should be loaded");
            DebugLoads++;
            Instance = new SaveData { DebugMode = true, FileSlot = 4 };
        }
    }

    public struct Assists { public bool Invincible; }

    public class Session
    {
        public AreaKey Area;
        public string StartCheckpoint;
        public string Level;
        public int Deaths;
        public bool FirstLevel = true;
        public bool StartedFromBeginning;

        public Session(AreaKey area, string checkpoint, object oldStats)
        {
            Area = area;
            StartCheckpoint = checkpoint;
            Level = checkpoint ?? "0";
            StartedFromBeginning = checkpoint == null;
        }
    }

    public class LevelLoader
    {
        public Session Session;
        public LevelLoader(Session session, object startPosition) { Session = session; }
    }

    public class Overworld { }
    public class Level
    {
        public Session Session;
        public object Wipe;
        public readonly List<object> Entities = new List<object>();
    }
    public static class Audio { public static string CurrentMusic = "test-music"; }
}

class DebugSceneTest
{
    const BindingFlags PrivateStatic = BindingFlags.NonPublic | BindingFlags.Static;

    static void Load(string spec)
    {
        typeof(DebugScene).GetField("request", PrivateStatic)
            .SetValue(null, DebugScene.Request.Parse(spec));
        typeof(DebugScene).GetField("engineScene", PrivateStatic)
            .SetValue(null, typeof(Monocle.Engine).GetProperty("Scene"));
        typeof(DebugScene).GetMethod("Load", PrivateStatic)
            .Invoke(null, new object[] { Assembly.GetExecutingAssembly() });
    }

    static void Check(bool condition, string message)
    {
        if (!condition)
            throw new Exception(message);
    }

    static void Poll()
    {
        typeof(DebugScene).GetField("lastPoll", PrivateStatic)
            .SetValue(null, unchecked(Environment.TickCount - 1000));
        DebugScene.Tick(Assembly.GetExecutingAssembly());
    }

    static void RouteTest()
    {
        string previous = Directory.GetCurrentDirectory();
        string temporary = Path.Combine(Path.GetTempPath(), "celeste-debug-route-" + Guid.NewGuid());
        Directory.CreateDirectory(temporary);
        Directory.SetCurrentDirectory(temporary);
        try
        {
            Directory.CreateDirectory("ux0:data/Celeste");
            File.WriteAllText("ux0:data/Celeste/debug-scene.txt", "1|0|6|6");
            File.WriteAllText("ux0:data/Celeste/debug-route.txt", "0|0||\n1|0|6|7\n");
            Monocle.Engine.Scene = new Celeste.Overworld();
            typeof(DebugScene).GetField("loading", PrivateStatic).SetValue(null, false);
            var normal = new Celeste.SaveData { FileSlot = 0 };
            Celeste.SaveData.Instance = normal;
            int loads = Celeste.SaveData.DebugLoads;
            DebugScene.Tick(Assembly.GetExecutingAssembly());
            string[] rooms = { "6", "0", "7" };
            for (int step = 0; step < rooms.Length; step++)
            {
                var loader = Monocle.Engine.Scene as Celeste.LevelLoader;
                Check(loader != null && loader.Session.Level == rooms[step], "Route order changed");
                Monocle.Engine.Scene = new Celeste.Level { Session = loader.Session };
                Poll();
                typeof(DebugScene).GetField("readySince", PrivateStatic)
                    .SetValue(null, DateTime.UtcNow.AddSeconds(-30));
                Poll();
            }
            Check(Celeste.SaveData.DebugLoads == loads + 3, "Route loaded an unexpected save");
            Check(normal.FileSlot == 0 && !normal.DebugMode, "Route mutated a normal save");
            Check(typeof(DebugScene).GetField("route", PrivateStatic).GetValue(null) == null,
                  "Finished route stayed active");
            File.WriteAllText("ux0:data/Celeste/debug-invincible.txt", "");
            Celeste.SaveData.Instance = normal;
            Load("1|0|6|7");
            Check(Celeste.SaveData.Instance.FileSlot == 4 && Celeste.SaveData.Instance.Assists.Invincible,
                  "Attack soak did not enable invincibility in the debug slot");
            Check(!normal.Assists.Invincible, "Attack soak changed normal save assists");
        }
        finally
        {
            Directory.SetCurrentDirectory(previous);
            Directory.Delete(temporary, true);
        }
    }

    static void Main()
    {
        Monocle.Engine.TimeRate = 0.5f;
        string timing = (string) typeof(DebugScene).GetMethod("DescribeTiming", PrivateStatic)
            .Invoke(null, new object[] { Assembly.GetExecutingAssembly() });
        Check(timing.Contains("updates=1") && timing.Contains("time-rate=0.500"),
              "intentional slow motion was not distinguished from update count");
        Monocle.Engine.TimeRate = 1f;
        foreach (string spec in new[] { "1|0|missing|6", "1|0|6|missing", "1|1||", "99|0||", "-1|0||", "1|3||", "1|0|../6|", "1|0" })
        {
            Celeste.SaveData.Instance = new Celeste.SaveData { FileSlot = 1 };
            object normal = Celeste.SaveData.Instance;
            try
            {
                Load(spec);
                throw new Exception("Invalid request accepted: " + spec);
            }
            catch (ArgumentException) { }
            catch (TargetInvocationException error)
            {
                if (!(error.InnerException is ArgumentException))
                    throw;
            }
            Check(ReferenceEquals(normal, Celeste.SaveData.Instance), "Invalid request switched save");
            Check(Celeste.SaveData.DebugLoads == 0, "Invalid request loaded debug save");
        }

        Celeste.SaveData normalSave = new Celeste.SaveData { FileSlot = 1 };
        Celeste.SaveData.Instance = normalSave;
        Load("1|0|6|7");
        Celeste.Session session = ((Celeste.LevelLoader) Monocle.Engine.Scene).Session;
        Check(normalSave.FileSlot == 1 && !normalSave.DebugMode, "Normal save mutated");
        Check(Celeste.SaveData.Instance.FileSlot == 4, "Debug save not selected");
        Check(session.StartCheckpoint == "6" && session.Level == "7", "Checkpoint discarded");
        Check(!session.FirstLevel && !session.StartedFromBeginning, "Room override kept first-level flags");

        Load("1|0||");
        session = ((Celeste.LevelLoader) Monocle.Engine.Scene).Session;
        Check(session.Level == "0" && session.StartedFromBeginning, "Chapter start was changed");
        RouteTest();
        MethodInfo lifecycle = typeof(DebugScene).GetMethod("TestLifecycle", PrivateStatic);
        FieldInfo action = typeof(DebugScene).GetField("lifecycleTest", PrivateStatic);
        action.SetValue(null, "exit");
        Celeste.SaveData.Instance = new Celeste.SaveData { FileSlot = 0 };
        try
        {
            lifecycle.Invoke(null, new object[] { Assembly.GetExecutingAssembly() });
            throw new Exception("Lifecycle test accepted a normal save");
        }
        catch (TargetInvocationException error)
        {
            Check(error.InnerException is InvalidOperationException, "Unexpected lifecycle failure");
        }
        Check(Monocle.Engine.Instance.ExitCalls == 0, "Normal playthrough was exited");
        Celeste.SaveData.InitializeDebugMode(true);
        lifecycle.Invoke(null, new object[] { Assembly.GetExecutingAssembly() });
        Check(Monocle.Engine.Instance.ExitCalls == 1 && action.GetValue(null) == null,
              "Debug exit was not requested once");
        Console.WriteLine("PASS: invalid requests, normal save isolation, checkpoint and chapter loading");
    }
}
