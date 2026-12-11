// The in-game graphics options, injected into Celeste's own settings menu.
//
// WHY REFLECTION AND NOT A REFERENCE. The port may not reference Celeste.exe or
// FNA.dll, so nothing here can name a Celeste type at compile time. Every menu
// item is therefore constructed through reflection, and the delegates the items
// take (Func<int,string> for a slider's label, Action<int> for its change
// handler) use only BCL types -- which is exactly why this is possible at all.
//
// WHY IT IS DRIVEN FROM A POLL RATHER THAN A DETOUR. The obvious hook is
// MenuOptions.Create, which conveniently returns the TextMenu. But its signature
// is (bool, EventInstance?) and EventInstance is an FMOD struct this assembly
// cannot name, so an ABI-matching replacement would mean standing in for a type
// of guessed layout -- and a wrong guess corrupts the pause menu rather than
// failing cleanly. Watching for the menu instead costs one reflection call per
// tick and cannot crash the game.
//
// WHAT EACH SETTING DOES, and the honesty this owes the player:
//
//   Bloom / Lighting / Backdrops   toggled by patching the renderer's prologue,
//                                  reversible, takes effect IMMEDIATELY.
//   Detail                        water distortion; independent of the preset.
//   Lighting / Bloom resolution    changes where GameplayBuffers are allocated,
//                                  so it takes effect on the NEXT RELOAD. The
//                                  label says so rather than appearing broken.
//
// Resolution offers 50/75/100 only. Measured on hardware, 25% gave 36.9 fps
// against 50%'s 36.4 -- inside the noise floor -- while visibly softening the
// image, so finer steps would be quality thrown away for nothing.

using System;
using System.Collections;
using System.Reflection;
using System.Runtime.InteropServices;

namespace CelesteVita
{
    public static class GraphicsMenu
    {
        [DllImport("__Internal", EntryPoint = "vita_settings_set_effect")]
        static extern void SetEffect(string name, int enabled);

        [DllImport("__Internal", EntryPoint = "vita_settings_get_effect")]
        static extern int GetEffect(string name);

        [DllImport("__Internal", EntryPoint = "vita_settings_set_scale")]
        static extern void SetScale(string which, int pct);

        [DllImport("__Internal", EntryPoint = "vita_settings_get_scale")]
        static extern int GetScale(string which);

        [DllImport("__Internal", EntryPoint = "vita_settings_save")]
        static extern void SaveSettings();

        [DllImport("__Internal", EntryPoint = "vita_settings_set_preset")]
        static extern void SetPreset(int preset);

        [DllImport("__Internal", EntryPoint = "vita_settings_get_preset")]
        static extern int GetPreset();

        /// Construct a type, supplying default values for any parameters the
        /// caller did not pass.
        ///
        /// Activator.CreateInstance does NOT apply C# default arguments -- they are
        /// a compile-time fiction, so a constructor declared
        /// `SubHeader(string title, bool topPadding = true)` is a two-parameter
        /// constructor at runtime and a one-argument CreateInstance throws
        /// MissingMethodException. That is exactly how the first version of this
        /// failed. Doing it here means the same trap cannot bite again for
        /// Slider's `int value = -1`.
        static object New(Type t, params object[] args)
        {
            foreach (ConstructorInfo c in t.GetConstructors())
            {
                ParameterInfo[] ps = c.GetParameters();
                if (ps.Length < args.Length)
                {
                    continue;
                }
                object[] full = new object[ps.Length];
                Array.Copy(args, full, args.Length);
                bool ok = true;
                for (int i = args.Length; i < ps.Length; i++)
                {
                    if (ps[i].DefaultValue != DBNull.Value)
                    {
                        full[i] = ps[i].DefaultValue;
                    }
                    else if (ps[i].ParameterType.IsValueType)
                    {
                        full[i] = Activator.CreateInstance(ps[i].ParameterType);
                    }
                    else
                    {
                        ok = false;
                        break;
                    }
                }
                if (!ok)
                {
                    continue;
                }
                try
                {
                    return c.Invoke(full);
                }
                catch (ArgumentException)
                {
                    // Wrong overload for these argument types; try the next.
                }
            }
            throw new MissingMethodException(t.FullName
                + " has no constructor taking " + args.Length + " argument(s)");
        }

