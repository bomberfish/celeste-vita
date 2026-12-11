// Finish Celeste's own save coroutine before a cooperative application exit.
// A suspended app can be killed without an exit event; this cannot catch that.
using System;
using System.Reflection;
using System.Threading;

namespace CelesteVita
{
    public static class ExitSave
    {
        const BindingFlags Static = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static;
        const BindingFlags Instance = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;

        static Assembly gameAssembly;
        static PropertyInfo saving, savingResult, sceneProperty;
        static FieldInfo saveRoutine, saveQuitDisabled;
        static MethodInfo saveHandler, updateRoutine;
        static Type saveDataType, settingsType, levelType, overworldType;
        static bool busy;
        static int gameThread;

        static object StaticValue(Type type, string name)
        {
            FieldInfo field = type.GetField(name, Static);
            if (field != null)
                return field.GetValue(null);
            PropertyInfo property = type.GetProperty(name, Static);
            return property == null ? null : property.GetValue(null, null);
        }

        static void Resolve(Assembly game)
        {
            if (gameAssembly == game)
                return;
            Type userIO = game.GetType("Celeste.UserIO", true);
            Type celeste = game.GetType("Celeste.Celeste", true);
            saveDataType = game.GetType("Celeste.SaveData", true);
            settingsType = game.GetType("Celeste.Settings", true);
            levelType = game.GetType("Celeste.Level", true);
            overworldType = game.GetType("Celeste.Overworld", true);
            sceneProperty = game.GetType("Monocle.Engine", true).GetProperty("Scene", Static);
            saveQuitDisabled = levelType.GetField("SaveQuitDisabled", Instance);
            saving = userIO.GetProperty("Saving", Static);
            savingResult = userIO.GetProperty("SavingResult", Static);
            saveRoutine = celeste.GetField("SaveRoutine", Static);
            saveHandler = userIO.GetMethod("SaveHandler", Static, null,
                new[] { typeof(bool), typeof(bool) }, null);
            updateRoutine = saveRoutine == null ? null : saveRoutine.FieldType.GetMethod(
                "Update", Instance, null, Type.EmptyTypes, null);
            if (saving == null || saving.PropertyType != typeof(bool) ||
                savingResult == null || savingResult.PropertyType != typeof(bool) ||
                saveHandler == null || updateRoutine == null || sceneProperty == null ||
                saveQuitDisabled == null || saveQuitDisabled.FieldType != typeof(bool))
                throw new MissingMemberException("Unsupported Celeste save lifecycle");
            gameAssembly = game;
        }

        static bool FinishPending(int started, uint timeoutMilliseconds)
        {
            while ((bool) saving.GetValue(null, null))
            {
                if (unchecked((uint) (Environment.TickCount - started)) >= timeoutMilliseconds)
                    return false;
                object routine = saveRoutine.GetValue(null);
                if (routine == null)
                    return false;
                // The regular game loop has stopped at an exit event. Only
                // advance its save coroutine; do not run gameplay or rendering.
                updateRoutine.Invoke(routine, null);
                if ((bool) saving.GetValue(null, null))
                    Thread.Sleep(5);
            }
            return true;
        }

        public static void Prepare(Assembly game)
        {
            int thread = Thread.CurrentThread.ManagedThreadId;
            if (gameThread != 0 && gameThread != thread)
                throw new InvalidOperationException("Save lifecycle must stay on the game thread");
            Resolve(game);
            gameThread = thread;
        }

        public static bool Save(Assembly game, int timeoutMilliseconds)
        {
            if (gameAssembly != game || gameThread != Thread.CurrentThread.ManagedThreadId ||
                busy || timeoutMilliseconds <= 0 || timeoutMilliseconds > 5000)
                return false;
            busy = true;
            try
            {
                int started = Environment.TickCount;
                if (!FinishPending(started, (uint) timeoutMilliseconds))
                {
                    Console.WriteLine("[exit-save] existing save did not finish before the deadline");
                    return false;
                }

                object scene = sceneProperty.GetValue(null, null);
                if (scene != null && levelType.IsInstanceOfType(scene) &&
                    (bool) saveQuitDisabled.GetValue(scene))
                {
                    Console.WriteLine("[exit-save] skipped while the game disables Save & Quit");
                    return false;
                }

                bool file = StaticValue(saveDataType, "Instance") != null;
                bool settings = StaticValue(settingsType, "Instance") != null;
                if (!file && !settings)
                    return true;
                // Loaders can mutate save state on a worker thread. Only start
                // a new snapshot once the game owns a settled playable scene.
                if (scene == null || (scene.GetType() != levelType && scene.GetType() != overworldType))
                {
                    Console.WriteLine("[exit-save] skipped during loading or an unsupported scene");
                    return false;
                }
                if (unchecked((uint) (Environment.TickCount - started)) >= timeoutMilliseconds)
                    return false;

                saveHandler.Invoke(null, new object[] { file, settings });
                bool complete = FinishPending(started, (uint) timeoutMilliseconds);
                bool success = complete && (bool) savingResult.GetValue(null, null);
                Console.WriteLine(success ? "[exit-save] game save completed"
                                          : "[exit-save] game save did not complete successfully");
                return success;
            }
            catch (Exception error)
            {
                Exception cause = error.InnerException ?? error;
                Console.WriteLine("[exit-save] failed: " + cause.Message);
                return false;
            }
            finally
            {
                busy = false;
            }
        }
    }
}
