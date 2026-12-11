// Is the portrait sprite data carrying its XML, and when?
//
// WHY THIS EXISTS. Dialogue makes no talking noises. Every layer below has been ruled
// out by measurement: the FMOD event lookup is never called with a dialogue path (three
// separate diagnostics stayed silent, including the pre-existing "resolves to no sample"
// one), and Celeste's GetEventDescription short-circuits on a null path before touching
// FMOD -- so Portrait.SfxEvent is null.
//
// SfxEvent is assigned in exactly one place, during FancyText parsing:
//
//     if (GFX.PortraitsSpriteBank.Has(SpriteId))
//         foreach source: if (source.XML != null)
//             if (SfxEvent == null) SfxEvent = "event:/char/dialogue/" + xml.Attr("sfx", "")
//
// while Textbox reads Sources[0].XML at render time and SUCCEEDS -- proven, because
// portraitScale comes from that same element and the portrait is now positioned
// correctly. So the same data is absent at parse time and present later, which is a
// state/ordering question rather than missing content. This reports which.
//
// Reflection only, so it builds without referencing Celeste.exe or FNA.dll, neither of
// which the port may reference. Marker-gated: it walks game statics on a timer, and
// nothing that pokes at the runtime should be on when it is not being read.

using System;
using System.Collections;
using System.IO;
using System.Reflection;
using System.Threading;

namespace CelesteVita
{
    public static class PortraitProbe
    {
        // NO THREAD, NO TIMER, NO CLOSURE.
        //
        // Two earlier shapes both died with ExecutionEngineException before reporting
        // anything: an anonymous delegate (closure class), then a plain ThreadStart.
        // Rather than keep guessing which construct this JIT dislikes, this runs on the
        // thread that is already calling into managed code successfully -- the texture
        // Reload hook -- and counts calls instead of sleeping. The JIT surface is then
        // only what the content hook already proves it can compile.
        static Assembly s_game;
        static int s_ticks;
        static int s_rounds;
        static int s_enabled = -1;

        public static void Tick(Assembly game)
        {
            try
            {
                if (s_enabled < 0)
                {
                    s_enabled = File.Exists("ux0:data/Celeste/portrait-probe.txt") ? 1 : 0;
                }
                if (s_enabled == 0 || s_rounds >= 6)
                {
                    return;
                }
                s_game = game;
                s_ticks++;
                // Textures load steadily through the whole boot, so a call count is a
                // usable clock without touching Thread or DateTime.
                if ((s_ticks % 150) != 0)
                {
                    return;
                }
                Report(s_game, s_rounds);
                s_rounds++;
            }
            catch (Exception e)
            {
                s_rounds = 99;
                Console.WriteLine("[probe] tick threw " + e.GetType().Name + ": " + e.Message);
            }
        }

        static void Report(Assembly game, int round)
        {
            Type tGFX = game.GetType("Celeste.GFX");
            if (tGFX == null) { Console.WriteLine("[probe] no Celeste.GFX"); return; }

            FieldInfo fBank = tGFX.GetField("PortraitsSpriteBank",
                BindingFlags.Public | BindingFlags.Static | BindingFlags.NonPublic);
            if (fBank == null) { Console.WriteLine("[probe] no GFX.PortraitsSpriteBank"); return; }

            object bank = fBank.GetValue(null);
            if (bank == null)
            {
                Console.WriteLine("[probe] round " + round + ": PortraitsSpriteBank is NULL");
                return;
            }

            // SpriteBank.SpriteData is a Dictionary<string, SpriteData>.
            object dict = null;
            FieldInfo fd = bank.GetType().GetField("SpriteData",
                BindingFlags.Public | BindingFlags.Instance);
            if (fd != null)
            {
                dict = fd.GetValue(bank);
            }
            if (dict == null)
            {
                PropertyInfo pd = bank.GetType().GetProperty("SpriteData");
                if (pd != null) { dict = pd.GetValue(bank, null); }
            }
            if (dict == null) { Console.WriteLine("[probe] no SpriteData"); return; }

            IDictionary map = dict as IDictionary;
            if (map == null) { Console.WriteLine("[probe] SpriteData is not IDictionary"); return; }

            Console.WriteLine("[probe] round " + round + ": SpriteData has " + map.Count + " entries");

            object sd = map.Contains("portrait_madeline") ? map["portrait_madeline"] : null;
            if (sd == null)
            {
                Console.WriteLine("[probe] round " + round + ": no portrait_madeline entry");
                return;
            }

            object sources = sd.GetType().GetField("Sources",
                BindingFlags.Public | BindingFlags.Instance).GetValue(sd);
            IList list = sources as IList;
            if (list == null) { Console.WriteLine("[probe] Sources is not IList"); return; }

            int withXml = 0;
            for (int i = 0; i < list.Count; i++)
            {
                object src = list[i];
                object xml = src.GetType().GetField("XML",
                    BindingFlags.Public | BindingFlags.Instance).GetValue(src);
                if (xml != null) { withXml++; }
            }
            Console.WriteLine("[probe] round " + round + ": portrait_madeline has "
                              + list.Count + " source(s), " + withXml + " with XML"
                              + (withXml == 0 ? "  <-- SfxEvent cannot be assigned" : ""));
        }
    }
}
