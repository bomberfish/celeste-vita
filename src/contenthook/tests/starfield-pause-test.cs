using System;
using System.IO;
using System.Reflection;
using CelesteVita;

namespace Fixture
{
    public class Scene { public bool Visible; }
    public class Backdrop
    {
        public bool Visible;
        public int VisibilityChecks;
        public virtual void Update(Scene scene)
        {
            VisibilityChecks++;
            Visible = scene.Visible;
        }
    }
    public class Starfield : Backdrop
    {
        public float[] Stars = new float[128];
        public override void Update(Scene scene)
        {
            base.Update(scene);
            for (int i = 0; i < Stars.Length; i++)
                Stars[i] += i * 0.016f;
        }
    }
    public class CustomStarfield : Starfield { }
}

class StarfieldPauseTest
{
    static void Main(string[] args)
    {
        var update = (Action<Fixture.Starfield, Fixture.Scene>) StarfieldPause.Generate(
            typeof(Fixture.Starfield).GetMethod("Update")).CreateDelegate(
                typeof(Action<Fixture.Starfield, Fixture.Scene>));
        var actual = new Fixture.Starfield();
        var expected = new Fixture.Starfield();
        var scene = new Fixture.Scene();
        for (int i = 0; i < 1000; i++)
        {
            scene.Visible = i % 7 < 3;
            update(actual, scene);
            if (scene.Visible) expected.Update(scene);
            if (actual.VisibilityChecks != i + 1 || actual.Visible != scene.Visible)
                throw new Exception("Visibility updates were skipped");
            for (int j = 0; j < actual.Stars.Length; j++)
                if (actual.Stars[j] != expected.Stars[j])
                    throw new Exception("Visible animation changed or hidden animation advanced");
        }
        var custom = new Fixture.CustomStarfield();
        scene.Visible = false;
        update(custom, scene);
        if (custom.Stars[1] == 0f) throw new Exception("Subclass animation was paused");

        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly.LoadFrom(Path.GetFullPath(args[1]));
        if (StarfieldPause.Build().Length != 2)
            throw new Exception("Actual game method did not rebuild");
        StarfieldPause.VerifyReference();
        Console.WriteLine("1000 hide/show updates, subclass fallback and actual game entry passed");
    }
}
