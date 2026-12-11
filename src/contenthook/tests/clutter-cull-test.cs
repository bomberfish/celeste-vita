using System;
using System.Collections;
using System.Collections.Generic;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using CelesteVita;

class ClutterCullTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Assembly game, fna;
    static Type blockType, entityType, vectorType;

    static object Empty(Type type)
    {
        object result = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(result);
        return result;
    }

    static object Get(object target, string name)
    {
        FieldInfo field = target.GetType().GetField(name, All);
        return field != null ? field.GetValue(target)
            : target.GetType().GetProperty(name, All).GetValue(target, null);
    }

    static void Set(object target, string name, object value)
    {
        for (Type type = target.GetType(); type != null; type = type.BaseType)
        {
            FieldInfo field = type.GetField(name, All | BindingFlags.DeclaredOnly);
            if (field != null) { field.SetValue(target, value); return; }
            PropertyInfo property = type.GetProperty(name, All | BindingFlags.DeclaredOnly);
            if (property != null && property.GetSetMethod(true) != null)
            {
                property.SetValue(target, value, null);
                return;
            }
        }
        throw new Exception("Missing member " + name);
    }

    static object Vector(float x, float y)
    {
        return Activator.CreateInstance(vectorType, x, y);
    }

    static object Make(float x, float y)
    {
        object texture = Empty(fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D"));
        Set(texture, "Width", 1024);
        Set(texture, "Height", 512);
        object virtualTexture = Empty(game.GetType("Monocle.VirtualTexture"));
        Set(virtualTexture, "Texture", texture);
        object tile = Empty(game.GetType("Monocle.MTexture"));
        Set(tile, "Texture", virtualTexture);
        Set(tile, "Width", 16);
        Set(tile, "Height", 16);
        Set(tile, "ClipRect", Activator.CreateInstance(
            fna.GetType("Microsoft.Xna.Framework.Rectangle"), 11, 13, 16, 16));
        object block = Activator.CreateInstance(blockType, Vector(x, y), tile,
            Enum.ToObject(blockType.GetField("BlockColor").FieldType, 0));
        object scene = Empty(game.GetType("Celeste.Level"));
        Set(scene, "Camera", Activator.CreateInstance(game.GetType("Monocle.Camera"), 320, 180));
        object tracker = Empty(game.GetType("Monocle.Tracker"));
        PropertyInfo entities = tracker.GetType().GetProperty("Entities");
        var dictionary = (IDictionary) Activator.CreateInstance(entities.PropertyType);
        dictionary.Add(game.GetType("Celeste.Player"),
            Activator.CreateInstance(typeof(List<>).MakeGenericType(entityType)));
        entities.SetValue(tracker, dictionary, null);
        Set(scene, "Tracker", tracker);
        Set(block, "Scene", scene);
        return block;
    }

    static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    static void CheckContact(MethodInfo original)
    {
        Delegate contact = ClutterCull.Generate(original, false, true)
            .CreateDelegate(Expression.GetActionType(blockType));
        object expected = Make(40f, 60f), actual = Make(40f, 60f);
        object belowExpected = Make(40f, 76f), belowActual = Make(40f, 76f);
        ((IList) Get(expected, "Below")).Add(belowExpected);
        ((IList) Get(actual, "Below")).Add(belowActual);
        object[] players = new object[2];
        object[] blocks = { expected, actual };
        for (int i = 0; i < blocks.Length; i++)
        {
            object player = Empty(game.GetType("Celeste.Player"));
            Set(player, "Collider", Activator.CreateInstance(game.GetType("Monocle.Hitbox"),
                8f, 11f, 0f, 0f));
            Set(player, "StateMachine", Empty(game.GetType("Monocle.StateMachine")));
            var entities = (IDictionary) Get(Get(Get(blocks[i], "Scene"), "Tracker"), "Entities");
            ((IList) entities[player.GetType()]).Add(player);
            players[i] = player;
        }

        int weighted = 0;
        for (int trial = 0; trial < 6400; trial++)
        {
            int sides = trial % 8;
            // Cover each contact face, exact edge boundaries, climbing and
            // normal states, delays, grounded pieces and recursive weighting.
            float x = 32f + (trial / 8 % 25);
            float y = 47f + (trial / 200 % 20);
            for (int i = 0; i < blocks.Length; i++)
            {
                Set(blocks[i], "TopSideOpen", (sides & 1) != 0);
                Set(blocks[i], "LeftSideOpen", (sides & 2) != 0);
                Set(blocks[i], "RightSideOpen", (sides & 4) != 0);
                Set(blocks[i], "OnTheGround", trial % 17 == 0);
                Set(blocks[i], "floatDelay", trial % 13 == 0 ? 0.1f : 0f);
                Set(blocks[i], "floatTarget", -1.25f);
                Set(players[i], "Position", Vector(x, y));
                Set(Get(players[i], "StateMachine"), "state", trial / 3200);
            }
            Set(belowExpected, "floatDelay", 0f);
            Set(belowActual, "floatDelay", 0f);
            original.Invoke(expected, null);
            contact.DynamicInvoke(actual);
            foreach (string field in new[] { "floatTimer", "floatDelay", "floatTarget" })
            {
                Check(Equals(Get(expected, field), Get(actual, field)), "Contact changed " + field);
                Check(Equals(Get(belowExpected, field), Get(belowActual, field)),
                    "Contact propagation changed " + field);
            }
            Check(Equals(Get(Get(expected, "Image"), "Position"), Get(Get(actual, "Image"), "Position")),
                "Contact image response changed");
            if ((float) Get(belowActual, "floatDelay") > 0f)
                weighted++;
        }
        Check(weighted > 50, "Contact fixture did not exercise WeightDown");
        Console.WriteLine("PASS: 6400 contact comparisons, including " + weighted + " recursive weights");
    }

    static byte[] Bytes(Array values)
    {
        var result = new byte[96];
        GCHandle pinned = GCHandle.Alloc(values, GCHandleType.Pinned);
        try { Marshal.Copy(pinned.AddrOfPinnedObject(), result, 0, result.Length); }
        finally { pinned.Free(); }
        return result;
    }

    static void Main(string[] args)
    {
        fna = Assembly.LoadFrom(Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        blockType = game.GetType("Celeste.ClutterBlock");
        entityType = game.GetType("Monocle.Entity");
        vectorType = fna.GetType("Microsoft.Xna.Framework.Vector2");
        game.GetType("Monocle.Engine").GetProperty("DeltaTime", All).SetValue(null, 1f / 60f, null);
        Check(ClutterCullUpdate.Build().Length == 2 && ClutterCullRender.Build().Length == 2,
            "Clutter setup failed");
        ClutterCullUpdate.VerifyReference();
        ClutterCullRender.VerifyReference();
        MethodInfo originalUpdate = blockType.GetMethod("Update");
        MethodInfo originalRender = entityType.GetMethod("Render");
        CheckContact(originalUpdate);
        Delegate update = ClutterCull.Generate(originalUpdate).CreateDelegate(Expression.GetActionType(blockType));
        Delegate render = ClutterCull.Generate(originalRender).CreateDelegate(Expression.GetActionType(entityType));

        object hidden = Make(1000f, 100f);
        for (int i = 0; i < 120; i++) update.DynamicInvoke(hidden);
        Check((float) Get(hidden, "floatTimer") == 0f, "Hidden animation did not pause");
        Set(Get(Get(hidden, "Scene"), "Camera"), "X", 900f);
        update.DynamicInvoke(hidden);
        Check((float) Get(hidden, "floatTimer") > 0f, "Animation did not resume");

        object expected = Make(40f, 60f), actual = Make(40f, 60f);
        for (int i = 0; i < 600; i++)
        {
            originalUpdate.Invoke(expected, null);
            update.DynamicInvoke(actual);
            foreach (string field in new[] { "floatTimer", "floatDelay", "floatTarget", "Position", "Collidable" })
                Check(Equals(Get(expected, field), Get(actual, field)), "Visible update changed " + field);
            Check(Equals(Get(Get(expected, "Image"), "Position"), Get(Get(actual, "Image"), "Position")),
                "Visible image animation changed");
        }

        Type batchType = fna.GetType("Microsoft.Xna.Framework.Graphics.SpriteBatch");
        object batch = Empty(batchType);
        FieldInfo vertices = batchType.GetField("vertexInfo", All);
        Array vertexData = Array.CreateInstance(vertices.FieldType.GetElementType(), 8);
        vertices.SetValue(batch, vertexData);
        Set(batch, "textureInfo", Array.CreateInstance(fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D"), 8));
        Set(batch, "beginCalled", true);
        PropertyInfo drawBatch = game.GetType("Monocle.Draw").GetProperty("SpriteBatch");
        object previousBatch = drawBatch.GetValue(null, null);
        var random = new Random(170917);
        int discarded = 0;
        try
        {
            drawBatch.GetSetMethod(true).Invoke(null, new[] { batch });
            object block = Make(0, 0);
            object image = Get(block, "Image");
            object tile = Get(image, "Texture");
            object camera = Get(Get(block, "Scene"), "Camera");
            for (int i = 0; i < 3000; i++)
            {
                float cx = random.Next(-3000, 3000) + 0.25f;
                float cy = random.Next(-3000, 3000) + 0.5f;
                Set(camera, "Position", Vector(cx, cy));
                Set(block, "Position", Vector(cx + random.Next(-200, 600), cy + random.Next(-200, 450)));
                Set(image, "Position", Vector(2f, -1.5f));
                Set(image, "Origin", Vector(random.Next(-12, 12), random.Next(-12, 12)));
                Set(tile, "DrawOffset", Vector(random.Next(-6, 6), random.Next(-6, 6)));
                Set(image, "Rotation", i % 11 == 0 ? 0.3f : 0f);
                Set(image, "Scale", i % 13 == 0 ? Vector(-1, 2) : Vector(1, 1));
                Set(batch, "numSprites", 0);
                originalRender.Invoke(block, null);
                byte[] reference = Bytes(vertexData);
                object quad = vertexData.GetValue(0);
                Set(batch, "numSprites", 0);
                render.DynamicInvoke(block);
                if ((int) Get(batch, "numSprites") == 0)
                {
                    float minX = float.PositiveInfinity, maxX = float.NegativeInfinity;
                    float minY = float.PositiveInfinity, maxY = float.NegativeInfinity;
                    for (int corner = 0; corner < 4; corner++)
                    {
                        object point = Get(quad, "Position" + corner);
                        float x = (float) Get(point, "X"), y = (float) Get(point, "Y");
                        minX = Math.Min(minX, x); maxX = Math.Max(maxX, x);
                        minY = Math.Min(minY, y); maxY = Math.Max(maxY, y);
                    }
                    Check(maxX < cx - 15f || minX > cx + 335f || maxY < cy - 15f || minY > cy + 195f,
                        "Culled quad overlaps the camera margin");
                    discarded++;
                }
                else
                    Check(BitConverter.ToString(reference) == BitConverter.ToString(Bytes(vertexData)),
                        "Retained vertex data changed");
            }
        }
        finally
        {
            drawBatch.GetSetMethod(true).Invoke(null, new[] { previousBatch });
        }
        Check(discarded > 1000, "Offscreen test did not exercise culling");

        foreach (string mode in new[] { "zoom", "origin", "rotation", "extra", "pending", "nullscene" })
        {
            object block = Make(1000, 100);
            object camera = Get(Get(block, "Scene"), "Camera");
            object components = Get(block, "Components");
            if (mode == "zoom") Set(camera, "Zoom", 2f);
            if (mode == "origin") Set(camera, "Origin", Vector(160, 90));
            if (mode == "rotation") Set(camera, "Angle", 0.5f);
            if (mode == "nullscene") Set(block, "Scene", null);
            if (mode == "extra" || mode == "pending")
            {
                if (mode == "pending") Set(components, "LockMode", Enum.ToObject(Get(components, "LockMode").GetType(), 1));
                Type component = game.GetType("Monocle.Component");
                object scene = Get(block, "Scene");
                Set(block, "Scene", null);
                components.GetType().GetMethod("Add", new[] { component }).Invoke(components,
                    new[] { Activator.CreateInstance(component, true, true) });
                Set(block, "Scene", scene);
            }
            Check(!ClutterCull.Outside(block), "Unsupported state culled: " + mode);
        }
        Console.WriteLine("3000 actual-game sprite comparisons passed (" + discarded + " offscreen), " +
            "600 visible updates, animation resume, camera transforms and component fallback checks passed.");
    }
}
