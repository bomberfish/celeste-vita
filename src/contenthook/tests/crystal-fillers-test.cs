using System;
using System.Reflection;
using System.Runtime.Serialization;
using Celeste;
using CelesteVita;
using Microsoft.Xna.Framework;
using Microsoft.Xna.Framework.Graphics;
using Monocle;

static class CrystalFillersTest
{
    sealed class CustomImage : Image
    {
        public CustomImage(MTexture texture) : base(texture) { }
        public override void Render() { throw new Exception("Custom rendering must not be culled"); }
    }

    static object Empty(Type type)
    {
        object value = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(value);
        return value;
    }

    static void Set(object value, string name, object data)
    {
        Type owner = name == "Scene" && value is Entity ? typeof(Entity) : value.GetType();
        owner.GetProperty(name).GetSetMethod(true).Invoke(value, new[] { data });
    }

    static void Main()
    {
        var reference = CrystalFillers.GenerateBounds(typeof(Player).Assembly);
        if (CrystalFillers.Build().Length != 2) throw new Exception("Filler factory failed");
        CrystalFillers.VerifyReference();
        var factory = (Delegate) typeof(CrystalFillers).GetField("constructorRoot",
            BindingFlags.Static | BindingFlags.NonPublic).GetValue(null);
        var entity = (Entity) factory.DynamicInvoke(Vector2.Zero);
        var capture = CrystalFillers.GenerateBounds(typeof(Player).Assembly, entity.GetType(), true, true);
        var fixedShape = CrystalFillers.GenerateBounds(typeof(Player).Assembly, entity.GetType(), true);
        Func<object, bool> outside = CrystalFillers.Outside;
        var level = (Level) Empty(typeof(Level));
        level.Camera = new Camera(320, 180);
        var texture = new MTexture();
        var virtualTexture = (VirtualTexture) Empty(typeof(VirtualTexture));
        virtualTexture.Texture = (Texture2D) Empty(typeof(Texture2D));
        Set(texture, "Texture", virtualTexture);
        Set(texture, "ClipRect", new Rectangle(0, 0, 16, 16));
        Set(texture, "DrawOffset", new Vector2(3, 1));
        var image = new Image(texture);
        entity.Add(image);
        Set(entity, "Scene", level);
        var random = new Random(533);
        int culled = 0;
        for (int i = 0; i < 15000; i++)
        {
            level.Camera.Position = new Vector2(random.Next(-80000, 80001), random.Next(-80000, 80001));
            entity.Position = level.Camera.Position + new Vector2(random.Next(-2000, 2001), random.Next(-2000, 2001));
            image.Position = new Vector2(random.Next(-80, 81), random.Next(-80, 81));
            image.Origin = new Vector2(random.Next(-32, 33), random.Next(-32, 33));
            image.Scale = new Vector2((float) random.NextDouble() * 6 - 3, (float) random.NextDouble() * 6 - 3);
            image.Rotation = (float) random.NextDouble() * 12 - 6;
            Set(texture, "ClipRect", new Rectangle(0, 0, random.Next(1, 97), random.Next(1, 97)));
            Set(texture, "DrawOffset", new Vector2(random.Next(-32, 33), random.Next(-32, 33)));
            bool rejected = outside(entity);
            if (rejected != reference(entity)) throw new Exception("Type validation cache changed culling");
            if (!capture(entity)) throw new Exception("Valid connector shape was not captured");
            if (fixedShape(entity) && !rejected) throw new Exception("Captured shape exceeded the live culling bounds");
            // Construction fixes the local shape; position and camera remain
            // free to move, including the large offsets used by Summit.
            Vector2 originalPosition = entity.Position;
            entity.Position += new Vector2(531, -271);
            if (fixedShape(entity) && !reference(entity)) throw new Exception("Moving filler used stale world bounds");
            entity.Position = originalPosition;
            if (!rejected) continue;
            culled++;
            float left = float.PositiveInfinity, top = float.PositiveInfinity;
            float right = float.NegativeInfinity, bottom = float.NegativeInfinity;
            foreach (float x in new[] { 0f, (float) texture.ClipRect.Width })
            foreach (float y in new[] { 0f, (float) texture.ClipRect.Height })
            {
                Vector2 local = (new Vector2(x, y) - (image.Origin - texture.DrawOffset)) * image.Scale;
                float cos = (float) Math.Cos(image.Rotation), sin = (float) Math.Sin(image.Rotation);
                Vector2 point = entity.Position + image.Position +
                    new Vector2(local.X * cos - local.Y * sin, local.X * sin + local.Y * cos);
                left = Math.Min(left, point.X); right = Math.Max(right, point.X);
                top = Math.Min(top, point.Y); bottom = Math.Max(bottom, point.Y);
            }
            Vector2 camera = level.Camera.Position;
            if (right >= camera.X - 2 && left <= camera.X + 322 && bottom >= camera.Y - 2 && top <= camera.Y + 182)
                throw new Exception("Visible filler culled");
        }
        if (culled < 10000) throw new Exception("Insufficient far fillers exercised");
        entity.Position = level.Camera.Position + new Vector2(10000, 10000);
        image.Position = Vector2.Zero;
        image.Scale = Vector2.One;
        image.Rotation = 0;
        if (!outside(entity)) throw new Exception("Far filler not culled");
        var callback = new Component(false, true);
        Set(entity, "Scene", null);
        entity.Add(callback);
        Set(entity, "Scene", level);
        if (outside(entity)) throw new Exception("Extra component callback was skipped");
        Set(entity, "Scene", null);
        entity.Remove(callback);
        Set(entity, "Scene", level);
        if (!outside(entity)) throw new Exception("Removing callback did not restore culling");
        Set(entity, "Scene", null);
        var customImage = new CustomImage(texture);
        entity.Add(customImage);
        Set(entity, "Scene", level);
        if (outside(entity)) throw new Exception("Cached types hid a custom Image.Render");
        if (fixedShape(entity)) throw new Exception("Captured geometry hid a newly added callback");
        // A real virtual dispatch must retain the component callback too.
        image.Visible = false;
        bool callbackRan = false;
        try { entity.Render(); }
        catch (Exception error) { callbackRan = error.Message == "Custom rendering must not be culled"; }
        image.Visible = true;
        if (!callbackRan) throw new Exception("Filler override skipped its original component rendering");
        // ComponentList deliberately remains locked when a callback throws.
        typeof(ComponentList).GetProperty("LockMode", BindingFlags.Instance | BindingFlags.NonPublic)
            .GetSetMethod(true).Invoke(entity.Components, new object[] { 0 });
        Set(entity, "Scene", null);
        entity.Remove(customImage);
        Set(entity, "Scene", level);
        if (!outside(entity)) throw new Exception("Removing custom image did not restore culling");
        if (!fixedShape(entity)) throw new Exception("Changed component list did not fall back to live geometry");

        var owner = typeof(Component).GetProperty("Entity").GetSetMethod(true);
        owner.Invoke(image, new object[] { new Entity() });
        if (outside(entity)) throw new Exception("Cached types hid a changed image owner");
        owner.Invoke(image, new object[] { entity });
        level.Camera.Position = entity.Position;
        if (outside(entity)) throw new Exception("Camera entry used stale bounds");
        level.Camera.Position -= new Vector2(10000, 10000);
        level.Camera.Angle = 0.2f;
        if (outside(entity)) throw new Exception("Rotated camera was culled");
        var registered = (Entity) factory.DynamicInvoke(entity.Position);
        if (!(registered is ICrystalFiller)) throw new Exception("Factory omitted filler identity");
        registered.Add(new Image(texture));
        typeof(Entity).GetProperty("Scene").GetSetMethod(true).Invoke(registered, new object[] { level });
        level.Camera.Angle = 0;
        if (!CrystalFillers.Outside(registered)) throw new Exception("Registered filler not recognized");
        if (CrystalFillers.Outside(new Entity())) throw new Exception("Unrelated entity culled");
        Console.WriteLine("PASS: 15,000 rotated filler bounds cases; " + culled + " rejections, camera re-entry and callback guards");
    }
}
