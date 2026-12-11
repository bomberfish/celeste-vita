// Front touchscreen as a menu pointer: tap an item to select it, tap it again to activate
// it, drag vertically to scroll a menu, swipe horizontally to run along the mountain
// chapter map.
//
// WHY THE GAME'S OWN METHODS AND NOT INJECTED BUTTON PRESSES. The first version pushed a
// buffered press into Celeste's menu VirtualButtons (Input.MenuUp/MenuDown/MenuConfirm).
// That was measured on hardware and does not work: the log line
//
//     [touch] injected MenuConfirm: bufferCounter=0.08 Pressed=True
//
// says the injection itself lands, and yet nothing moved. The reason is timing. This tick
// runs from the GXM present callback, i.e. AFTER the game's Update for the frame, and
// Monocle's Input.Update runs at the start of the next one and clears bufferCounter when no
// physical button is held -- so the press is wiped before any menu reads it. Rather than
// fight that, every gesture calls the method the game's own Update would have called:
// TextMenu.MoveSelection, Item.ConfirmPressed/OnPressed, MenuButton.Selected/Confirm, and
// for the chapter map a replica of OuiChapterSelect.Update's step INCLUDING its unlock
// guard, so touch can never reach a chapter the save has not unlocked.
//
// THE COORDINATE MAPPING. Menus live in Celeste's 1920x1080 HUD space; the pointer reports
// window pixels (measured: a first contact at x=419 y=276, inside 960x544). Monocle's
// Engine keeps the letterbox in Engine.Viewport, so that is read by reflection and used
// directly. If it cannot be read, the fallback is the arithmetic Engine.UpdateView does for
// this window -- 1920x1080 into 960x544 at 16:9 is a 960x540 viewport with a 2px bar top
// and bottom -- and which path was taken is logged, so a wrong mapping is visible rather
// than silently skewing every tap.
//
// ONE-TAP ACTIVATION. A tap selects the item under the finger AND activates it. The first
// version made that two taps out of a worry about mistaps, which was unfounded: Celeste
// already guards everything that actually costs you something. "Restart Chapter" and
// "Return to Map" both route through Level.GiveUp, which opens its own titled confirm
// submenu; deleting a save is OuiFileSelectSlot.OnDeleteSelected, which only enters a
// `deleting` state that needs a second confirm; "Save & Quit" saves, which is the safe exit
// rather than a destructive one. So the second tap was buying nothing and costing every
// interaction.
//
// WHY REFLECTION. The port may not reference Celeste.exe or FNA.dll. Everything is looked
// up once and cached; this runs every frame on a CPU-bound port.
//
// Marker-gated: ux0:data/Celeste/no-touch-menu.txt disables it without a rebuild, because
// an input layer that misfires is worse than no input layer.

using System;
using System.Collections;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;

namespace CelesteVita
{
    public static class TouchMenu
    {
        // --- tuning ---------------------------------------------------------------------
        // Deltas are in WINDOW pixels (mapping-independent); hit tests are in HUD pixels.
        const int SwipeStepPx = 90;    // horizontal travel per chapter step
        const int ScrollStepPx = 34;   // vertical travel per menu-selection step
        const int TapSlopPx = 12;      // movement below this still counts as a tap
        const int TapMaxFrames = 20;   // a touch longer than this is a drag, not a tap
        const int AxisLockPx = 10;     // travel before the gesture commits to an axis
        const float IconHitPx = 76f;   // HUD radius around a chapter icon (HoverSize/2 + 4)
        const float ItemPadPx = 6f;    // HUD slop added around a menu item's own height
        const float ButtonHitWidthPx = 500f;  // HUD half-width accepted around a MenuButton
        const float SlotHitHalfPx = 150f;     // save-file slots are 300 tall, pitch 310
        const float SlotHitWidthPx = 560f;
        const int SlotScrollStepPx = 70;      // save slots are a coarser list than a TextMenu
        const int ControlsEveryFrames = 120;

        static bool s_off, s_checked, s_broken;

        // Cached reflection
        static MethodInfo s_mouseGetState;
        static Func<bool> s_mouseDown;
        static PropertyInfo s_mouseX, s_mouseY, s_mouseLeft;
        static object s_mousePressed;
        static Type s_input, s_textMenu, s_oui, s_menuButton, s_engine, s_fileSelect;
        static PropertyInfo s_engineScene;
        static PropertyInfo s_engineViewport;
        static FieldInfo s_engineViewportF;
        static float s_hudW = 1920f, s_hudH = 1080f;
        static bool s_mapLogged;

        // Gesture state
        static bool s_down;
        static int s_x0, s_y0, s_lastX, s_lastY, s_frames;
        static int s_swipeAccum, s_scrollAccum;
        static bool s_moved;
        static int s_axis;              // 0 undecided, 1 horizontal, 2 vertical
        static int s_iconTarget = -1;   // chapter the last tap asked for, walked one step/frame
        static bool s_enterOnArrival;   // and open it once the walk gets there
        static int s_ticks;

        public static void Tick(Assembly game)
        {
            VitaLifecycle.Tick(game);
            DebugScene.Tick(game);
            DecorativeBudget.Tick(game);
            if (s_broken) return;
            if (!s_checked)
            {
                s_checked = true;
                try { s_off = File.Exists("ux0:data/Celeste/no-touch-menu.txt"); }
                catch { s_off = false; }
                if (s_off)
                    Console.WriteLine("[touch] no-touch-menu.txt present; touch navigation off");
            }

            // Piggy-backed here rather than given its own native invoke: this is the only
            // managed method the runtime already calls every frame. Self-gated, and cheap
            // in the common case where there is nothing to correct.
            if (s_ticks++ % ControlsEveryFrames == 0) VitaControls.Ensure(game);

            if (s_off) return;

            try { Step(game); }
            catch (Exception e)
            {
                // One report, then stay quiet: this runs every frame and a per-frame
                // exception log would bury the rest of the log within seconds.
                s_broken = true;
                Console.WriteLine("[touch] disabled after: " + e.GetType().Name + ": " + e.Message);
            }
        }

