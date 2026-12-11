using System;
using System.Collections;
using System.IO;
using System.Reflection;
using System.Runtime.Serialization;
using CelesteVita;

class LightningEdgesTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Assembly game;
    static Type rendererType, entityType, vectorType, hookType;
    static MethodInfo toggle;
    static Delegate candidate;

    sealed class Fixture
    {
        public object Renderer, Camera, Hook;
        public IList Edges;
    }

    static object Blank(Type type)
    {
        object value = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(value);
        return value;
    }

    static object Vector(float x, float y)
    {
        return Activator.CreateInstance(vectorType, x, y);
    }

    static Fixture Make()
    {
        var fixture = new Fixture { Renderer = Blank(rendererType) };
        Type componentsType = game.GetType("Monocle.ComponentList");
        object components = Activator.CreateInstance(componentsType, All, null,
            new[] { fixture.Renderer }, null);
        entityType.GetProperty("Components", All).SetValue(fixture.Renderer, components, null);
        Action beforeRender = (Action) Delegate.CreateDelegate(typeof(Action), fixture.Renderer,
            rendererType.GetMethod("OnBeforeRender", All));
        fixture.Hook = Activator.CreateInstance(hookType, beforeRender);
        componentsType.GetMethod("Add", new[] { game.GetType("Monocle.Component") })
            .Invoke(components, new[] { fixture.Hook });
        object scene = Blank(game.GetType("Celeste.Level"));
        fixture.Camera = Activator.CreateInstance(game.GetType("Monocle.Camera"), 320, 180);
        scene.GetType().GetField("Camera").SetValue(scene, fixture.Camera);
        entityType.GetProperty("Scene", All).SetValue(fixture.Renderer, scene, null);

        FieldInfo edges = rendererType.GetField("edges", All);
        fixture.Edges = (IList) Activator.CreateInstance(edges.FieldType);
        edges.SetValue(fixture.Renderer, fixture.Edges);
        FieldInfo list = rendererType.GetField("list", All);
        list.SetValue(fixture.Renderer, Activator.CreateInstance(list.FieldType));
        Type edgeType = rendererType.GetNestedType("Edge", All);
        for (int i = 0; i < 12; i++)
        {
            object lightning = Blank(game.GetType("Celeste.Lightning"));
            object edge = Activator.CreateInstance(edgeType, lightning, Vector(-4, -8), Vector(20, 12));
            fixture.Edges.Add(edge);
        }
        return fixture;
    }

    static void Move(Fixture fixture, int seed)
    {
        var random = new Random(seed);
        fixture.Camera.GetType().GetProperty("Position").SetValue(fixture.Camera,
            Vector(random.Next(-500, 500), random.Next(-500, 500)), null);
        foreach (object edge in fixture.Edges)
        {
            object parent = edge.GetType().GetField("Parent").GetValue(edge);
            entityType.GetField("Position").SetValue(parent,
                Vector(random.Next(-600, 700), random.Next(-600, 700)));
        }
    }

    static string Visibility(Fixture fixture)
    {
        string result = "";
        foreach (object edge in fixture.Edges)
            result += (bool) edge.GetType().GetField("Visible").GetValue(edge) ? "1" : "0";
        return result;
    }

    static void Render(Fixture fixture)
    {
        ((Action) hookType.GetField("Callback").GetValue(fixture.Hook))();
    }

    static void Check(bool value, string message)
    {
        if (!value) throw new Exception(message);
    }

    static void Main(string[] args)
    {
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        rendererType = game.GetType("Celeste.LightningRenderer");
        entityType = game.GetType("Monocle.Entity");
        vectorType = entityType.GetField("Position").FieldType;
        hookType = game.GetType("Celeste.BeforeRenderHook");
        toggle = rendererType.GetMethod("ToggleEdges");
        Check(LightningEdges.Build().Length == 2, "Actual game hook did not build");
        LightningEdges.VerifyReference();
        candidate = (Delegate) typeof(LightningEdges).GetField("root", All).GetValue(null);

        Fixture expected = Make(), actual = Make(), other = Make();
        for (int frame = 1; frame <= 1000; frame++)
        {
            string previous = Visibility(actual);
            for (int step = 0; step <= frame % 29; step++)
            {
                Move(actual, frame * 100 + step);
                candidate.DynamicInvoke(actual.Renderer, false);
                Check(Visibility(actual) == previous, "Visibility was scanned during catch-up");
            }
            // The camera and hazards can move after the final request. Use their
            // final draw positions, including the camera's render-time shake.
            Move(actual, frame);
            Move(expected, frame);
            toggle.Invoke(expected.Renderer, new object[] { true });
            Render(actual);
            Check(Visibility(actual) == Visibility(expected), "Deferred visibility differs from immediate game scan");
            Render(actual);
            Check(Visibility(actual) == Visibility(expected), "Repeated render changed visibility");

            Move(other, -frame);
            candidate.DynamicInvoke(other.Renderer, false);
            Render(other);
            Check(Visibility(actual) == Visibility(expected), "Another renderer consumed this renderer's state");
        }

        Move(actual, 931);
        Move(expected, 931);
        candidate.DynamicInvoke(actual.Renderer, true);
        toggle.Invoke(expected.Renderer, new object[] { true });
        Check(Visibility(actual) == Visibility(expected), "Explicit immediate request was deferred");
        hookType.GetField("Visible").SetValue(actual.Hook, false);
        Check(!LightningEdges.Queue(actual.Renderer, false), "Invisible render callback accepted work");
        hookType.GetField("Visible").SetValue(actual.Hook, true);
        hookType.GetField("Callback").SetValue(actual.Hook, (Action) delegate { });
        Check(!LightningEdges.Queue(actual.Renderer, false), "Replaced callback accepted work");
        Console.WriteLine("1000 lightning frames passed: catch-up, moving camera/hazards, repeated renders, independent renderers and fallback guards");
    }
}
