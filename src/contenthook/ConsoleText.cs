// Use Celeste's console wording on the auto-save notice instead of its PC wording.
//
// Celeste ships a set of these strings per platform and the only one that differs is
// the description:
//
//     AUTOSAVING_DESC_PC    "Do not turn off your computer when this icon is displayed"
//     AUTOSAVING_DESC_PS4   "Do not turn off the console when this icon is displayed"
//
// A Vita is a console, so it should say console. (The titles are identical in English,
// but both keys are aliased anyway: other languages are free to differ, and aliasing
// only the one that happens to differ in English would be a bug waiting for a
// translation.)
//
// WHY ALIAS THE DIALOG ENTRY RATHER THAN THE CALL SITE. The obvious change is to make
// the loading screen ask for the PS4 key, but that means finding and detouring whatever
// asks -- and that code is not in the decompilation this port works against, so it would
// be a detour written blind against a method signature nobody here has read. Copying
// PS4's value over PC's in the loaded Language reaches the same result from a direction
// the port can actually verify: every lookup of the PC key, wherever it lives, returns
// the console text.
//
// PER LANGUAGE, not just the active one. Dialog.Languages holds them all and the player
// can switch at runtime, so aliasing only the current language would revert the moment
// somebody changed it.
//
// Both dictionaries are rewritten. Language.Dialog feeds Dialog.Get and Language.Cleaned
// feeds Dialog.Clean; they are separate stores built at load time, so writing one and
// not the other fixes whichever call the game happens not to use.

using System;
using System.Collections;
using System.Collections.Generic;
using System.Reflection;

namespace CelesteVita
{
    public static class ConsoleText
    {
        // PC key -> the console key whose text should replace it.
        static readonly string[,] Alias = new string[,]
        {
            { "AUTOSAVING_TITLE_PC", "AUTOSAVING_TITLE_PS4" },
            { "AUTOSAVING_DESC_PC",  "AUTOSAVING_DESC_PS4"  },
        };

        // Not a plain "done" flag: only the languages LOADED SO FAR can be aliased, and
        // Celeste had exactly one of them loaded when this first ran. If the player
        // switches language the new one arrives later and would keep the PC wording, so
        // this re-runs whenever the set grows. Latching after the first success looked
        // correct precisely because the common case never switches.
        static int aliasedFor = -1;
        static bool disabled;
        // Re-aliasing is silent after the first report. Celeste loads languages lazily
        // and there are eleven of them, so logging each pass put nine lines into the
        // startup log at 20-50ms per line on this device -- a measurable cost for a
        // message that says the same thing every time.
        static bool reported;

        /// Called from the same periodic managed callback as PortraitProbe. Retries
        /// until the languages exist -- this runs during content load, and Dialog is
        /// not necessarily populated the first few times.
        public static void Tick(Assembly game)
        {
            if (disabled)
            {
                return;
            }
            try
            {
                Type tDialog = game.GetType("Celeste.Dialog");
                if (tDialog == null)
                {
                    disabled = true;              // not this assembly; stop trying
                    return;
                }
                FieldInfo fLangs = tDialog.GetField("Languages",
                    BindingFlags.Public | BindingFlags.Static | BindingFlags.NonPublic);
                if (fLangs == null)
                {
                    disabled = true;
                    return;
                }
                IDictionary langs = fLangs.GetValue(null) as IDictionary;
                if (langs == null || langs.Count == 0)
                {
                    return;                       // not loaded yet; try again next tick
                }
                if (langs.Count == aliasedFor)
                {
                    return;                       // nothing new since the last pass
                }

                int changed = 0;
                foreach (object lang in langs.Values)
                {
                    if (lang == null)
                    {
                        continue;
                    }
                    changed += AliasIn(lang, "Dialog");
                    changed += AliasIn(lang, "Cleaned");
                }
                aliasedFor = langs.Count;
                if (changed > 0 && !reported)
                {
                    reported = true;
                    Console.WriteLine("[consoletext] auto-save notice uses the console "
                                      + "wording (" + changed + " entry/entries; further "
                                      + "languages are aliased silently as they load)");
                }
            }
            catch (Exception e)
            {
                // Never take the game down over a string. One report, then silence.
                disabled = true;
                Console.WriteLine("[consoletext] disabled after: " + e.GetType().Name
                                  + ": " + e.Message);
            }
        }

        /// COPY-ON-WRITE, never an in-place edit.
        ///
        /// This runs on the content-loading thread, and the game thread is reading the
        /// very strings being changed -- the auto-save notice is on screen while content
        /// loads. Dictionary&lt;string,string&gt; is not thread-safe: a reader that catches an
        /// Add mid-resize can walk a half-rebuilt bucket array, which surfaces as a fault
        /// inside JIT-compiled code rather than as an exception. The first version of this
        /// wrote straight into the live dictionary, and a crash landed in managed code
        /// with the GC sweeping on another thread. I cannot prove that crash was this --
        /// but the race is real whether or not it was, so it is gone.
        ///
        /// Building a copy and storing the reference once means a reader sees either the
        /// old dictionary or the new one, both internally consistent. The store is a
        /// single aligned reference write.
        ///
        /// The narrow remaining window: if Celeste adds an entry between the copy and the
        /// store, that entry is lost. It loads a language's strings in one go before
        /// publishing it, so this is not a case that arises -- and losing one string is a
        /// far better failure than corrupting the table every reader shares.
        static int AliasIn(object lang, string fieldName)
        {
            FieldInfo f = lang.GetType().GetField(fieldName,
                BindingFlags.Public | BindingFlags.Instance);
            if (f == null)
            {
                return 0;
            }
            Dictionary<string, string> src = f.GetValue(lang) as Dictionary<string, string>;
            if (src == null)
            {
                return 0;
            }

            // Work out what to change before copying, so an already-aliased language
            // costs nothing but a lookup.
            int pending = 0;
            for (int i = 0; i < Alias.GetLength(0); i++)
            {
                string want;
                if (!src.TryGetValue(Alias[i, 1], out want) || want == null)
                {
                    continue;           // this language has no console string; leave it
                }
                string have;
                if (src.TryGetValue(Alias[i, 0], out have) && have == want)
                {
                    continue;           // already done on an earlier pass
                }
                pending++;
            }
            if (pending == 0)
            {
                return 0;
            }

            // src.Comparer, not a fresh one: Celeste builds these case-insensitive and a
            // copy with the default comparer would quietly stop resolving keys that
            // differ in case.
            Dictionary<string, string> copy =
                new Dictionary<string, string>(src, src.Comparer);
            int n = 0;
            for (int i = 0; i < Alias.GetLength(0); i++)
            {
                string want;
                if (!copy.TryGetValue(Alias[i, 1], out want) || want == null)
                {
                    continue;
                }
                copy[Alias[i, 0]] = want;
                n++;
            }
            f.SetValue(lang, copy);
            return n;
        }
    }
}
