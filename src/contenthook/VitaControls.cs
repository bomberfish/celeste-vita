// Make Celeste's controller bindings describe hardware the Vita actually has.
//
// THE PROBLEM. Celeste's defaults are written for an Xbox pad, so
// Settings.SetDefaultButtonControls binds:
//
//     Grab    = LeftTrigger, RightTrigger, LeftShoulder, RightShoulder
//     Journal = LeftTrigger
//
// The Vita has no analog triggers -- L and R are SDL's shoulders, and nothing reports
// SDL_CONTROLLER_AXIS_TRIGGERLEFT/RIGHT -- so on this console:
//
//   * Journal is UNPRESSABLE. It is the only binding with nothing but a trigger, and the
//     journal is how you read a chapter's stats and, in debug mode, the level list.
//   * Grab still works (it also lists the shoulders) but the PROMPT is wrong.
//     Input.GuiButton draws Binding.Controller[0] -- the FIRST entry -- so every "hold to
//     grab" hint in the tutorial and in the assist menu shows an L2 glyph for a button
//     the console does not have. (The launcher passes --gui ps4, so the glyph set is
//     DualShock, which is why it reads as L2/R2 rather than LT/RT.)
//
// THE FIX. Strip the trigger entries from every binding, and where that would leave a
// binding empty, substitute the nearest real button. Then call Input.Initialize(), which
// is exactly what the game's own ButtonConfigUI calls after a remap, so the VirtualButtons
// are rebuilt from the edited bindings.
//
// WHY AT RUNTIME AND NOT JUST IN settings.celeste. The settings file is also corrected, so
// this normally has nothing to do. But "Reset to Defaults" in the button-config menu calls
// SetDefaultButtonControls(reset: true), which puts the triggers straight back, and the
// file is only rewritten on exit. Re-checking cheaply means the console can never end up
// in a state where a prompt names a button that does not exist.
//
// WHY BY SHAPE AND NOT BY NAME. Every binding is found by walking Settings' public fields
// for anything carrying a List<Buttons>, so DemoDash and the *MoveOnly/*DashOnly bindings
// are covered without naming eighteen fields, and a binding added by a future version is
// covered too.

using System;
using System.Collections;
using System.Reflection;

namespace CelesteVita
{
    public static class VitaControls
    {
        // Buttons the Vita's own hardware cannot produce.
        static readonly string[] Absent = { "LeftTrigger", "RightTrigger" };

        // What to fall back to when stripping leaves a binding with nothing. Only bindings
        // that MUST stay reachable are listed; a binding whose every entry was a trigger
        // and which has no entry here is simply left unbound, which is a state the game
        // already understands.
        static readonly string[][] Fallback =
        {
            new string[] { "Journal", "LeftShoulder" },
        };

        static bool s_broken;
        static Type s_settings, s_input, s_buttons;
        static object s_instance;

        /// Cheap enough to call periodically: in the common case it walks a handful of
        /// small lists, finds no triggers, and returns without touching anything.
        public static void Ensure(Assembly game)
        {
            if (s_broken) return;
            try { EnsureInner(game); }
            catch (Exception e)
            {
                s_broken = true;
                Console.WriteLine("[controls] disabled after: " + e.GetType().Name + ": " + e.Message);
            }
        }

        static void EnsureInner(Assembly game)
        {
            if (s_settings == null)
            {
                s_settings = game.GetType("Celeste.Settings", false);
                s_input = game.GetType("Celeste.Input", false);
                if (s_settings == null || s_input == null) { s_broken = true; return; }
            }
            PropertyInfo inst = s_settings.GetProperty("Instance",
                BindingFlags.Public | BindingFlags.Static);
            s_instance = inst != null ? inst.GetValue(null, null) : null;
            if (s_instance == null) return;   // not loaded yet; try again next time

            int stripped = 0, substituted = 0;
            foreach (FieldInfo f in s_settings.GetFields(BindingFlags.Public | BindingFlags.Instance))
            {
                object binding = f.GetValue(s_instance);
                if (binding == null) continue;
                IList controller = ControllerListOf(binding);
                if (controller == null) continue;

                // Remove the triggers, keeping the order of what remains: the first
                // surviving entry is the one the game draws as the prompt.
                for (int i = controller.Count - 1; i >= 0; i--)
                {
                    string name = controller[i] != null ? controller[i].ToString() : "";
                    if (Array.IndexOf(Absent, name) >= 0) { controller.RemoveAt(i); stripped++; }
                }
                if (controller.Count != 0) continue;

                foreach (string[] pair in Fallback)
                {
                    if (pair[0] != f.Name) continue;
                    object btn = ParseButton(controller, pair[1]);
                    if (btn != null) { controller.Add(btn); substituted++; }
                    break;
                }
            }

            if (stripped == 0) return;

            // Rebuild the VirtualButtons from the edited bindings, the way ButtonConfigUI
            // does after a remap. Without this the change only takes effect next launch.
            MethodInfo init = s_input.GetMethod("Initialize",
                BindingFlags.Public | BindingFlags.Static);
            if (init != null) init.Invoke(null, null);

            Console.WriteLine("[controls] the Vita has no analog triggers: removed "
                + stripped + " trigger binding(s), substituted " + substituted
                + ", rebuilt Input");
        }

        /// The List<Buttons> inside a Binding, or null if this field is not a binding.
        static IList ControllerListOf(object binding)
        {
            Type t = binding.GetType();
            FieldInfo cf = t.GetField("Controller", BindingFlags.Public | BindingFlags.Instance);
            object v = null;
            if (cf != null) v = cf.GetValue(binding);
            else
            {
                PropertyInfo cp = t.GetProperty("Controller", BindingFlags.Public | BindingFlags.Instance);
                if (cp != null) v = cp.GetValue(binding, null);
            }
            IList list = v as IList;
            if (list == null) return null;

            // Confirm it really is List<Buttons> rather than some other list that happens
            // to be called Controller.
            Type[] args = v.GetType().GetGenericArguments();
            if (args.Length != 1 || !args[0].IsEnum) return null;
            if (args[0].Name != "Buttons") return null;
            s_buttons = args[0];
            return list;
        }

        static object ParseButton(IList controller, string name)
        {
            Type e = s_buttons;
            if (e == null)
            {
                Type[] args = controller.GetType().GetGenericArguments();
                if (args.Length == 1) e = args[0];
            }
            if (e == null) return null;
            try { return Enum.Parse(e, name); } catch { return null; }
        }
    }
}