        static Assembly game;
        static bool failed;
        // The menu instance already extended, so a menu is not decorated twice.
        // Compared by reference: Celeste builds a fresh TextMenu each time the
        // options screen opens, and each one needs its own entries.
        static object lastMenu;
        static PropertyInfo sceneProperty;
        static Type textMenuType, levelType;
        static FieldInfo levelPaused;
        static bool sceneMembersResolved;

        /// Called periodically. Cheap and never throws: a settings menu is not
        /// worth crashing a game over.
        public static void Tick(Assembly gameAssembly)
        {
            if (failed)
            {
                return;
            }
            try
            {
                if (game == null)
                {
                    game = gameAssembly;
                }
                // Safe point for the button-assignment fix: this runs from
                // SwapBuffers on the main thread, between frames, with the engine
                // idle -- not from inside a content load, which is what crashed
                // when it was attempted there.
                ButtonAssign.Apply(game);

                object menu = FindOpenOptionsMenu();

                // Only the options page, never the pause root -- see
                // LooksLikeOptionsMenu. Checked before the lastMenu comparison so a
                // pause root does not become "the menu we already handled" and mask
                // the options page that opens next.
                if (menu != null && !LooksLikeOptionsMenu(menu, DialogClean()))
                {
                    return;
                }
                if (menu == null || ReferenceEquals(menu, lastMenu))
                {
                    return;
                }
                lastMenu = menu;
                Inject(menu);
            }
            catch (Exception e)
            {
                // Once. A per-tick exception log would be its own performance bug.
                failed = true;
                Console.WriteLine("[gfxmenu] disabled after: " + e.GetType().Name
                                  + ": " + e.Message);
            }
        }

        /// The TextMenu belonging to the options screen, or null.
        static object FindOpenOptionsMenu()
        {
            if (!sceneMembersResolved)
            {
                sceneMembersResolved = true;
                Type engine = game.GetType("Monocle.Engine");
                sceneProperty = engine == null ? null : engine.GetProperty("Scene",
                    BindingFlags.Public | BindingFlags.Static);
                textMenuType = game.GetType("Celeste.TextMenu");
                levelType = game.GetType("Celeste.Level");
                levelPaused = levelType == null ? null : levelType.GetField("Paused");
            }
            object scene = sceneProperty == null ? null : sceneProperty.GetValue(null, null);
            if (scene == null || textMenuType == null)
            {
                return null;
            }

            // Vanilla Level.Options always pauses first. Large gameplay rooms
            // therefore need no entity scan just to discover there is no menu.
            if (scene.GetType() == levelType && levelPaused != null &&
                levelPaused.FieldType == typeof(bool) && !(bool) levelPaused.GetValue(scene))
            {
                return null;
            }

            // Both places a TextMenu lives: the Overworld's options page holds one
            // in a field, and the pause menu adds it to the Level as an entity.
            foreach (FieldInfo f in scene.GetType().GetFields(
                         BindingFlags.Public | BindingFlags.NonPublic
                         | BindingFlags.Instance))
            {
                if (!textMenuType.IsAssignableFrom(f.FieldType))
                {
                    continue;
                }
                object v = f.GetValue(scene);
                if (v != null)
                {
                    return v;
                }
            }

            // Pause menu: walk the scene's entity list for a TextMenu.
            PropertyInfo entitiesProp = scene.GetType().GetProperty("Entities");
            object entities = entitiesProp != null
                ? entitiesProp.GetValue(scene, null) : null;
            if (entities is IEnumerable list)
            {
                foreach (object e in list)
                {
                    if (e != null && textMenuType.IsInstanceOfType(e))
                    {
                        return e;
                    }
                }
            }
            return null;
        }

        /// Dialog keys for options that cannot mean anything on a Vita.
        ///
        /// Celeste already hides these three behind `if (!Celeste.IsGGP)` -- it has
        /// the same problem on Stadia -- but IsGGP is a plain static FIELD, and it
        /// is also consulted by UserIO (save I/O), Settings, GameLoader and the
        /// button-config UI. Forcing it would change save behaviour to buy a tidier
        /// menu, which is not a trade worth making, so the items are removed
        /// individually instead.
        ///
        /// VSync is deliberately NOT here: it sits in the same block in Celeste's
        /// code but the GXM driver genuinely honours it, so it stays.
        static readonly string[] HideKeys = new string[]
        {
            "options_fullscreen",   // no window to make fullscreen
            "options_window",       // the panel is 960x544, full stop
            "OPTIONS_VIEWPORT_PC",  // TV overscan adjustment; the screen is built in
        };

