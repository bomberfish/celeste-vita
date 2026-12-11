using System;
using System.Collections;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.Serialization;
using System.Threading;
using CelesteVita;

class PathfinderGridTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Assembly game;
    static Type vector, rectangle, entity;

    static object Empty(Type type)
    {
        object value = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(value);
        return value;
    }

    static object Empty(string name) { return Empty(game.GetType(name, true)); }
    static object Vec(float x, float y) { return Activator.CreateInstance(vector, x, y); }
    static void Set(object value, string field, object data)
    {
        value.GetType().GetField(field, All).SetValue(value, data);
    }
    static IList List(Type type)
    {
        return (IList) Activator.CreateInstance(typeof(System.Collections.Generic.List<>).MakeGenericType(type));
    }

    static object Level(int width, int height, int offsetX, int offsetY, out object tiles, out IList solids)
    {
        Type levelType = game.GetType("Celeste.Level");
        object level = Empty(levelType);
        object room = Empty("Celeste.LevelData");
        object bounds = Activator.CreateInstance(rectangle, -128, 72, width * 8, height * 8);
        Set(room, "Name", "fixture");
        Set(room, "Bounds", bounds);
        object map = Empty("Celeste.MapData");
        Set(map, "Bounds", Activator.CreateInstance(rectangle,
            -128 - offsetX * 8, 72 - offsetY * 8, 2400, 2400));
        IList rooms = List(room.GetType());
        rooms.Add(room);
        Set(map, "Levels", rooms);
        object mode = Empty("Celeste.ModeProperties");
        Set(mode, "MapData", map);
        Array modes = Array.CreateInstance(mode.GetType(), 1);
        modes.SetValue(mode, 0);
        object area = Empty("Celeste.AreaData");
        Set(area, "Mode", modes);
        IList areas = List(area.GetType());
        areas.Add(area);
        area.GetType().GetField("Areas").SetValue(null, areas);
        object session = Empty("Celeste.Session");
        Set(session, "Level", "fixture");
        Set(level, "Session", session);
        Type tileMap = levelType.GetField("SolidsData").FieldType;
        tiles = Activator.CreateInstance(tileMap, 300, 300, '0');
        Set(level, "SolidsData", tiles);
        object tracker = Empty("Monocle.Tracker");
        PropertyInfo entities = tracker.GetType().GetProperty("Entities");
        IDictionary lists = (IDictionary) Activator.CreateInstance(entities.PropertyType);
        solids = List(entity);
        lists.Add(game.GetType("Celeste.Solid"), solids);
        entities.GetSetMethod(true).Invoke(tracker, new object[] { lists });
        game.GetType("Monocle.Scene").GetProperty("Tracker").GetSetMethod(true)
            .Invoke(level, new object[] { tracker });
        return level;
    }

    static void EqualList(IList expected, IList actual)
    {
        if (expected.Count != actual.Count)
            throw new Exception("Path length changed");
        for (int i = 0; i < expected.Count; i++)
            if (!Equals(expected[i], actual[i]))
                throw new Exception("Path waypoint/order changed");
    }

    static void Main(string[] args)
    {
        foreach (double value in new[] { -0.0, 0, -0.1, 0.9, -1.5, 1.5,
            -2147483648.5, 2147483647.5, double.NaN, double.PositiveInfinity, double.NegativeInfinity })
            if (BitConverter.DoubleToInt64Bits(PathfinderGrid.Ceiling(value)) !=
                BitConverter.DoubleToInt64Bits(Math.Ceiling(value)))
                throw new Exception("Grid ceiling rounding changed");
        Assembly framework = Assembly.LoadFrom(System.IO.Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(System.IO.Path.GetFullPath(args[1]));
        vector = framework.GetType("Microsoft.Xna.Framework.Vector2");
        rectangle = framework.GetType("Microsoft.Xna.Framework.Rectangle");
        entity = game.GetType("Monocle.Entity");
        Type finder = game.GetType("Celeste.Pathfinder");
        MethodInfo source = finder.GetMethod("Find");
        bool native = args.Length > 2 && args[2] == "native";
        bool expectFallbacks = args.Length > 3 && args[3] == "fallback";
        Delegate candidate = PathfinderGrid.Generate(source, native, native).CreateDelegate(
            typeof(PathfinderGrid.FindDelegate<,>).MakeGenericType(finder, vector));
        FieldInfo areasField = game.GetType("Celeste.AreaData").GetField("Areas");
        object previousAreas = areasField.GetValue(null);
        int checks = 0;
        long originalTicks = 0, candidateTicks = 0;
        var stopCollections = new ManualResetEvent(false);
        var collector = new Thread(delegate()
        {
            while (!stopCollections.WaitOne(1))
                GC.Collect(0);
        });
        collector.Start();
        try
        {
            foreach (int[] size in new[] { new[] { 0, 23 }, new[] { 8, 0 },
                                           new[] { 201, 23 }, new[] { 8, 201 } })
            {
                object tiles;
                IList solids;
                object level = Level(size[0], size[1], 0, 0, out tiles, out solids);
                object before = Activator.CreateInstance(finder, level);
                object after = Activator.CreateInstance(finder, level);
                object[] expectedArgs = { List(vector), Vec(-124, 76), Vec(-116, 76), true, false };
                object[] actualArgs = { after, List(vector), expectedArgs[1], expectedArgs[2], true, false };
                object expected = null, actual = null;
                try { expected = source.Invoke(before, expectedArgs); }
                catch (TargetInvocationException error) { expected = error.InnerException.GetType(); }
                try { actual = candidate.DynamicInvoke(actualArgs); }
                catch (TargetInvocationException error) { actual = error.InnerException.GetType(); }
                if (!Equals(expected, actual))
                    throw new Exception("Unsupported grid result/exception changed");
            }
            var random = new Random(7231);
            foreach (int width in new[] { 8, 49, 86, 120 })
            foreach (int offset in new[] { 0, 47, 99 })
            foreach (int height in new[] { 23, 64 })
            {
                object tiles;
                IList solids;
                object level = Level(width, height, offset, offset, out tiles, out solids);
                PropertyInfo tile = tiles.GetType().GetProperty("Item");
                for (int x = 0; x < width; x++)
                for (int y = 0; y < height; y++)
                    if (random.Next(7) == 0)
                        tile.SetValue(tiles, 'e', new object[] { offset + x, offset + y });
                object obstacle = Empty("Celeste.Solid");
                entity.GetProperty("Collider").SetValue(obstacle,
                    Activator.CreateInstance(game.GetType("Monocle.Hitbox"), 13f, 17f, -2f, 0f), null);
                solids.Add(obstacle);
                object before = Activator.CreateInstance(finder, level);
                object after = Activator.CreateInstance(finder, level);
                // Small grids can move during collections. This exercises both
                // the managed interior references and the native pin lifetime.
                foreach (object instance in new[] { before, after })
                {
                    FieldInfo mapField = finder.GetField("map", All);
                    Array map = Array.CreateInstance(mapField.FieldType.GetElementType(), width, height);
                    mapField.SetValue(instance, map);
                    Set(finder.GetField("comparer", All).GetValue(instance), "map", map);
                }
                IList expectedPath = List(vector);
                IList actualPath = List(vector);
                // A failed search must retain an existing caller-owned path.
                expectedPath.Add(Vec(1, 2));
                actualPath.Add(Vec(1, 2));
                for (int test = 0; test < 40; test++)
                {
                    Set(obstacle, "Position", Vec(-128 + random.Next(width) * 8,
                        72 + random.Next(height) * 8));
                    Set(obstacle, "Collidable", test % 3 != 0);
                    // Include a live tile edit, out-of-bounds endpoints, same
                    // start/end, and both turn preferences on successive searches.
                    tile.SetValue(tiles, test % 2 == 0 ? '0' : 'e',
                        new object[] { offset + width / 2, offset + height / 2 });
                    object from = Vec(-128 + random.Next(-1, width + 1) * 8 + 4,
                        72 + random.Next(-1, height + 1) * 8 + 4);
                    object to = test % 9 == 0 ? from : Vec(-128 + random.Next(width) * 8 + 4,
                        72 + random.Next(height) * 8 + 4);
                    for (int repeat = 0; repeat < 4; repeat++)
                    {
                        object[] referenceArgs = { expectedPath, from, to, test % 2 == 0, false };
                        object[] candidateArgs = { after, actualPath, from, to, test % 2 == 0, false };
                        long start = Stopwatch.GetTimestamp();
                        bool expected = (bool) source.Invoke(before, referenceArgs);
                        originalTicks += Stopwatch.GetTimestamp() - start;
                        start = Stopwatch.GetTimestamp();
                        bool actual = (bool) candidate.DynamicInvoke(candidateArgs);
                        candidateTicks += Stopwatch.GetTimestamp() - start;
                        if (expected != actual)
                            throw new Exception("Search success changed");
                        EqualList(expectedPath, actualPath);
                        foreach (string name in new[] { "debugLastStart", "debugLastEnd" })
                            if (!Equals(finder.GetField(name, All).GetValue(before), finder.GetField(name, All).GetValue(after)))
                                throw new Exception("Debug endpoint changed");
                        Array expectedGrid = (Array) finder.GetField("map", All).GetValue(before);
                        Array actualGrid = (Array) finder.GetField("map", All).GetValue(after);
                        for (int x = 0; x < width; x++)
                        for (int y = 0; y < height; y++)
                        {
                            object expectedCell = expectedGrid.GetValue(x, y);
                            object actualCell = actualGrid.GetValue(x, y);
                            if (!Equals(expectedCell, actualCell))
                                throw new Exception("Search grid state changed");
                        }
                        if (!ReferenceEquals(finder.GetField("lastPath", All).GetValue(after), actual ? actualPath : null))
                            throw new Exception("Debug path reference changed");
                        checks++;
                        // A failed search must retain the caller's existing path.
                        expectedPath.Clear();
                        actualPath.Clear();
                        expectedPath.Add(Vec(7, 11));
                        actualPath.Add(Vec(7, 11));
                        if (repeat == 1)
                        {
                            Set(obstacle, "Collidable", true);
                            Set(obstacle, "Position", from);
                        }
                    }
                }
            }
        }
        finally
        {
            stopCollections.Set();
            collector.Join();
            stopCollections.Dispose();
            areasField.SetValue(null, previousAreas);
        }
        if (PathfinderGrid.Build().Length != 2)
            throw new Exception("Runtime factory failed");
        PathfinderGrid.VerifyReference();
        PathfinderGrid.VerifyPatched();
        // The row walker keeps managed interior references. Exercise small,
        // movable grids while another thread repeatedly requests collections.
        using (var stop = new ManualResetEvent(false))
        {
            var initializerCollector = new Thread(delegate()
            {
                while (!stop.WaitOne(1))
                    GC.Collect(0);
            });
            initializerCollector.Start();
            try
            {
                for (int i = 0; i < 12; i++)
                    PathfinderGrid.VerifyReference();
            }
            finally
            {
                stop.Set();
                initializerCollector.Join();
            }
        }
        if (native && (PathfinderNative.Searches == 0 ||
            (PathfinderNative.Fallbacks > 0) != expectFallbacks))
            throw new Exception("Native search/fallback coverage did not match the requested test");
        Console.WriteLine((native ? "Native: " : "Managed: ") + checks +
            " full searches matched: paths, success, debug endpoints and every room tile's full state");
        Console.WriteLine("Native searches={0}, fallbacks={1}", PathfinderNative.Searches, PathfinderNative.Fallbacks);
        Console.WriteLine("Host call time including reflection: original {0:F2}ms, candidate {1:F2}ms",
            originalTicks * 1000.0 / Stopwatch.Frequency, candidateTicks * 1000.0 / Stopwatch.Frequency);
    }
}
