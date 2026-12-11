// Follow the console's own confirm/cancel convention.
//
// The Vita has a system-wide setting for which face button means "enter", and a
// player who has chosen circle-confirm expects circle to confirm everywhere.
// Celeste hardcodes Buttons.A (cross) for Confirm and Buttons.B (circle) for
// Cancel, so on such a console every menu is inverted -- and it is the kind of
// wrongness that makes a port feel unfinished regardless of its frame rate.
//
// SCOPE IS DELIBERATELY NARROW: Confirm and Cancel only. Jump (A, Y) and Dash
// (X, B) are gameplay bindings and are left exactly as Celeste sets them. Swapping
// those would be a much bigger and much less welcome change, and nobody asked for
// it.
//
// ONLY WHEN THE BINDING IS STILL THE DEFAULT. If the player has rebound Confirm
// themselves, that choice wins -- a port second-guessing an explicit rebind is
// worse than one that ignores a system setting. "Default" here means the exact
// single-button list Celeste ships.

using System;
using System.Collections;
using System.Reflection;
using System.Runtime.InteropServices;

namespace CelesteVita
{
    public static class ButtonAssign
    {
        [DllImport("__Internal", EntryPoint = "vita_settings_circle_confirm")]
        static extern int CircleConfirms();

        static bool done;

        /// XNA Buttons values, so no reference to FNA is needed.
        const int ButtonA = 0x1000;
        const int ButtonB = 0x2000;
        const int ButtonX = 0x4000;

        public static void Apply(Assembly game)
        {
            if (done)
            {
                return;
            }
            done = true;
            try
            {
                if (CircleConfirms() == 0)
                {
                    Console.WriteLine("[buttons] system uses cross-confirm; "
                                      + "Celeste's defaults already match");
                    return;
                }

                Type settingsType = game.GetType("Celeste.Settings");
                if (settingsType == null)
                {
                    Console.WriteLine("[buttons] Celeste.Settings not found");
                    return;
                }

                // Settings.Instance is a FIELD, not a property. Asking for a
                // property returned null and this method took a silent early
                // return -- looking exactly like "the console confirms with
                // cross", which it does not. Both are tried now, and every exit
                // below says why it gave up.
                object settings = StaticMember(settingsType, "Instance");
                if (settings == null)
                {
                    Console.WriteLine("[buttons] Settings.Instance is null "
                                      + "(too early?); leaving bindings alone");
                    return;
                }

                object confirm = settingsType.GetField("Confirm")?.GetValue(settings);
                object cancel = settingsType.GetField("Cancel")?.GetValue(settings);
                if (confirm == null || cancel == null)
                {
                    Console.WriteLine("[buttons] Confirm/Cancel bindings not found");
                    return;
                }

                // Celeste's shipped defaults: Confirm = [A], Cancel = [B, X].
                if (!IsDefault(confirm, new int[] { ButtonA })
                    || !IsDefault(cancel, new int[] { ButtonB, ButtonX }))
                {
                    Console.WriteLine("[buttons] Confirm/Cancel have been rebound; "
                                      + "leaving them alone");
                    return;
                }

                SetController(confirm, new int[] { ButtonB });
                SetController(cancel, new int[] { ButtonA, ButtonX });

                // DO NOT CALL Input.Initialize() HERE.
                //
                // The first version did, reasoning that it deregisters before
                // rebuilding (Input.cs:144) and is therefore safe to re-run. That
                // is true of the function and false of the call site: invoked from
                // inside a content-load detour it killed the process on every
                // launch, with the log ending mid-callback and no managed exception
                // to catch. Checking that a function is idempotent is not the same
                // as checking that calling it at this instant is safe.
                //
                // Instead: mutate the Binding objects and stop there.
                //
                // THIS TAKES EFFECT IMMEDIATELY -- verified on hardware. Monocle's
                // VirtualButton reads its Binding live rather than snapshotting it
                // at construction, so mutating the Binding is sufficient and no
                // re-initialisation is needed.
                //
                // That could not be established from the reference decompilation
                // (Monocle is not in it, and the button.Binding.Controller reads in
                // Input.cs at 414/472/484 are for glyph display, not polling), so it
                // was tested instead: with these two lists rewritten and nothing
                // else touched, circle confirmed and cross cancelled straight away.
                //
                // Which also means the crash was pure self-harm: re-running
                // Input.Initialize() was never required for this to work, and
                // calling it from inside a content-load detour killed every launch.
                Console.WriteLine("[buttons] circle-confirm: Confirm=B Cancel=A,X");
            }
            catch (Exception e)
            {
                Console.WriteLine("[buttons] skipped: " + e.GetType().Name
                                  + ": " + e.Message);
            }
        }


        /// Read a public static member that may be declared as either a field or a
        /// property. Celeste uses both spellings across its statics, and guessing
        /// wrong returns null rather than throwing -- which is how this silently
        /// did nothing the first time.
        static object StaticMember(Type t, string name)
        {
            FieldInfo f = t.GetField(name, BindingFlags.Public | BindingFlags.Static);
            if (f != null)
            {
                return f.GetValue(null);
            }
            PropertyInfo p = t.GetProperty(name,
                BindingFlags.Public | BindingFlags.Static);
            return p != null ? p.GetValue(null, null) : null;
        }

        static IList ControllerList(object binding)
        {
            return binding.GetType().GetField("Controller")?.GetValue(binding) as IList;
        }

        static bool IsDefault(object binding, int[] expected)
        {
            IList list = ControllerList(binding);
            if (list == null || list.Count != expected.Length)
            {
                return false;
            }
            for (int i = 0; i < expected.Length; i++)
            {
                if (Convert.ToInt32(list[i]) != expected[i])
                {
                    return false;
                }
            }
            return true;
        }

        static void SetController(object binding, int[] buttons)
        {
            IList list = ControllerList(binding);
            if (list == null)
            {
                return;
            }
            Type buttonsEnum = list.GetType().GetGenericArguments()[0];
            list.Clear();
            foreach (int b in buttons)
            {
                list.Add(Enum.ToObject(buttonsEnum, b));
            }
        }
    }
}
