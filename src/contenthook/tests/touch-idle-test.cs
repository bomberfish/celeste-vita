// Reflection-only input fixtures: no game assembly is required.
using System;
using System.Collections;
using System.Reflection;
using CelesteVita;

namespace Microsoft.Xna.Framework.Input
{
    public enum ButtonState { Released = 0, Pressed = 7 }
    public struct MouseState
    {
        public int X { get { Mouse.CoordinateReads++; return 100; } }
        public int Y { get { Mouse.CoordinateReads++; return 100; } }
        public ButtonState LeftButton { get { return Mouse.Button; } }
    }
    public static class Mouse
    {
        public static ButtonState Button;
        public static int CoordinateReads;
        public static MouseState GetState() { return new MouseState(); }
    }
}

namespace Monocle
{
    public static class Engine
    {
        public static int SceneReads;
        public static TestScene Current = new TestScene();
        public static TestScene Scene { get { SceneReads++; return Current; } }
    }
    public class TestScene
    {
        public IEnumerable Entities { get { return new object[0]; } }
    }
}

namespace Celeste
{
    public class Input { }
    public class OuiChapterSelect { }
}

static class TouchIdleTest
{
    static FieldInfo Field(string name)
    {
        return typeof(TouchMenu).GetField(name, BindingFlags.Static | BindingFlags.NonPublic);
    }
    static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }
    static void Tick()
    {
        TouchMenu.Tick(Assembly.GetExecutingAssembly());
        Check(!(bool)Field("s_broken").GetValue(null), "touch handler threw");
    }
    public static void Main()
    {
        // Ignore marker files on the host and exercise normal touch navigation.
        Field("s_checked").SetValue(null, true);
        Tick();
        Monocle.Engine.SceneReads = 0;
        Microsoft.Xna.Framework.Input.Mouse.CoordinateReads = 0;
        for (int i = 0; i < 240; i++) Tick();
        Check(Monocle.Engine.SceneReads == 0, "idle input scanned the scene");
        Check(Microsoft.Xna.Framework.Input.Mouse.CoordinateReads == 0,
              "idle input read unused coordinates");

        MethodInfo allocationMethod = typeof(GC).GetMethod("GetAllocatedBytesForCurrentThread");
        if (allocationMethod != null)
        {
            var allocated = (Func<long>) Delegate.CreateDelegate(typeof(Func<long>), allocationMethod);
            var step = (Action<Assembly>) Delegate.CreateDelegate(typeof(Action<Assembly>),
                typeof(TouchMenu).GetMethod("Step", BindingFlags.Static | BindingFlags.NonPublic));
            Assembly assembly = Assembly.GetExecutingAssembly();
            for (int i = 0; i < 100; i++) step(assembly);
            long before = allocated();
            for (int i = 0; i < 10000; i++) step(assembly);
            long bytes = allocated() - before;
            Check(bytes == 0, "idle mouse polling allocated " + bytes + " bytes");
            Console.WriteLine("PASS: 10000 idle input polls allocate no managed objects");
        }

        Microsoft.Xna.Framework.Input.Mouse.Button = Microsoft.Xna.Framework.Input.ButtonState.Pressed;
        Tick();
        Check((bool)Field("s_down").GetValue(null), "press was lost");
        Tick();
        Check((int)Field("s_frames").GetValue(null) == 1, "held contact was lost");
        Microsoft.Xna.Framework.Input.Mouse.Button = Microsoft.Xna.Framework.Input.ButtonState.Released;
        Tick();
        Check(!(bool)Field("s_down").GetValue(null), "release was lost");

        int reads = Monocle.Engine.SceneReads;
        Tick();
        Check(Monocle.Engine.SceneReads == reads, "release did not return to idle");

        // A chapter walk must continue after the finger is lifted. With no
        // chapter scene it must cancel, rather than stick forever behind idle.
        Field("s_iconTarget").SetValue(null, 2);
        Field("s_enterOnArrival").SetValue(null, true);
        Tick();
        Check(Monocle.Engine.SceneReads > reads, "pending chapter walk was skipped");
        Check((int)Field("s_iconTarget").GetValue(null) == -1, "walk was not cancelled");
        Check(!(bool)Field("s_enterOnArrival").GetValue(null), "stale chapter entry survived");
        Console.WriteLine("PASS: idle, press, hold, release and pending chapter navigation");
    }
}