        /// Drop options that do not apply to this hardware.
        ///
        /// Matched by resolved label rather than by index or order, because the
        /// menu's contents differ by platform and language and an index would
        /// quietly remove the wrong row.
        /// Resolve a Dialog key to the string Celeste would actually display.
        ///
        /// Factored out of HideInapplicable because identifying WHICH menu is open now
        /// needs the same thing. Returns null on any failure -- a missing key must leave
        /// the menu untouched rather than throw inside a game update.
        static string CleanKey(MethodInfo clean, string key)
        {
            if (clean == null || key == null)
            {
                return null;
            }
            try
            {
                ParameterInfo[] ps = clean.GetParameters();
                object[] args = ps.Length == 1
                    ? new object[] { key }
                    : new object[] { key, null };
                return clean.Invoke(null, args) as string;
            }
            catch (Exception)
            {
                return null;
            }
        }

        static MethodInfo DialogClean()
        {
            Type dialog = game.GetType("Celeste.Dialog");
            MethodInfo clean = dialog != null
                ? dialog.GetMethod("Clean",
                      new Type[] { typeof(string), game.GetType("Celeste.Language") })
                : null;
            if (clean == null && dialog != null)
            {
                clean = dialog.GetMethod("Clean");
            }
            return clean;
        }

        /// Labels that only Celeste's OPTIONS menu carries.
        ///
        /// WHY THIS CHECK EXISTS. FindOpenOptionsMenu returns the first TextMenu in the
        /// scene, and in a level the PAUSE ROOT -- Resume / Retry / Options / Save and
        /// Quit -- is itself a TextMenu that gets added to the Level as an entity. So the
        /// graphics rows were being injected into the pause root as well as into the
        /// options page, which is not where they belong.
        ///
        /// Matching on content rather than on type or position, for the same reason the
        /// rest of this file does: the pause root and the options page are both plain
        /// TextMenus, the options page is built in several different places depending on
        /// whether it was opened from the title screen or from pause, and item order
        /// differs by platform and language. What does not vary is that the options page
        /// has the volume sliders and the pause root does not.
        static readonly string[] OptionsMarkerKeys = new string[]
        {
            "options_music",
            "options_sfx",
            "options_language",
        };

        static bool LooksLikeOptionsMenu(object menu, MethodInfo clean)
        {
            FieldInfo itemsField = menu.GetType().GetField("items",
                BindingFlags.NonPublic | BindingFlags.Instance);
            if (itemsField == null || !(itemsField.GetValue(menu) is IList items))
            {
                return false;
            }
            foreach (string key in OptionsMarkerKeys)
            {
                string label = CleanKey(clean, key);
                if (string.IsNullOrEmpty(label))
                {
                    continue;
                }
                foreach (object it in items)
                {
                    if (it == null)
                    {
                        continue;
                    }
                    FieldInfo lf = it.GetType().GetField("Label");
                    string have = lf != null ? lf.GetValue(it) as string : null;
                    if (have != null && have == label)
                    {
                        return true;
                    }
                }
            }
            return false;
        }

        static void HideInapplicable(object menu)
        {
            MethodInfo clean = DialogClean();
            if (clean == null)
            {
                return;
            }

            FieldInfo itemsField = menu.GetType().GetField("items",
                BindingFlags.NonPublic | BindingFlags.Instance);
            if (itemsField == null)
            {
                return;
            }
            if (!(itemsField.GetValue(menu) is IList items))
            {
                return;
            }

            int removed = 0;
            foreach (string key in HideKeys)
            {
                string label = CleanKey(clean, key);

                if (string.IsNullOrEmpty(label))
                {
                    continue;
                }
                for (int i = items.Count - 1; i >= 0; i--)
                {
                    object it = items[i];
                    if (it == null)
                    {
                        continue;
                    }
                    FieldInfo lf = it.GetType().GetField("Label");
                    string have = lf != null ? lf.GetValue(it) as string : null;
                    if (have != null && have == label)
                    {
                        items.RemoveAt(i);
                        removed++;
                    }
                }
            }

            if (removed > 0)
            {
                MethodInfo recalc = menu.GetType().GetMethod("RecalculateSize");
                if (recalc != null)
                {
                    recalc.Invoke(menu, null);
                }
                Console.WriteLine("[gfxmenu] hid " + removed
                                  + " option(s) that do not apply to this hardware");
            }
        }

