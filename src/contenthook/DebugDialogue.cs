// Repeat a real conversation in the debug save, without its story callbacks.
using System;
using System.Collections;
using System.Reflection;

namespace CelesteVita
{
    public static class DebugDialogue
    {
        const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                                 BindingFlags.Instance | BindingFlags.Static;
        static object textbox;
        static bool complete;
        static int waitingSince;
        static FieldInfo waiting, automatic;
        static string previous;

        public static void Tick(Assembly game, object scene)
        {
            if (complete)
                return;
            if (textbox == null)
            {
                object save = game.GetType("Celeste.SaveData", true)
                    .GetField("Instance", All).GetValue(null);
                if (save == null || !(bool) save.GetType().GetField("DebugMode", All).GetValue(save) ||
                    (int) save.GetType().GetField("FileSlot", All).GetValue(save) != 4)
                    throw new InvalidOperationException("Dialogue test requires debug slot 4");
                Type type = game.GetType("Celeste.Textbox", true);
                ConstructorInfo constructor = type.GetConstructor(new[] {
                    typeof(string), typeof(Func<IEnumerator>[])
                });
                textbox = constructor.Invoke(new object[] { "CH0_GRANNY", new Func<IEnumerator>[0] });
                waiting = type.GetField("waitingForInput", All);
                automatic = type.GetField("autoPressContinue", All);
                scene.GetType().GetMethod("Add", new[] { type.BaseType }).Invoke(scene, new[] { textbox });
                Console.WriteLine("[dialogue-test] started CH0_GRANNY");
            }

            Type textboxType = textbox.GetType();
            object portrait = textboxType.GetField("portrait", All).GetValue(textbox);
            string state = "page=" + textboxType.GetProperty("Page").GetValue(textbox, null) +
                " waiting=" + waiting.GetValue(textbox) + " speaker=" +
                (portrait == null ? "none" : portrait.GetType().GetField("SfxEvent").GetValue(portrait));
            if (state != previous)
            {
                Console.WriteLine("[dialogue-test] " + state);
                previous = state;
            }

            // Advance only after the text finishes, so its first line is measured.
            automatic.SetValue(textbox, false);
            if ((bool) waiting.GetValue(textbox))
            {
                if (waitingSince == 0)
                    waitingSince = Environment.TickCount;
                if (unchecked((uint) (Environment.TickCount - waitingSince)) >= 800)
                    automatic.SetValue(textbox, true);
            }
            else
                waitingSince = 0;
            if (!(bool) textboxType.GetProperty("Opened").GetValue(textbox, null))
            {
                complete = true;
                Console.WriteLine("[dialogue-test] complete");
            }
        }
    }
}