        static bool Resolve(Assembly game)
        {
            if (s_mouseGetState != null) return true;

            // FNA's Mouse is in the same assembly set the game loaded; find it by name
            // rather than by assuming which assembly.
            Type mouse = null;
            foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
            {
                mouse = a.GetType("Microsoft.Xna.Framework.Input.Mouse", false);
                if (mouse != null) break;
            }
            if (mouse == null) { Console.WriteLine("[touch] no FNA Mouse type"); return false; }
            s_mouseGetState = mouse.GetMethod("GetState", Type.EmptyTypes);
            if (s_mouseGetState == null) { Console.WriteLine("[touch] Mouse.GetState missing"); return false; }

            Type st = s_mouseGetState.ReturnType;
            s_mouseX = st.GetProperty("X");
            s_mouseY = st.GetProperty("Y");
            s_mouseLeft = st.GetProperty("LeftButton");
            s_mousePressed = Enum.Parse(s_mouseLeft.PropertyType, "Pressed");
            // Keep the idle input check unboxed; it runs on every gameplay frame.
            s_mouseDown = Expression.Lambda<Func<bool>>(
                Expression.Equal(
                    Expression.Property(Expression.Call(s_mouseGetState), s_mouseLeft),
                    Expression.Constant(s_mousePressed, s_mouseLeft.PropertyType))).Compile();

            // Search EVERY loaded assembly, not just the game one: Monocle is not
            // necessarily inside Celeste.exe. (An earlier run reported textMenu=False for a
            // different reason -- TextMenu is Celeste.TextMenu, not Monocle.TextMenu.)
            foreach (Assembly a in AppDomain.CurrentDomain.GetAssemblies())
            {
                if (s_textMenu == null) s_textMenu = a.GetType("Celeste.TextMenu", false);
                if (s_engine == null) s_engine = a.GetType("Monocle.Engine", false);
                if (s_input == null) s_input = a.GetType("Celeste.Input", false);
                if (s_oui == null) s_oui = a.GetType("Celeste.OuiChapterSelect", false);
                if (s_menuButton == null) s_menuButton = a.GetType("Celeste.MenuButton", false);
                if (s_fileSelect == null) s_fileSelect = a.GetType("Celeste.OuiFileSelect", false);
            }
            if (s_engine != null)
            {
                s_engineScene = s_engine.GetProperty("Scene", BindingFlags.Public | BindingFlags.Static);
                s_engineViewport = s_engine.GetProperty("Viewport", BindingFlags.Public | BindingFlags.Static);
                s_engineViewportF = s_engine.GetField("Viewport", BindingFlags.Public | BindingFlags.Static);
                // Engine.Width/Height are the HUD space menus are laid out in (1920x1080).
                float w = StaticFloat(s_engine, "Width"), h = StaticFloat(s_engine, "Height");
                if (w > 0f && h > 0f) { s_hudW = w; s_hudH = h; }
            }
            if (s_input == null) { Console.WriteLine("[touch] Celeste.Input missing"); return false; }

            Console.WriteLine("[touch] resolved: hud=" + (int)s_hudW + "x" + (int)s_hudH
                + " textMenu=" + (s_textMenu != null)
                + " chapterSelect=" + (s_oui != null)
                + " menuButton=" + (s_menuButton != null)
                + " fileSelect=" + (s_fileSelect != null)
                + " viewport=" + (s_engineViewport != null || s_engineViewportF != null));
            return true;
        }

        static float StaticFloat(Type t, string name)
        {
            try
            {
                PropertyInfo p = t.GetProperty(name, BindingFlags.Public | BindingFlags.Static);
                object v = p != null ? p.GetValue(null, null) : null;
                if (v == null)
                {
                    FieldInfo f = t.GetField(name, BindingFlags.Public | BindingFlags.Static);
                    v = f != null ? f.GetValue(null) : null;
                }
                if (v is int) return (int)v;
                if (v is float) return (float)v;
            }
            catch { }
            return 0f;
        }

        static int MemberInt(object o, string name)
        {
            Type t = o.GetType();
            PropertyInfo p = t.GetProperty(name);
            if (p != null) { object v = p.GetValue(o, null); if (v is int) return (int)v; }
            FieldInfo f = t.GetField(name);
            if (f != null) { object v = f.GetValue(o); if (v is int) return (int)v; }
            return -1;
        }

        // --- window -> HUD --------------------------------------------------------------

        /// Map a pointer position in window pixels to Celeste's 1920x1080 HUD space.
        static void ToHud(int wx, int wy, out float hx, out float hy)
        {
            int vx = 0, vy = 2, vw = 960, vh = 540;   // the measured fallback, see header
            bool fromEngine = false;
            object vp = null;
            try
            {
                if (s_engineViewport != null) vp = s_engineViewport.GetValue(null, null);
                else if (s_engineViewportF != null) vp = s_engineViewportF.GetValue(null);
            }
            catch { }
            if (vp != null)
            {
                int x = MemberInt(vp, "X"), y = MemberInt(vp, "Y");
                int w = MemberInt(vp, "Width"), h = MemberInt(vp, "Height");
                if (w > 0 && h > 0) { vx = x > 0 ? x : 0; vy = y > 0 ? y : 0; vw = w; vh = h; fromEngine = true; }
            }
            hx = (wx - vx) * (s_hudW / vw);
            hy = (wy - vy) * (s_hudH / vh);

            if (!s_mapLogged)
            {
                s_mapLogged = true;
                Console.WriteLine("[touch] mapping " + (fromEngine ? "from Engine.Viewport" : "from the measured fallback")
                    + ": window " + wx + "," + wy + " -> viewport " + vw + "x" + vh + "+" + vx + "+" + vy
                    + " -> hud " + (int)hx + "," + (int)hy);
            }
        }

