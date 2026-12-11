// The save coordinator is tested against a separate, controllable I/O lifecycle.
using System;
using System.Reflection;
using System.Threading;
using CelesteVita;

namespace Monocle
{
    public static class Engine
    {
        public static object Scene { get; set; }
    }
}

namespace Celeste
{
    public class Level
    {
        public bool SaveQuitDisabled;
    }

    public class Overworld { }
    public class LevelLoader { }

    public class SaveData
    {
        public static SaveData Instance;
        public int FileSlot;
    }

    public class Settings
    {
        public static Settings Instance { get; set; }
    }

    public static class Celeste
    {
        public static SaveOperation SaveRoutine;
    }

    public sealed class SaveOperation
    {
        public int Steps = 2;
        public bool Fail;
        public bool NeverFinish;
        public Action DuringUpdate;

        public void Update()
        {
            if (DuringUpdate != null)
                DuringUpdate();
            if (NeverFinish || --Steps > 0)
                return;
            UserIO.SavingResult = !Fail;
            UserIO.Saving = false;
            Celeste.SaveRoutine = null;
        }
    }

    public static class UserIO
    {
        public static bool Saving { get; set; }
        public static bool SavingResult { get; set; }
        public static bool FailNext;
        public static bool FileRequested, SettingsRequested;
        public static int Starts, Slot;

        public static void SaveHandler(bool file, bool settings)
        {
            if (Saving)
                throw new Exception("Overlapping save");
            Starts++;
            FileRequested = file;
            SettingsRequested = settings;
            Slot = file ? SaveData.Instance.FileSlot : -1;
            Saving = true;
            SavingResult = false;
            Celeste.SaveRoutine = new SaveOperation { Fail = FailNext };
        }
    }
}

static class ExitSaveTest
{
    static readonly Assembly Game = Assembly.GetExecutingAssembly();

    static void Check(bool condition, string message)
    {
        if (!condition)
            throw new Exception(message);
    }

    static void Reset()
    {
        Celeste.UserIO.Saving = false;
        Celeste.UserIO.SavingResult = false;
        Celeste.UserIO.FailNext = false;
        Celeste.UserIO.Starts = 0;
        Celeste.Celeste.SaveRoutine = null;
        Celeste.SaveData.Instance = new Celeste.SaveData { FileSlot = 1 };
        Celeste.Settings.Instance = new Celeste.Settings();
        Monocle.Engine.Scene = new Celeste.Level();
    }

    public static void Main()
    {
        Check(!ExitSave.Save(Game, 200), "unprepared coordinator accepted a save");
        ExitSave.Prepare(Game);
        Reset();
        Check(ExitSave.Save(Game, 200), "ordinary save failed");
        Check(Celeste.UserIO.Starts == 1 && Celeste.UserIO.Slot == 1,
              "save did not use the player's selected slot");
        Check(Celeste.UserIO.FileRequested && Celeste.UserIO.SettingsRequested,
              "save omitted game data or settings");
        Check(!Celeste.UserIO.Saving, "save returned before completion");

        Reset();
        Celeste.UserIO.SaveHandler(true, false);
        bool nestedResult = true;
        Celeste.Celeste.SaveRoutine.DuringUpdate = () => nestedResult = ExitSave.Save(Game, 200);
        Check(ExitSave.Save(Game, 200), "existing save was not drained");
        Check(Celeste.UserIO.Starts == 2 && !nestedResult,
              "save overlap or reentrant save was accepted");

        Reset();
        Celeste.UserIO.SaveHandler(true, false);
        Celeste.Celeste.SaveRoutine.NeverFinish = true;
        Check(!ExitSave.Save(Game, 15), "stuck save ignored its deadline");
        Check(Celeste.UserIO.Starts == 1, "timeout started a competing writer");

        Reset();
        Celeste.UserIO.FailNext = true;
        Check(!ExitSave.Save(Game, 200), "failed I/O was reported as successful");

        Reset();
        ((Celeste.Level) Monocle.Engine.Scene).SaveQuitDisabled = true;
        Check(!ExitSave.Save(Game, 200) && Celeste.UserIO.Starts == 0,
              "disabled Save & Quit was bypassed");

        Reset();
        Celeste.SaveData.Instance = null;
        Monocle.Engine.Scene = new Celeste.Overworld();
        Check(ExitSave.Save(Game, 200) && !Celeste.UserIO.FileRequested &&
              Celeste.UserIO.SettingsRequested, "title settings save failed");

        Reset();
        Monocle.Engine.Scene = new Celeste.LevelLoader();
        Check(!ExitSave.Save(Game, 200) && Celeste.UserIO.Starts == 0,
              "loader state was serialized while its worker may still be running");

        Reset();
        Monocle.Engine.Scene = null;
        Check(!ExitSave.Save(Game, 200) && Celeste.UserIO.Starts == 0,
              "partially initialized game state was serialized");

        Reset();
        Celeste.SaveData.Instance = null;
        Celeste.Settings.Instance = null;
        Check(ExitSave.Save(Game, 200) && Celeste.UserIO.Starts == 0,
              "startup attempted to serialize missing state");

        Reset();
        Celeste.SaveData.Instance.FileSlot = 4;
        Check(ExitSave.Save(Game, 200) && Celeste.UserIO.Slot == 4,
              "debug session wrote to a normal save slot");

        Reset();
        bool backgroundResult = true;
        var thread = new Thread(() => backgroundResult = ExitSave.Save(Game, 200));
        thread.Start();
        thread.Join();
        Check(!backgroundResult && Celeste.UserIO.Starts == 0,
              "background callback accessed game state");
        Check(!ExitSave.Save(Game, 0) && !ExitSave.Save(Game, 5001),
              "unbounded save timeout accepted");
        Console.WriteLine("PASS: exit save completion, slot isolation, deadlines, failures and thread ownership");
    }
}
