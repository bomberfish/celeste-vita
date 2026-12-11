// Independent scene fixtures for options discovery, without game references.
using System;
using System.Collections;
using System.Reflection;
using CelesteVita;

namespace Monocle
{
    public static class Engine
    {
        public static Scene Scene { get; set; }
    }

    public class Scene
    {
        public bool Paused;
        public int EntityReads;
        public readonly ArrayList Items = new ArrayList();

        public IEnumerable Entities
        {
            get { EntityReads++; return Items; }
        }
    }
}

namespace Celeste
{
    public class Level : Monocle.Scene { }
    public class TextMenu { }
    public class OptionsScene : Monocle.Scene
    {
        public TextMenu Menu;
    }
}

static class GraphicsMenuIdleTest
{
    static readonly MethodInfo Find = typeof(GraphicsMenu).GetMethod(
        "FindOpenOptionsMenu", BindingFlags.Static | BindingFlags.NonPublic);

    static object FindMenu()
    {
        return Find.Invoke(null, null);
    }

    static void Check(bool condition, string message)
    {
        if (!condition)
            throw new Exception(message);
    }

    public static void Main()
    {
        typeof(GraphicsMenu).GetField("game", BindingFlags.Static | BindingFlags.NonPublic)
            .SetValue(null, Assembly.GetExecutingAssembly());
        Check(FindMenu() == null, "null scene should have no menu");

        var level = new Celeste.Level();
        for (int i = 0; i < 2000; i++)
            level.Items.Add(new object());
        Monocle.Engine.Scene = level;
        for (int i = 0; i < 120; i++)
            Check(FindMenu() == null, "active level should have no options");
        Check(level.EntityReads == 0, "active gameplay enumerated room entities");

        level.Paused = true;
        Check(FindMenu() == null, "paused scene without a menu was misidentified");
        var first = new Celeste.TextMenu();
        level.Items.Add(first);
        Check(ReferenceEquals(FindMenu(), first), "pause menu was missed");
        level.Items.Remove(first);
        var second = new Celeste.TextMenu();
        level.Items.Add(second);
        Check(ReferenceEquals(FindMenu(), second), "replacement options menu was missed");

        level.Paused = false;
        int reads = level.EntityReads;
        Check(FindMenu() == null, "closing menu remained visible after unpause");
        Check(level.EntityReads == reads, "unpause did not restore the fast path");

        var options = new Celeste.OptionsScene { Menu = first };
        Monocle.Engine.Scene = options;
        Check(ReferenceEquals(FindMenu(), first), "menu held in a scene field was missed");
        var other = new Monocle.Scene();
        other.Items.Add(second);
        Monocle.Engine.Scene = other;
        Check(ReferenceEquals(FindMenu(), second), "non-level entity menu was missed");

        Console.WriteLine("PASS: active gameplay skips entity scans; pause and overworld menus remain discoverable");
    }
}