        // --- scene lookup ---------------------------------------------------------------

        static IEnumerable SceneEntities()
        {
            if (s_engineScene == null) return null;
            object scene = s_engineScene.GetValue(null, null);
            if (scene == null) return null;
            PropertyInfo ents = scene.GetType().GetProperty("Entities");
            if (ents == null) return null;
            return ents.GetValue(scene, null) as IEnumerable;
        }

        static bool TrueMember(object o, string name, bool missing)
        {
            Type t = o.GetType();
            FieldInfo f = t.GetField(name);
            if (f != null) { object v = f.GetValue(o); return (v is bool) ? (bool)v : missing; }
            PropertyInfo p = t.GetProperty(name);
            if (p != null) { object v = p.GetValue(o, null); return (v is bool) ? (bool)v : missing; }
            return missing;
        }

        static bool Vec2(object owner, string name, out float x, out float y)
        {
            x = 0f; y = 0f;
            try
            {
                Type t = owner.GetType();
                FieldInfo f = t.GetField(name);
                object v = f != null ? f.GetValue(owner) : null;
                if (v == null)
                {
                    PropertyInfo p = t.GetProperty(name);
                    v = p != null ? p.GetValue(owner, null) : null;
                }
                if (v == null) return false;
                FieldInfo fx = v.GetType().GetField("X"), fy = v.GetType().GetField("Y");
                if (fx == null || fy == null) return false;
                x = (float)fx.GetValue(v); y = (float)fy.GetValue(v);
                return true;
            }
            catch { return false; }
        }

        static object Priv(object o, string name)
        {
            try
            {
                FieldInfo f = o.GetType().GetField(name, BindingFlags.Instance | BindingFlags.NonPublic);
                return f != null ? f.GetValue(o) : null;
            }
            catch { return null; }
        }

        static bool PrivBool(object o, string name)
        {
            object v = Priv(o, name);
            return (v is bool) && (bool)v;
        }

        static float PrivFloat(object o, string name)
        {
            object v = Priv(o, name);
            return (v is float) ? (float)v : 0f;
        }

        static float FloatMember(object o, string name)
        {
            try
            {
                Type t = o.GetType();
                PropertyInfo p = t.GetProperty(name);
                if (p != null) { object v = p.GetValue(o, null); if (v is float) return (float)v; }
                FieldInfo f = t.GetField(name);
                if (f != null) { object v = f.GetValue(o); if (v is float) return (float)v; }
            }
            catch { }
            return 0f;
        }

        // --- TextMenu -------------------------------------------------------------------

        /// The focused TextMenu in the current scene, or null.
        static object FindMenu()
        {
            if (s_textMenu == null) return null;
            IEnumerable e = SceneEntities();
            if (e == null) return null;
            foreach (object o in e)
            {
                if (o == null || !s_textMenu.IsInstanceOfType(o)) continue;
                if (!TrueMember(o, "Focused", true)) continue;
                return o;
            }
            return null;
        }

        static IList MenuItems(object menu)
        {
            FieldInfo f = s_textMenu.GetField("items", BindingFlags.Instance | BindingFlags.NonPublic);
            return f != null ? f.GetValue(menu) as IList : null;
        }

        /// Move the focused menu's selection by one, via TextMenu's own MoveSelection so the
        /// wiggle, the rollover sound, the wrapping and the hoverable-item rules are the
        /// game's rather than mine.
        static void MoveMenu(int dir)
        {
            object menu = FindMenu();
            if (menu == null) return;
            MoveMenuOn(menu, dir);
        }

        static void MoveMenuOn(object menu, int dir)
        {
            MethodInfo mv = s_textMenu.GetMethod("MoveSelection", new Type[] { typeof(int), typeof(bool) });
            if (mv == null) return;
            try { mv.Invoke(menu, new object[] { dir, true }); } catch { }
        }

        /// Activate the focused menu's current item exactly as TextMenu.Update does on
        /// MenuConfirm: ConfirmPressed() first (that is what plays the item's own
        /// ConfirmSfx and moves a slider), then OnPressed.
        static void ConfirmMenuOn(object menu)
        {
            PropertyInfo cur = s_textMenu.GetProperty("Current");
            object item = cur != null ? cur.GetValue(menu, null) : null;
            if (item == null) return;
            MethodInfo cp = item.GetType().GetMethod("ConfirmPressed", Type.EmptyTypes);
            if (cp != null) { try { cp.Invoke(item, null); } catch { } }
            FieldInfo op = item.GetType().GetField("OnPressed");
            Action act = op != null ? op.GetValue(item) as Action : null;
            if (act != null) { try { act(); } catch { } }
        }

        /// Nudge the current item left or right, as MenuLeft/MenuRight would. This is what
        /// makes sliders (volume, variants) usable by touch.
        static void NudgeMenu(object menu, int dir)
        {
            PropertyInfo cur = s_textMenu.GetProperty("Current");
            object item = cur != null ? cur.GetValue(menu, null) : null;
            if (item == null) return;
            MethodInfo m = item.GetType().GetMethod(dir > 0 ? "RightPressed" : "LeftPressed", Type.EmptyTypes);
            if (m != null) { try { m.Invoke(item, null); } catch { } }
        }

