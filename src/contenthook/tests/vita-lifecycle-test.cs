using System;
using System.Reflection;
using CelesteVita;

namespace Monocle
{
    public class Engine
    {
        public static Engine Instance { get; set; }
        public static object Scene { get; set; }
        public event EventHandler<EventArgs> Exiting;

        public void Exit()
        {
            if (Exiting != null)
                Exiting(this, EventArgs.Empty);
        }
    }
}

namespace Celeste
{
    public class Level
    {
        public bool Paused;
        public bool CanPause { get; set; }
        public int PauseCalls;

        public void Pause(int index, bool minimal, bool quickReset)
        {
            if (index != 0 || minimal || quickReset)
                throw new Exception("Resume requested an unexpected pause mode");
            PauseCalls++;
            Paused = true;
        }
    }

    public class ModifiedLevel : Level { }
}

namespace CelesteVita
{
    // The save coordinator has its own I/O tests. This fixture checks event wiring.
    public static class ExitSave
    {
        public static int Prepares, Saves;
        public static Assembly Prepared;

        public static void Prepare(Assembly game)
        {
            Prepares++;
            Prepared = game;
        }

        public static bool Save(Assembly game, int timeout)
        {
            if (game != Prepared || timeout != 3000)
                throw new Exception("Exit save lost its prepared assembly or deadline");
            Saves++;
            return true;
        }
    }
}

static class VitaLifecycleTest
{
    static readonly Assembly Game = Assembly.GetExecutingAssembly();

    static void Check(bool condition, string message)
    {
        if (!condition)
            throw new Exception(message);
    }

    static void Main()
    {
        VitaLifecycle.Tick(Game);
        Check(ExitSave.Prepares == 0, "lifecycle attached before the engine existed");
        Monocle.Engine.Instance = new Monocle.Engine();
        for (int i = 0; i < 1000; i++)
            VitaLifecycle.Tick(Game);
        Check(ExitSave.Prepares == 1, "exit handler was prepared more than once");

        var level = new Celeste.Level { CanPause = true };
        Monocle.Engine.Scene = level;
        VitaLifecycle.OnResume(Game);
        Check(level.Paused && level.PauseCalls == 1, "resume did not pause gameplay");
        VitaLifecycle.OnResume(Game);
        Check(level.PauseCalls == 1, "resume duplicated an existing pause menu");
        Check(ExitSave.Saves == 0, "resume unexpectedly serialized game data");

        level.Paused = false;
        level.CanPause = false;
        VitaLifecycle.OnResume(Game);
        for (int i = 0; i < 10; i++)
            VitaLifecycle.Tick(Game);
        Check(level.PauseCalls == 1, "pause lock was bypassed");
        level.CanPause = true;
        VitaLifecycle.Tick(Game);
        Check(level.PauseCalls == 2, "deferred pause was lost");

        level.Paused = false;
        level.CanPause = false;
        VitaLifecycle.OnResume(Game);
        var next = new Celeste.Level { CanPause = true };
        Monocle.Engine.Scene = next;
        VitaLifecycle.Tick(Game);
        Check(!next.Paused, "a stale resume request paused a different scene");

        next.CanPause = false;
        VitaLifecycle.OnResume(Game);
        for (int i = 0; i < 121; i++)
            VitaLifecycle.Tick(Game);
        next.CanPause = true;
        VitaLifecycle.Tick(Game);
        Check(!next.Paused, "an expired request paused much later gameplay");

        var modified = new Celeste.ModifiedLevel { CanPause = true };
        Monocle.Engine.Scene = modified;
        VitaLifecycle.OnResume(Game);
        Check(!modified.Paused, "unknown scene subclass was changed");
        Monocle.Engine.Scene = new object();
        VitaLifecycle.OnResume(Game);

        Monocle.Engine.Instance.Exit();
        Check(ExitSave.Saves == 1, "cooperative exit missed or duplicated the save handler");
        Console.WriteLine("PASS: resume pause, locks, scene changes, deadlines and single exit subscription");
    }
}