        static void Inject(object menu)
        {
            Type textMenu = game.GetType("Celeste.TextMenu");
            Type subHeader = game.GetType("Celeste.TextMenu+SubHeader");
            Type onOff = game.GetType("Celeste.TextMenu+OnOff");
            Type slider = game.GetType("Celeste.TextMenu+Slider");
            Type item = game.GetType("Celeste.TextMenu+Item");
            if (textMenu == null || subHeader == null || onOff == null
                || slider == null || item == null)
            {
                Console.WriteLine("[gfxmenu] Celeste.TextMenu nested types not "
                                  + "found; menu not injected");
                failed = true;
                return;
            }

            MethodInfo add = textMenu.GetMethod("Add", new Type[] { item });
            if (add == null)
            {
                failed = true;
                return;
            }

            HideInapplicable(menu);

            add.Invoke(menu, new object[] {
                New(subHeader, "VITA GRAPHICS")
            });

            // The preset row drives the rest, so it goes first.
            {
                int cur = GetPreset();
                if (cur < 0 || cur >= Presets.Length) { cur = 1; }
                Func<int, string> naming = delegate(int i)
                {
                    return Presets[Math.Max(0, Math.Min(Presets.Length - 1, i))].Name;
                };
                object o = New(slider, "Quality Preset", naming, 0,
                               Presets.Length - 1, cur);
                MethodInfo change = slider.GetMethod("Change");
                if (change != null)
                {
                    Action<int> handler = delegate(int i) { ApplyPreset(i); };
                    o = change.Invoke(o, new object[] { handler });
                }
                add.Invoke(menu, new object[] { o });
            }

            itemBloom     = AddToggle(menu, add, onOff, "Bloom", "bloom");
            itemLighting  = AddToggle(menu, add, onOff, "Lighting", "lighting");
            itemBackdrops = AddToggle(menu, add, onOff, "Backdrops", "backdrops");

            // Detail stays adjustable under every quality preset.
            AddToggle(menu, add, onOff, "Detail", "detail");

            itemLightRes  = AddScale(menu, add, slider, "Lighting Res", "light");
            itemBloomRes  = AddScale(menu, add, slider, "Bloom Res", "bloom");

            // Reflect the saved preset: greys the manual rows out when a preset is
            // in force, and leaves them editable on Custom. Applied AFTER the rows
            // exist, since it writes to them.
            {
                int cur = GetPreset();
                if (cur < 0 || cur >= Presets.Length) { cur = 1; }
                bool custom = cur == CustomIndex;
                SetItemDisabled(itemBloom, !custom);
                SetItemDisabled(itemLighting, !custom);
                SetItemDisabled(itemBackdrops, !custom);
                SetItemDisabled(itemLightRes, !custom);
                SetItemDisabled(itemBloomRes, !custom);
            }

            Console.WriteLine("[gfxmenu] injected preset + 6 options into the "
                              + "settings menu (preset " + GetPreset() + ")");
        }

        static object AddToggle(object menu, MethodInfo add, Type onOff,
                              string label, string key)
        {
            object o = New(onOff, label, GetEffect(key) != 0);
            // .Change(Action<bool>) returns the item for chaining; the delegate is
            // BCL-typed, so it can be built from a method here.
            MethodInfo change = onOff.GetMethod("Change");
            if (change != null)
            {
                Action<bool> handler = delegate(bool on)
                {
                    SetEffect(key, on ? 1 : 0);
                    SaveSettings();
                };
                // Preset-owned rows are disabled outside Custom.
                o = change.Invoke(o, new object[] { handler });
            }
            add.Invoke(menu, new object[] { o });
            return o;
        }

        static readonly int[] Steps = new int[] { 50, 75, 100 };

        // ---------------------------------------------------------------- presets

        /// A preset is a row of measured settings, not a taste.
        ///
        /// Measured on hardware, clocks pinned. READ THE CONDITIONS BEFORE QUOTING
        /// THESE: they are unvsynced, in the PROLOGUE, which is close to the lightest
        /// scene in the game. They rank the presets against each other; they do not
        /// predict what a real chapter runs at. A player on Performance reported 30 fps
        /// in Old Site, and that is not a contradiction of the 46.7 below -- it is a
        /// different scene, with vsync, and the figures were never comparable.
        ///
        ///   Performance  bloom and lighting off          46.7 fps
        ///   Balanced     all on, 50% light/bloom res     36.4 fps
        ///   Quality      all on, full resolution         32.2 fps
        ///
        /// Backdrops are ON in every preset INCLUDING Performance, because cutting
        /// them measured 18.7 fps against an 18.8 control -- it costs the parallax
        /// scenery and buys nothing. Displacement is likewise always on: cutting it
        /// removes Celeste's neutral clear of the displacement buffer and shifts the
        /// whole screen, which is a bug rather than a quality trade.
        struct Preset
        {
            public string Name;
            public bool Bloom, Lighting, Backdrops;
            public int LightScale, BloomScale;
        }