        /// Which menu item is under a HUD point, or -1.
        ///
        /// Geometry copied from TextMenu.Render: the list starts at
        /// Position - Justify * (Width, Height) and each visible item occupies its own
        /// Height() followed by ItemSpacing.
        static int HitMenuItem(object menu, float hx, float hy)
        {
            IList items = MenuItems(menu);
            if (items == null || items.Count == 0) return -1;
            float px, py;
            if (!Vec2(menu, "Position", out px, out py)) return -1;
            float jx, jy;
            if (!Vec2(menu, "Justify", out jx, out jy)) { jx = 0f; jy = 0f; }
            float width = FloatMember(menu, "Width"), height = FloatMember(menu, "Height");
            float spacing = FloatMember(menu, "ItemSpacing");
            float startX = px - jx * width, startY = py - jy * height;

            // Horizontally: anywhere on the row, widened well past the text. A menu is
            // modal, so a tap on its row is unambiguous, and a wide target is the whole
            // point of touch.
            if (hx < startX - 200f || hx > startX + width + 200f) return -1;

            float y = startY;
            for (int i = 0; i < items.Count; i++)
            {
                object item = items[i];
                if (item == null) continue;
                if (!TrueMember(item, "Visible", true)) continue;
                float ih = 0f;
                MethodInfo hm = item.GetType().GetMethod("Height", Type.EmptyTypes);
                if (hm != null) { object v = hm.Invoke(item, null); if (v is float) ih = (float)v; }
                if (hy >= y - ItemPadPx && hy <= y + ih + ItemPadPx)
                    return TrueMember(item, "Hoverable", true) ? i : -1;
                y += ih + spacing;
            }
            return -1;
        }

        /// Select a specific index the way the game would reach it: repeated MoveSelection,
        /// so OnEnter/OnLeave fire and unhoverable items are skipped rather than landed on.
        static void SelectMenuIndex(object menu, int index)
        {
            FieldInfo selF = s_textMenu.GetField("Selection");
            if (selF == null) return;
            object sv = selF.GetValue(menu);
            if (!(sv is int)) return;
            int sel = (int)sv;
            IList items = MenuItems(menu);
            int guard = items != null ? items.Count + 1 : 32;
            int dir = index > sel ? 1 : -1;
            while (sel != index && guard-- > 0)
            {
                MoveMenuOn(menu, dir);
                object nv = selF.GetValue(menu);
                int next = (nv is int) ? (int)nv : sel;
                if (next == sel) break;      // clamped: cannot get any closer
                sel = next;
            }
        }

        // --- main menu (MenuButton) -----------------------------------------------------

        /// The MenuButton under a HUD point, or null.
        ///
        /// WHY THIS CHECKS THE OWNING OUI. The Overworld keeps EVERY Oui alive in the scene
        /// at once and merely tweens the inactive ones off to the side, so the main menu's
        /// buttons are still present while the file-select is on screen. The first version
        /// matched on the row and ignored X entirely, so a tap on the SECOND SAVE FILE
        /// landed on the main menu's third button -- which, with debug mode on, is PICO-8 --
        /// and launched it. MenuButton.Update gates on `oui.Selected && oui.Focused` before
        /// it will act on a press, so gate on exactly the same thing, and require the tap to
        /// be near the button horizontally as well.
        static object HitMenuButton(float hx, float hy)
        {
            if (s_menuButton == null) return null;
            IEnumerable e = SceneEntities();
            if (e == null) return null;
            FieldInfo ouiF = s_menuButton.GetField("oui", BindingFlags.Instance | BindingFlags.NonPublic);
            object best = null;
            float bestDist = float.MaxValue;
            foreach (object o in e)
            {
                if (o == null || !s_menuButton.IsInstanceOfType(o)) continue;
                object owner = ouiF != null ? ouiF.GetValue(o) : null;
                if (owner == null) continue;
                if (!TrueMember(owner, "Selected", false)) continue;
                if (!TrueMember(owner, "Focused", false)) continue;
                float bx, by;
                if (!Vec2(o, "Position", out bx, out by)) continue;
                if (Math.Abs(hx - bx) > ButtonHitWidthPx) continue;
                float h = FloatMember(o, "ButtonHeight");
                if (h <= 0f) h = 80f;
                float d = Math.Abs(hy - by);
                if (d <= h * 0.5f + 20f && d < bestDist) { bestDist = d; best = o; }
            }
            return best;
        }

        // --- file select ----------------------------------------------------------------

        static object FindFileSelect()
        {
            if (s_fileSelect == null) return null;
            IEnumerable e = SceneEntities();
            if (e == null) return null;
            foreach (object o in e)
            {
                if (o == null || !s_fileSelect.IsInstanceOfType(o)) continue;
                if (!TrueMember(o, "Selected", false)) return null;
                if (!TrueMember(o, "Focused", false)) return null;
                return o;
            }
            return null;
        }

