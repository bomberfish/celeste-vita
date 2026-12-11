// Handle cooperative exit and pause gameplay after returning from LiveArea.
// Vita can kill a suspended app without dispatching FNA's Exiting event.
using System;
using System.Reflection;

namespace CelesteVita
{
    public static class VitaLifecycle
    {
        const BindingFlags Static = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static;
        const BindingFlags Instance = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance;

        static Assembly gameAssembly;
        static Type levelType;
        static PropertyInfo engineInstance, scene, canPause;
        static FieldInfo paused;
        static MethodInfo pause;
        static EventInfo exiting;
        static bool attached, disabled;
        static object pendingScene;
        static int remainingFrames;

        static bool Attach(Assembly game)
        {
            if (attached)
                return true;
            if (gameAssembly == null)
            {
                Type engine = game.GetType("Monocle.Engine", true);
                levelType = game.GetType("Celeste.Level", true);
                engineInstance = engine.GetProperty("Instance", Static);
                scene = engine.GetProperty("Scene", Static);
                canPause = levelType.GetProperty("CanPause", Instance);
                paused = levelType.GetField("Paused", Instance);
                pause = levelType.GetMethod("Pause", Instance, null,
                    new[] { typeof(int), typeof(bool), typeof(bool) }, null);
                exiting = engine.GetEvent("Exiting", Instance);
                if (engineInstance == null || scene == null || canPause == null ||
                    canPause.PropertyType != typeof(bool) || paused == null ||
                    paused.FieldType != typeof(bool) || pause == null || exiting == null)
                    throw new MissingMemberException("Unsupported game lifecycle");
                gameAssembly = game;
            }

            object instance = engineInstance.GetValue(null, null);
            if (instance == null)
                return false;
            ExitSave.Prepare(game);
            MethodInfo handler = typeof(VitaLifecycle).GetMethod("OnExiting", Static);
            exiting.AddEventHandler(instance, Delegate.CreateDelegate(exiting.EventHandlerType, handler));
            attached = true;
            Console.WriteLine("[vita-lifecycle] resume pause and cooperative exit handler ready");
            return true;
        }

        static void OnExiting(object sender, EventArgs args)
        {
            // FNA raises this on its game thread while the save services exist.
            ExitSave.Save(gameAssembly, 3000);
        }

        static void PausePending()
        {
            if (pendingScene == null)
                return;
            object current = scene.GetValue(null, null);
            if (!ReferenceEquals(current, pendingScene) || --remainingFrames < 0 ||
                (bool) paused.GetValue(pendingScene))
            {
                pendingScene = null;
                return;
            }
            // A death or room transition may briefly prevent the normal pause menu.
            if (!(bool) canPause.GetValue(pendingScene, null))
                return;
            pendingScene = null;
            pause.Invoke(current, new object[] { 0, false, false });
            Console.WriteLine("[vita-lifecycle] resumed gameplay paused");
        }

        static void Failed(Exception error)
        {
            disabled = true;
            pendingScene = null;
            Console.WriteLine("[vita-lifecycle] disabled: " + (error.InnerException ?? error).Message);
        }

        public static void Tick(Assembly game)
        {
            if (disabled || (attached && pendingScene == null))
                return;
            try
            {
                if (Attach(game))
                    PausePending();
            }
            catch (Exception error)
            {
                Failed(error);
            }
        }

        public static void OnResume(Assembly game)
        {
            if (disabled)
                return;
            try
            {
                if (!Attach(game))
                    return;
                object current = scene.GetValue(null, null);
                if (current == null || current.GetType() != levelType)
                    return;
                pendingScene = current;
                remainingFrames = 120;
                PausePending();
            }
            catch (Exception error)
            {
                Failed(error);
            }
        }
    }
}
