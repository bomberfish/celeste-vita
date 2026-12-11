using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Security.Cryptography;
using CelesteVita;

namespace Microsoft.Xna.Framework
{
    public struct Vector2
    {
        public float X, Y;
        public Vector2(float x, float y) { X = x; Y = y; }
    }
}

namespace Celeste
{
    public class Camera
    {
        public float X { get; set; }
        public float Y { get; set; }
        public float Zoom { get; set; } = 1f;
        public float Angle { get; set; }
    }
    public class Level { public Camera Camera = new Camera(); }
    public class SeekerBarrier
    {
        public object Scene { get; set; } = new Level();
        public float Left { get; set; }
        public float Top { get; set; }
        public float Right { get { return Left + 24f; } }
        public float Bottom { get { return Top + 24f; } }
        public int PhysicalUpdates, FlashUpdates;
        public List<Microsoft.Xna.Framework.Vector2> particles =
            new List<Microsoft.Xna.Framework.Vector2> { new Microsoft.Xna.Framework.Vector2(3f, 7f) };

        public virtual void Update()
        {
            FlashUpdates++;
            for (int i = 0, count = particles.Count; i < count; i++)
                particles[i] = new Microsoft.Xna.Framework.Vector2(particles[i].X, particles[i].Y + 1f);
            PhysicalUpdates++;
        }
    }
    public class CustomBarrier : SeekerBarrier { }
}

class BarrierParticlesTest
{
    static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    static void Main(string[] args)
    {
        var update = (Action<Celeste.SeekerBarrier>) BarrierParticles.Generate(
            typeof(Celeste.SeekerBarrier).GetMethod("Update")).CreateDelegate(typeof(Action<Celeste.SeekerBarrier>));
        float[] xs = { -41f, -40f, -16f, 0f, 320f, 336f, 337f };
        float[] ys = { -41f, -40f, -16f, 0f, 180f, 196f, 197f };
        foreach (float x in xs)
        foreach (float y in ys)
        {
            var barrier = new Celeste.SeekerBarrier { Left = x, Top = y };
            bool outside = x + 24f < -16f || x > 336f || y + 24f < -16f || y > 196f;
            update(barrier);
            Check(barrier.PhysicalUpdates == 1 && barrier.FlashUpdates == 1, "Nonparticle work was skipped");
            Check(barrier.particles[0].Y == (outside ? 7f : 8f), "Camera-margin classification changed");
            barrier.Left = barrier.Top = 0f;
            update(barrier);
            Check(barrier.particles[0].Y == (outside ? 8f : 9f), "Particle update did not resume in view");
        }
        var custom = new Celeste.CustomBarrier { Left = 999f };
        update(custom);
        Check(custom.particles[0].Y == 8f, "Subclass was culled");
        var angled = new Celeste.SeekerBarrier { Left = 999f };
        ((Celeste.Level) angled.Scene).Camera.Angle = 0.1f;
        update(angled);
        Check(angled.particles[0].Y == 8f, "Rotated camera was culled");
        var zoomed = new Celeste.SeekerBarrier { Left = 999f };
        ((Celeste.Level) zoomed.Scene).Camera.Zoom = 0.5f;
        update(zoomed);
        Check(zoomed.particles[0].Y == 8f, "Zoomed camera was culled");
        var noCamera = new Celeste.SeekerBarrier { Left = 999f };
        ((Celeste.Level) noCamera.Scene).Camera = null;
        update(noCamera);
        Check(noCamera.particles[0].Y == 8f, "Missing camera did not retain original update");

        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        Check(BarrierParticles.Build().Length == 2, "Actual barrier method did not rebuild");
        BarrierParticles.VerifyReference();
        using (var sha = SHA256.Create())
        {
            byte[] body = game.GetType("Celeste.SeekerBarrier").GetMethod("Update").GetMethodBody().GetILAsByteArray();
            Console.WriteLine("SeekerBarrier.Update SHA256 " + BitConverter.ToString(sha.ComputeHash(body)).Replace("-", "").ToLowerInvariant());
        }
        Console.WriteLine("49 camera-boundary cases, re-entry, physical updates, unusual cameras and actual game entry passed");
    }
}