        /// Tap the save-file screen: a closed slot to open it, or one of an open slot's own
        /// buttons (Begin / Assist Mode / Rename / Delete). Returns true if the tap was
        /// consumed, so nothing downstream sees it.
        ///
        /// Slot geometry is OuiFileSelectSlot's own: IdlePosition is (960, 540 + 310*(slot-1))
        /// and a slot is 300 tall, so Position is its centre.
        static bool TapFileSelect(object fs, float hx, float hy)
        {
            FieldInfo slotsF = s_fileSelect.GetField("Slots");
            IList slots = slotsF != null ? slotsF.GetValue(fs) as IList : null;
            if (slots == null) return false;

            if (!TrueMember(fs, "SlotSelected", false))
            {
                int best = -1;
                float bestD = SlotHitHalfPx;
                for (int i = 0; i < slots.Count; i++)
                {
                    object sl = slots[i];
                    if (sl == null) continue;
                    float sx, sy;
                    if (!Vec2(sl, "Position", out sx, out sy)) continue;
                    if (Math.Abs(hx - sx) > SlotHitWidthPx) continue;
                    float d = Math.Abs(hy - sy);
                    if (d < bestD) { bestD = d; best = i; }
                }
                if (best < 0) return false;

                // Then confirm it exactly as OuiFileSelect.Update does, sounds included.
                int idx = MemberInt(fs, "SlotIndex");
                FieldInfo idxF = s_fileSelect.GetField("SlotIndex");
                if (idxF != null && idx != best)
                {
                    idxF.SetValue(fs, best);
                    PlayUiSound(best > idx ? "event:/ui/main/savefile_rollover_down"
                                           : "event:/ui/main/savefile_rollover_up");
                }
                MethodInfo sel = s_fileSelect.GetMethod("SelectSlot", new Type[] { typeof(bool) });
                if (sel == null) return false;
                PlayUiSound("event:/ui/main/button_select");
                PlayUiSound("event:/ui/main/whoosh_savefile_out");
                try { sel.Invoke(fs, new object[] { true }); } catch { }
                return true;
            }

            int open = MemberInt(fs, "SlotIndex");
            object slot = (open >= 0 && open < slots.Count) ? slots[open] : null;
            return slot != null && TapSlotButton(slot, hx, hy);
        }

        /// Tap one of an open slot's buttons, replicating OuiFileSelectSlot.Update's confirm
        /// (`buttons[buttonIndex].Action()`; the actions play their own sounds).
        ///
        /// Layout is from its Render: the list starts at Position + (0, -150 + 350*ease),
        /// each label is drawn justified (0.5, 0) and advances by LineHeight*Scale + 15.
        ///
        /// The `deleting` prompt is deliberately NOT tappable. It is the one place in these
        /// menus that destroys something on a single press, its two options are laid out by
        /// a different piece of Render, and the buttons still work there.
        static bool TapSlotButton(object slot, float hx, float hy)
        {
            if (TrueMember(slot, "StartingGame", false)) return false;
            if (PrivBool(slot, "deleting")) return false;
            if (Priv(slot, "tween") != null) return false;
            if (PrivFloat(slot, "inputDelay") > 0f) return false;
            float ease = PrivFloat(slot, "selectedEase");
            if (ease < 0.95f) return false;          // mid-animation: the labels are moving

            IList buttons = Priv(slot, "buttons") as IList;
            if (buttons == null || buttons.Count == 0) return false;
            float px, py;
            if (!Vec2(slot, "Position", out px, out py)) return false;
            if (Math.Abs(hx - px) > SlotHitWidthPx) return false;

            float lh = 0f;
            Type af = s_input.Assembly.GetType("Celeste.ActiveFont", false);
            if (af != null)
            {
                PropertyInfo lhp = af.GetProperty("LineHeight", BindingFlags.Public | BindingFlags.Static);
                if (lhp != null) { object v = lhp.GetValue(null, null); if (v is float) lh = (float)v; }
            }
            if (lh <= 0f) return false;

            float y = py - 150f + 350f * ease;
            for (int j = 0; j < buttons.Count; j++)
            {
                object b = buttons[j];
                if (b == null) continue;
                float scale = 1f;
                FieldInfo sf = b.GetType().GetField("Scale");
                if (sf != null) { object v = sf.GetValue(b); if (v is float && (float)v > 0f) scale = (float)v; }
                float h = lh * scale;
                if (hy >= y - 8f && hy <= y + h + 8f)
                {
                    FieldInfo bi = slot.GetType().GetField("buttonIndex",
                        BindingFlags.Instance | BindingFlags.NonPublic);
                    if (bi != null) { try { bi.SetValue(slot, j); } catch { } }
                    FieldInfo af2 = b.GetType().GetField("Action");
                    Action act = af2 != null ? af2.GetValue(b) as Action : null;
                    if (act == null) return false;
                    try { act(); } catch { }
                    return true;
                }
                y += h + 15f;
            }
            return false;
        }

        // --- chapter select -------------------------------------------------------------

        /// The live OuiChapterSelect if the mountain map is the focused screen, else null.
        static object FindChapterSelect()
        {
            if (s_oui == null) return null;
            IEnumerable e = SceneEntities();
            if (e == null) return null;
            foreach (object o in e)
            {
                if (o == null || !s_oui.IsInstanceOfType(o)) continue;
                if (!TrueMember(o, "Selected", true)) return null;
                // Focused matters too: during a transition the Oui exists but must not move.
                if (!TrueMember(o, "Focused", true)) return null;
                return o;
            }
            return null;
        }

        static IList Icons(object oui)
        {
            FieldInfo f = s_oui.GetField("icons", BindingFlags.Instance | BindingFlags.NonPublic);
            return f != null ? f.GetValue(oui) as IList : null;
        }

        static int CurrentArea(object oui)
        {
            PropertyInfo areaP = s_oui.GetProperty("area", BindingFlags.Instance | BindingFlags.NonPublic);
            if (areaP == null) return -1;
            object v = areaP.GetValue(oui, null);
            return (v is int) ? (int)v : -1;
        }

