// Exercise cache lifetimes and allocation failure without game assemblies.
using System;
using System.Collections.Generic;
using System.Reflection;
using CelesteVita;

class TileReplayMemoryTest
{
    const BindingFlags PrivateStatic = BindingFlags.NonPublic | BindingFlags.Static;
    static readonly int[] vertices = new int[4096];
    static readonly object[] textures = new object[4096];
    static int sprites, draws, visible = 1800;
    static bool failCapture, failRender, emptyClip;

    static void Set(string name, object value)
    {
        typeof(TileReplay).GetField(name, PrivateStatic).SetValue(null, value);
    }

    static TileReplay.Entry[] Entries
    {
        get { return (TileReplay.Entry[]) typeof(TileReplay)
            .GetField("entries", PrivateStatic).GetValue(null); }
    }

    static void Draw(object grid, float x)
    {
        sprites = 7;
        TileReplay.Render(grid, x, 0, null);
        if (sprites != 7 + visible)
            throw new Exception("Queued sprite count changed");
    }

    static void Main()
    {
        Set("readHeader", (Action<object, TileReplay.Header>) ((grid, h) => {
            h.Enabled = true;
            h.Right = emptyClip ? -1 : 40;
            h.Bottom = 24;
        }));
        Set("readBatch", (Action<object, TileReplay.BatchState>) ((batch, state) => {
            state.Vertices = vertices;
            state.Textures = textures;
            state.Count = sprites;
            state.Begun = true;
        }));
        Set("setCount", (Action<object, int>) ((batch, count) => sprites = count));
        Set("render", (Action<object, float, float>) ((grid, x, y) => {
            draws++;
            if (failRender)
                throw new OutOfMemoryException();
            sprites += visible;
        }));
        Set("scan", (Func<object, TileReplay.Entry, bool, bool>) ((grid, entry, check) => {
            if (!check && failCapture)
                throw new OutOfMemoryException();
            return true;
        }));

        // Warm every slot at its largest count, then change both camera and count.
        var buffers = new HashSet<Array>();
        var grids = new object[8];
        for (int i = 0; i < grids.Length; i++)
        {
            grids[i] = new object();
            Draw(grids[i], 0);
            Draw(grids[i], 0);
        }
        foreach (TileReplay.Entry entry in Entries)
            buffers.Add(entry.Vertices);

        // A long room can visit many invisible grids between visible draws.
        // Their empty clips must not replace any warmed cache entry.
        Set("skipEmpty", true);
        emptyClip = true;
        int beforeEmpty = draws;
        visible = 0;
        for (int i = 0; i < 80; i++)
            Draw(new object(), 0);
        if (draws != beforeEmpty)
            throw new Exception("Empty clip called the fallback renderer");
        var warmed = new HashSet<object>(grids);
        foreach (TileReplay.Entry entry in Entries)
            if (!warmed.Contains(entry.Grid))
                throw new Exception("Empty clip evicted a visible grid");
        emptyClip = false;
        for (int frame = 1; frame <= 200; frame++)
        {
            visible = 1200 + frame % 600;
            foreach (object grid in grids)
            {
                Draw(grid, frame);
                Draw(grid, frame);
                int before = draws;
                Draw(grid, frame);
                if (draws != before)
                    throw new Exception("Stable cache failed to replay");
            }
            foreach (TileReplay.Entry entry in Entries)
                if (!buffers.Contains(entry.Vertices))
                    throw new Exception("Scrolling reallocated a vertex buffer");
        }

        // Chapter changes can introduce more grids than slots. Reuse capacity.
        for (int i = 0; i < 32; i++)
        {
            object grid = new object();
            Draw(grid, 0);
            Draw(grid, 0);
        }
        foreach (TileReplay.Entry entry in Entries)
            if (!buffers.Contains(entry.Vertices))
                throw new Exception("Slot eviction discarded reusable capacity");

        // An optional snapshot failure must preserve the already-rendered batch.
        object failing = new object();
        Draw(failing, 0);
        failCapture = true;
        int initial = draws;
        Draw(failing, 0);
        Draw(failing, 0);
        if (draws != initial + 2)
            throw new Exception("Allocation fallback drew a grid twice");
        foreach (TileReplay.Entry entry in Entries)
            if (entry != null)
                throw new Exception("Memory-pressure fallback retained the cache");

        // Only optional cache allocation is recoverable; do not hide game errors.
        failRender = true;
        try
        {
            Draw(failing, 0);
            throw new Exception("Renderer allocation failure was swallowed");
        }
        catch (OutOfMemoryException) { }
        Console.WriteLine("PASS: scrolling and eviction reuse buffers; cache OOM falls back once and releases entries");
    }
}
