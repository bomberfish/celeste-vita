using System;
using System.Reflection;
class TileGridTest
{
    static void Main(string[] args)
    {
        Assembly.LoadFrom(args[0]);
        Assembly game=Assembly.LoadFrom(args[1]);
        MethodInfo method=game.GetType("Monocle.TileGrid",true).GetMethod("RenderAt");
        CelesteVita.TileGridFast.Verify(method,CelesteVita.TileGridFast.Generate(method),32);
        CelesteVita.TileGridFast.Verify(method,CelesteVita.TileReplay.Generate(method),32);
        CelesteVita.TileGridFast.Verify(method, CelesteVita.TileReplay.Generate(method, true), 32);
        CelesteVita.TileGridFast.Verify(method, CelesteVita.TileReplay.Generate(method, false, true), 32);
        CelesteVita.TileGridFast.Verify(method,CelesteVita.TileGridFast.Generate(method),4);
        CelesteVita.TileGridFast.Verify(method,CelesteVita.TileReplay.Generate(method),4);
        CelesteVita.TileGridFast.Verify(method, CelesteVita.TileReplay.Generate(method, true), 4);
        if(CelesteVita.TileReplay.Hits<32) throw new Exception("replay cache did not exercise hits");
        Console.WriteLine("PASS: 32 tile grids x 7 revisions in segment, replay and stamp modes match original vertex bytes, counts and texture order; replay hits=" + CelesteVita.TileReplay.Hits);
    }
}