        /// Which chapter icon is under a HUD point, or -1.
        static int HitChapterIcon(object oui, float hx, float hy)
        {
            IList icons = Icons(oui);
            if (icons == null) return -1;
            int best = -1;
            float bestDist = IconHitPx;
            for (int i = 0; i < icons.Count; i++)
            {
                object icon = icons[i];
                if (icon == null) continue;
                if (TrueMember(icon, "HideIcon", false)) continue;
                float ix, iy;
                if (!Vec2(icon, "Position", out ix, out iy)) continue;
                if (iy < 0f) continue;                       // parked off-screen (HiddenPosition)
                float dx = hx - ix, dy = hy - iy;
                float d = (float)Math.Sqrt(dx * dx + dy * dy);
                if (d < bestDist) { bestDist = d; best = MemberInt(icon, "Area"); if (best < 0) best = i; }
            }
            return best;
        }

        /// Move one chapter, replicating OuiChapterSelect.Update's own step exactly,
        /// INCLUDING its unlock guard, so a swipe can never reach a chapter the save has not
        /// unlocked:
        ///
        ///     left:  area > 0
        ///     right: area < SaveData.Instance.UnlockedAreas  (or the assist-mode case)
        ///
        /// and then Audio.Play, inputDelay, icons[area].Hovered(dir), EaseCamera.
        static bool StepChapter(object oui, int dir)
        {
            Type t = s_oui;
            PropertyInfo areaP = t.GetProperty("area", BindingFlags.Instance | BindingFlags.NonPublic);
            if (areaP == null) return false;
            int area = (int)areaP.GetValue(oui, null);

            // inputDelay: respect the game's own 0.15s repeat gate so a swipe cannot
            // outrun the icon animation.
            FieldInfo delayF = t.GetField("inputDelay", BindingFlags.Instance | BindingFlags.NonPublic);
            if (delayF != null)
            {
                object d = delayF.GetValue(oui);
                if (d is float && (float)d > 0f) return false;
            }

            int unlocked = UnlockedAreas();
            int target = area + dir;
            if (target < 0) return false;
            if (dir > 0 && unlocked >= 0 && target > unlocked) return false;   // the unlock guard

            // A second, independent bound: the icon list itself. The unlock guard depends
            // on reading the save, and when that read failed the map happily scrolled off
            // the end of the chapters. This one cannot fail the same way.
            IList all = Icons(oui);
            if (all != null && target >= all.Count) return false;

            areaP.SetValue(oui, target, null);
            if (delayF != null) delayF.SetValue(oui, 0.15f);

            IList icons = Icons(oui);
            if (icons != null && target < icons.Count && icons[target] != null)
            {
                MethodInfo hov = icons[target].GetType().GetMethod("Hovered");
                if (hov != null)
                {
                    ParameterInfo[] ps = hov.GetParameters();
                    try
                    {
                        if (ps.Length == 1) hov.Invoke(icons[target], new object[] { dir });
                        else if (ps.Length == 0) hov.Invoke(icons[target], null);
                    }
                    catch { }
                }
            }

            MethodInfo ease = t.GetMethod("EaseCamera", BindingFlags.Instance | BindingFlags.NonPublic)
                           ?? t.GetMethod("EaseCamera", BindingFlags.Instance | BindingFlags.Public);
            if (ease != null) { try { ease.Invoke(oui, null); } catch { } }

            PlayUiSound(dir > 0 ? "event:/ui/world_map/icon/roll_right"
                                : "event:/ui/world_map/icon/roll_left");
            return true;
        }

        /// Open the selected chapter's panel, replicating OuiChapterSelect.Update's own
        /// MenuConfirm branch (the ordinary, non-assist-unlock case):
        ///
        ///     Audio.Play("event:/ui/world_map/icon/select");
        ///     SaveData.Instance.LastArea.Mode = AreaMode.Normal;
        ///     Overworld.Goto<OuiChapterPanel>();
        ///
        /// The assist-mode unlock path is deliberately NOT replicated: it is a long
        /// animated callback that changes save state, and a touch tap is not worth the risk
        /// of getting it subtly wrong. Tapping an assist-unlockable icon does nothing here,
        /// and the button still works.
        static void EnterChapter(object oui)
        {
            IList icons = Icons(oui);
            int area = CurrentArea(oui);
            if (icons != null && area >= 0 && area < icons.Count && icons[area] != null
                && TrueMember(icons[area], "AssistModeUnlockable", false))
                return;

            object save = SaveInstance();
            Type sd = save != null ? save.GetType() : null;
            if (sd != null)
            {
                // LastArea is a struct field, so it has to be boxed, edited and written back.
                FieldInfo laf = sd.GetField("LastArea");
                if (laf != null)
                {
                    object last = laf.GetValue(save);
                    if (last != null)
                    {
                        FieldInfo modeF = last.GetType().GetField("Mode");
                        if (modeF != null && modeF.FieldType.IsEnum)
                        {
                            try
                            {
                                modeF.SetValue(last, Enum.Parse(modeF.FieldType, "Normal"));
                                laf.SetValue(save, last);
                            }
                            catch { }
                        }
                    }
                }
            }

            PropertyInfo owP = s_oui.GetProperty("Overworld");
            object ow = owP != null ? owP.GetValue(oui, null) : null;
            if (ow == null) return;
            Type panel = s_input.Assembly.GetType("Celeste.OuiChapterPanel", false);
            MethodInfo goto_ = ow.GetType().GetMethod("Goto");
            if (panel == null || goto_ == null || !goto_.IsGenericMethodDefinition) return;
            PlayUiSound("event:/ui/world_map/icon/select");
            try { goto_.MakeGenericMethod(panel).Invoke(ow, null); } catch { }
        }

        static object SaveInstance()
        {
            try
            {
                Type sd = s_input.Assembly.GetType("Celeste.SaveData", false);
                if (sd == null) return null;
                PropertyInfo inst = sd.GetProperty("Instance", BindingFlags.Public | BindingFlags.Static);
                return inst != null ? inst.GetValue(null, null) : null;
            }
            catch { return null; }
        }

