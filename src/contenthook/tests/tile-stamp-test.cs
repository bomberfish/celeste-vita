// Compare the fused scan with the previous stamp validator on supplied types.
using System;
using System.Reflection;
using System.Runtime.Serialization;
using CelesteVita;

class StampCheckTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;

    static object Blank(Type type)
    {
        object value = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(value);
        return value;
    }

    static void Set(object value, string property, object data)
    {
        value.GetType().GetProperty(property, All).SetValue(value, data, null);
    }

    static string Outcome(Func<bool> action)
    {
        try
        {
            return action().ToString();
        }
        catch (Exception error)
        {
            return error.GetType().FullName;
        }
    }

    static void Main(string[] args)
    {
        Assembly fna = Assembly.LoadFrom(args[0]);
        Assembly game = Assembly.LoadFrom(args[1]);
        Type tileType = game.GetType("Monocle.MTexture");
        Type virtualType = game.GetType("Monocle.VirtualTexture");
        Type textureType = fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D");
        Type rectType = fna.GetType("Microsoft.Xna.Framework.Rectangle");
        Type vectorType = fna.GetType("Microsoft.Xna.Framework.Vector2");
        TileReplay.Generate(game.GetType("Monocle.TileGrid").GetMethod("RenderAt"));
        var check = (Func<object, TileReplay.Stamp, bool, bool>) typeof(TileReplay)
            .GetField("textureCheck", All).GetValue(null);
        var fused = TileStampScan.Generate(tileType);
        var random = new Random(22881);
        int count = 0;
        for (int trial = 0; trial < 1200; trial++)
        {
            object texture = Blank(textureType);
            Set(texture, "Width", 1024);
            Set(texture, "Height", 512);
            object virtualTexture = Blank(virtualType);
            virtualType.GetField("Texture").SetValue(virtualTexture, texture);
            object tile = Blank(tileType);
            Set(tile, "Texture", virtualTexture);
            Set(tile, "ClipRect", Activator.CreateInstance(rectType,
                random.Next(300), random.Next(200), random.Next(1, 16), random.Next(1, 16)));
            Set(tile, "DrawOffset", Activator.CreateInstance(vectorType,
                (float) random.NextDouble(), (float) random.NextDouble()));
            var stamp = new TileReplay.Stamp { Tile = tile };
            check(tile, stamp, false);
            var stamps = new[] { stamp, stamp };
            switch (trial % 12)
            {
                case 0: stamps = null; break;
                case 1: stamps = new TileReplay.Stamp[0]; break;
                case 2: stamps[1] = null; break;
                case 3: stamp.Tile = null; break;
                case 4: stamp.Tile = new object(); break;
                case 5: Set(tile, "Texture", null); break;
                case 6: virtualType.GetField("Texture").SetValue(virtualTexture, null); break;
                case 7: Set(texture, "Width", 2048); break;
                case 8: Set(tile, "DrawOffset", Activator.CreateInstance(vectorType, -0f, float.NaN)); break;
                case 9:
                    stamp.Texture = null;
                    stamps[1] = null; // A mismatch must stop before this error.
                    break;
                case 10:
                    stamp.Texture = null;
                    virtualType.GetField("Texture").SetValue(virtualTexture, null);
                    break;
            }
            string expected = Outcome(delegate {
                foreach (TileReplay.Stamp item in stamps)
                    if (!check(item.Tile, item, true)) return false;
                return true;
            });
            string actual = Outcome(delegate { return fused(stamps); });
            if (actual != expected)
                throw new Exception("Stamp case " + trial + ": " + expected + " vs " + actual);
            count++;
        }
        Console.WriteLine(count + " stamp comparisons passed, including null/type errors and early mismatch order.");
    }
}