        static readonly Preset[] Presets = new Preset[]
        {
            new Preset { Name = "Performance", Bloom = false, Lighting = false,
                         Backdrops = true,  LightScale = 50,  BloomScale = 50 },
            new Preset { Name = "Balanced",    Bloom = true,  Lighting = true,
                         Backdrops = true,  LightScale = 50,  BloomScale = 50 },
            new Preset { Name = "Quality",     Bloom = true,  Lighting = true,
                         Backdrops = true,  LightScale = 100, BloomScale = 100 },
            new Preset { Name = "Custom",      Bloom = true,  Lighting = true,
                         Backdrops = true,  LightScale = 50,  BloomScale = 50 },
        };

        const int CustomIndex = 3;

        // The manual rows, so a preset can update and disable them.
        static object itemBloom, itemLighting, itemBackdrops, itemLightRes, itemBloomRes;

        static void SetItemIndex(object item, int index)
        {
            if (item == null) { return; }
            FieldInfo f = item.GetType().GetField("Index");
            if (f != null) { f.SetValue(item, index); }
        }

        static void SetItemDisabled(object item, bool disabled)
        {
            if (item == null) { return; }
            FieldInfo f = item.GetType().GetField("Disabled");
            if (f != null) { f.SetValue(item, disabled); }
        }

        /// Push a preset's values into the runtime and into what the menu shows.
        ///
        /// The rows have to be updated as well as the settings: leaving them showing
        /// their old values while the game renders the preset's would be a menu that
        /// lies about the state of the game.
        static void ApplyPreset(int index)
        {
            bool custom = index == CustomIndex;
            Preset p = Presets[Math.Max(0, Math.Min(Presets.Length - 1, index))];

            if (!custom)
            {
                SetEffect("bloom", p.Bloom ? 1 : 0);
                SetEffect("lighting", p.Lighting ? 1 : 0);
                SetEffect("backdrops", p.Backdrops ? 1 : 0);
                SetScale("light", p.LightScale);
                SetScale("bloom", p.BloomScale);

                SetItemIndex(itemBloom, p.Bloom ? 1 : 0);
                SetItemIndex(itemLighting, p.Lighting ? 1 : 0);
                SetItemIndex(itemBackdrops, p.Backdrops ? 1 : 0);
                SetItemIndex(itemLightRes, StepIndex(p.LightScale));
                SetItemIndex(itemBloomRes, StepIndex(p.BloomScale));
            }

            // Greyed out unless Custom: a preset that silently let itself be edited
            // would stop describing what is running.
            SetItemDisabled(itemBloom, !custom);
            SetItemDisabled(itemLighting, !custom);
            SetItemDisabled(itemBackdrops, !custom);
            SetItemDisabled(itemLightRes, !custom);
            SetItemDisabled(itemBloomRes, !custom);

            SetPreset(index);
            SaveSettings();
        }

        static int StepIndex(int pct)
        {
            int i = Array.IndexOf(Steps, pct);
            return i < 0 ? Steps.Length - 1 : i;
        }



        static object AddScale(object menu, MethodInfo add, Type slider,
                             string label, string key)
        {
            int current = GetScale(key);
            int index = Array.IndexOf(Steps, current);
            if (index < 0)
            {
                index = Steps.Length - 1;
            }

            Func<int, string> naming = delegate(int i)
            {
                int pct = Steps[Math.Max(0, Math.Min(Steps.Length - 1, i))];
                return pct == 100 ? "100%" : (pct + "% (on reload)");
            };

            object o = New(slider, label, naming, 0, Steps.Length - 1, index);
            MethodInfo change = slider.GetMethod("Change");
            if (change != null)
            {
                Action<int> handler = delegate(int i)
                {
                    SetScale(key, Steps[Math.Max(0, Math.Min(Steps.Length - 1, i))]);
                    SaveSettings();
                };
                o = change.Invoke(o, new object[] { handler });
            }
            add.Invoke(menu, new object[] { o });
            return o;
        }
    }
}