        /// How far right the chapter map may go, exactly as OuiChapterSelect.Update
        /// computes it.
        ///
        /// SaveData.UnlockedAreas is a public FIELD, not a property. Reading it with
        /// GetProperty returned null, this returned -1, and every caller treats -1 as
        /// "unknown, do not guard" -- which is why the map scrolled past the last chapter.
        /// MemberInt tries the property and then the field, so both shapes work.
        static int UnlockedAreas()
        {
            try
            {
                object save = SaveInstance();
                if (save == null) return -1;
                int unlocked = MemberInt(save, "UnlockedAreas");
                if (unlocked < 0) return -1;
                // Assist mode may step one past the unlocked area to offer the skip, but
                // never past MaxAssistArea.
                if (TrueMember(save, "AssistMode", false))
                {
                    int maxAssist = MemberInt(save, "MaxAssistArea");
                    if (maxAssist > unlocked) unlocked = maxAssist;
                }
                return unlocked;
            }
            catch { return -1; }
        }

        static void PlayUiSound(string ev)
        {
            try
            {
                Type audio = s_input.Assembly.GetType("Celeste.Audio", false);
                if (audio == null) return;
                MethodInfo play = audio.GetMethod("Play", new Type[] { typeof(string) });
                if (play != null) play.Invoke(null, new object[] { ev });
            }
            catch { }
        }

        // --- the gesture state machine ---------------------------------------------------

        static void Step(Assembly game)
        {
            if (!Resolve(game)) { s_broken = true; return; }

            bool down = s_mouseDown();

            // With no contact, release edge or pending chapter walk, there is
            // nothing to dispatch. Avoid reflecting over the scene and walking
            // every entity on every gameplay frame just to discover that.
            if (!down && !s_down && s_iconTarget < 0) return;

            object state = s_mouseGetState.Invoke(null, null);
            int x = (int)s_mouseX.GetValue(state, null);
            int y = (int)s_mouseY.GetValue(state, null);

            // A tap on a distant chapter walks there one step per frame, so the icons roll
            // and the camera eases exactly as they do when the stick is held.
            object cs = FindChapterSelect();
            if (s_iconTarget >= 0)
            {
                if (cs == null) { s_iconTarget = -1; s_enterOnArrival = false; }
                else
                {
                    int area = CurrentArea(cs);
                    if (area == s_iconTarget || area < 0)
                    {
                        s_iconTarget = -1;
                        // Arrived: one tap on a chapter both walks to it and opens it.
                        if (s_enterOnArrival) { s_enterOnArrival = false; EnterChapter(cs); }
                    }
                    else if (!StepChapter(cs, area < s_iconTarget ? 1 : -1) && !HasInputDelay(cs))
                    {
                        // Blocked by the unlock guard rather than by the repeat timer: stop
                        // where we are and do NOT open whatever we happened to stop on.
                        s_iconTarget = -1; s_enterOnArrival = false;
                    }
                }
            }

            if (down && !s_down)
            {
                s_down = true; s_x0 = s_lastX = x; s_y0 = s_lastY = y;
                s_frames = 0; s_swipeAccum = 0; s_scrollAccum = 0; s_moved = false; s_axis = 0;
                s_iconTarget = -1;          // a new touch cancels an in-flight walk
                s_enterOnArrival = false;
            }
            else if (down && s_down)
            {
                s_frames++;
                int dx = x - s_lastX, dy = y - s_lastY;
                s_lastX = x; s_lastY = y;
                int tx = Math.Abs(x - s_x0), ty = Math.Abs(y - s_y0);
                if (tx > TapSlopPx || ty > TapSlopPx) s_moved = true;

                // Lock to whichever axis the finger commits to first, so a vertical scroll
                // cannot also drag a slider and a horizontal swipe cannot also move the
                // selection.
                if (s_axis == 0 && (tx > AxisLockPx || ty > AxisLockPx))
                    s_axis = tx >= ty ? 1 : 2;

                if (cs != null)
                {
                    if (s_axis != 2)
                    {
                        // NATURAL SCROLLING: the map follows the finger. Dragging RIGHT pulls
                        // the mountain right, which reveals what was off-screen to the LEFT,
                        // so a rightward swipe goes to the PREVIOUS chapter.
                        s_swipeAccum += dx;
                        while (s_swipeAccum >= SwipeStepPx) { StepChapter(cs, -1); s_swipeAccum -= SwipeStepPx; }
                        while (s_swipeAccum <= -SwipeStepPx) { StepChapter(cs, 1); s_swipeAccum += SwipeStepPx; }
                    }
                }
                else
                {
                    object menu = FindMenu();
                    if (menu == null) { DragFileSelect(dy); return; }
                    if (s_axis == 1)
                    {
                        // Horizontal on a menu adjusts the current item, which is how a
                        // slider (volume, variants) gets set by touch.
                        s_swipeAccum += dx;
                        while (s_swipeAccum >= SwipeStepPx) { NudgeMenu(menu, 1); s_swipeAccum -= SwipeStepPx; }
                        while (s_swipeAccum <= -SwipeStepPx) { NudgeMenu(menu, -1); s_swipeAccum += SwipeStepPx; }
                    }
                    else
                    {
                        // Same natural-scrolling convention vertically: dragging DOWN pulls
                        // the list down and reveals items ABOVE, so the selection moves UP.
                        s_scrollAccum += dy;
                        while (s_scrollAccum >= ScrollStepPx) { MoveMenuOn(menu, -1); s_scrollAccum -= ScrollStepPx; }
                        while (s_scrollAccum <= -ScrollStepPx) { MoveMenuOn(menu, 1); s_scrollAccum += ScrollStepPx; }
                    }
                }
            }
            else if (!down && s_down)
            {
                s_down = false;
                if (s_moved || s_frames > TapMaxFrames) return;
                float hx, hy;
                ToHud(s_x0, s_y0, out hx, out hy);
                Tap(cs, hx, hy);
            }
        }

        /// Vertical drag on the save-file screen: between slots when none is open, and
        /// between an open slot's buttons when one is. Same natural-scrolling convention as
        /// a TextMenu -- dragging DOWN reveals what is above, so the highlight moves UP.
        /// Neither list wraps, matching the game's own `> 0` / `< Count - 1` guards.
        static void DragFileSelect(int dy)
        {
            object fs = FindFileSelect();
            if (fs == null) return;
            s_scrollAccum += dy;
            int steps = 0;
            while (s_scrollAccum >= SlotScrollStepPx) { steps--; s_scrollAccum -= SlotScrollStepPx; }
            while (s_scrollAccum <= -SlotScrollStepPx) { steps++; s_scrollAccum += SlotScrollStepPx; }
            if (steps == 0) return;

            FieldInfo slotsF = s_fileSelect.GetField("Slots");
            IList slots = slotsF != null ? slotsF.GetValue(fs) as IList : null;
            if (slots == null) return;

            if (!TrueMember(fs, "SlotSelected", false))
            {
                FieldInfo idxF = s_fileSelect.GetField("SlotIndex");
                if (idxF == null) return;
                int idx = MemberInt(fs, "SlotIndex");
                int want = idx + steps;
                if (want < 0) want = 0;
                if (want > slots.Count - 1) want = slots.Count - 1;
                if (want == idx) return;
                try { idxF.SetValue(fs, want); } catch { return; }
                PlayUiSound(want > idx ? "event:/ui/main/savefile_rollover_down"
                                       : "event:/ui/main/savefile_rollover_up");
                return;
            }

            int open = MemberInt(fs, "SlotIndex");
            object slot = (open >= 0 && open < slots.Count) ? slots[open] : null;
            if (slot == null) return;
            if (TrueMember(slot, "StartingGame", false)) return;
            if (PrivBool(slot, "deleting")) return;
            IList buttons = Priv(slot, "buttons") as IList;
            if (buttons == null || buttons.Count == 0) return;
            FieldInfo bi = slot.GetType().GetField("buttonIndex",
                BindingFlags.Instance | BindingFlags.NonPublic);
            if (bi == null) return;
            object bv = bi.GetValue(slot);
            int b = (bv is int) ? (int)bv : 0;
            int target = b + steps;
            if (target < 0) target = 0;
            if (target > buttons.Count - 1) target = buttons.Count - 1;
            if (target == b) return;
            try { bi.SetValue(slot, target); } catch { return; }
            PlayUiSound(target > b ? "event:/ui/main/rollover_down" : "event:/ui/main/rollover_up");
        }

        static bool HasInputDelay(object oui)
        {
            FieldInfo delayF = s_oui.GetField("inputDelay", BindingFlags.Instance | BindingFlags.NonPublic);
            if (delayF == null) return false;
            object d = delayF.GetValue(oui);
            return (d is float) && (float)d > 0f;
        }

        /// A tap on something not currently selected selects it; a tap on what is already
        /// selected activates it. See the header for why it is two steps.
        static void Tap(object cs, float hx, float hy)
        {
            if (cs != null)
            {
                int icon = HitChapterIcon(cs, hx, hy);
                if (icon < 0) return;
                int area = CurrentArea(cs);
                if (icon == area) { EnterChapter(cs); return; }
                s_enterOnArrival = true;
                int unlocked = UnlockedAreas();
                if (unlocked >= 0 && icon > unlocked) return;   // the unlock guard again
                IList all = Icons(cs);
                if (all != null && icon >= all.Count) return;
                s_iconTarget = icon;
                return;
            }

            object menu = FindMenu();
            if (menu != null)
            {
                int hit = HitMenuItem(menu, hx, hy);
                if (hit < 0) return;
                FieldInfo selF = s_textMenu.GetField("Selection");
                object sv = selF != null ? selF.GetValue(menu) : null;
                int sel = (sv is int) ? (int)sv : -1;
                if (hit != sel)
                {
                    SelectMenuIndex(menu, hit);
                    // Only activate if the selection actually landed on what was tapped.
                    // MoveSelection skips unhoverable items and clamps at the ends, so
                    // asking for an index is not the same as reaching it -- and confirming
                    // whatever it settled on instead would press the wrong button.
                    sv = selF != null ? selF.GetValue(menu) : null;
                    if (!(sv is int) || (int)sv != hit) return;
                }
                ConfirmMenuOn(menu);
                return;
            }

            object fs = FindFileSelect();
            if (fs != null) { TapFileSelect(fs, hx, hy); return; }

            object btn = HitMenuButton(hx, hy);
            if (btn == null) return;
            if (!TrueMember(btn, "Selected", false))
            {
                // MenuButton.Selected's setter deselects whatever was selected and runs
                // OnSelect, which is the whole of what the dpad does here.
                PropertyInfo selP = s_menuButton.GetProperty("Selected");
                if (selP == null || !selP.CanWrite) return;
                PlayUiSound("event:/ui/main/rollover_down");
                try { selP.SetValue(btn, true, null); } catch { return; }
            }
            MethodInfo confirm = btn.GetType().GetMethod("Confirm", Type.EmptyTypes);
            if (confirm != null) { try { confirm.Invoke(btn, null); } catch { } }
        }
    }
}
