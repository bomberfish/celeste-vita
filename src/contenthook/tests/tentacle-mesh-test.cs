using System;
using System.Collections;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.Serialization;
using CelesteVita;

class TentacleMeshTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Assembly game, fna;
    static Type entityType, vectorType, vertexType;
    static MethodInfo original;

    static object Blank(Type type)
    {
        object result = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(result);
        return result;
    }

    static void Field(object value, string name, object data)
    {
        entityType.GetField(name, All).SetValue(value, data);
    }

    static object Field(object value, string name)
    {
        return entityType.GetField(name, All).GetValue(value);
    }

    static object Vector(float x, float y)
    {
        return Activator.CreateInstance(vectorType, x, y);
    }

    static object Fixture()
    {
        object entity = Blank(entityType);
        object scene = Blank(game.GetType("Monocle.Scene"));
        PropertyInfo sceneProperty = entityType.GetProperty("Scene");
        sceneProperty.DeclaringType.GetProperty("Scene", All).SetValue(entity, scene, null);
        Type textureType = fna.GetType("Microsoft.Xna.Framework.Graphics.Texture2D");
        object texture = Blank(textureType);
        textureType.GetProperty("Width").SetValue(texture, 512, null);
        textureType.GetProperty("Height").SetValue(texture, 256, null);
        Type virtualType = game.GetType("Monocle.VirtualTexture");
        object virtualTexture = Blank(virtualType);
        virtualType.GetField("Texture").SetValue(virtualTexture, texture);
        Type subType = game.GetType("Monocle.MTexture");
        Type rectType = fna.GetType("Microsoft.Xna.Framework.Rectangle");
        Array strips = Array.CreateInstance(subType, 10);
        for (int i = 0; i < 10; i++)
        {
            object sub = Blank(subType);
            subType.GetProperty("Texture").SetValue(sub, virtualTexture, null);
            subType.GetProperty("ClipRect").SetValue(sub,
                Activator.CreateInstance(rectType, 5 + i * 7, 17, 7, 13), null);
            strips.SetValue(sub, i);
        }
        var arms = (IList) Activator.CreateInstance(entityType.GetField("arms", All).FieldType);
        arms.Add(strips);
        var fillers = (IList) Activator.CreateInstance(entityType.GetField("fillers", All).FieldType);
        fillers.Add(strips.GetValue(0));
        Field(entity, "arms", arms);
        Field(entity, "fillers", fillers);
        return entity;
    }

    static void State(object entity, int seed, int count)
    {
        var random = new Random(seed);
        Type tentacleType = entityType.GetNestedType("Tentacle", All);
        Array tentacles = Array.CreateInstance(tentacleType, count);
        for (int i = 0; i < count; i++)
        {
            object tentacle = Activator.CreateInstance(tentacleType);
            foreach (string name in new[] { "Width", "Length", "WaveOffset", "LerpPercent" })
            {
                float value = (float) random.NextDouble();
                if (name == "Width") value = 4f + value * 16f;
                if (name == "Length") value = 32f + value * 64f;
                tentacleType.GetField(name).SetValue(tentacle, value);
            }
            tentacleType.GetField("Position").SetValue(tentacle,
                Vector(random.Next(-500, 500), random.Next(-500, 500)));
            tentacles.SetValue(tentacle, i);
        }
        Field(entity, "tentacles", tentacles);
        Field(entity, "tentacleCount", count);
        Field(entity, "outwards", Vector((float) Math.Sin(seed), (float) Math.Cos(seed)));
        object scene = entityType.GetProperty("Scene").GetValue(entity, null);
        scene.GetType().GetField("TimeActive").SetValue(scene, seed * 0.016f);
        Array vertices = Field(entity, "vertices") as Array;
        if (vertices == null || vertices.Length != count * 72)
            Field(entity, "vertices", Array.CreateInstance(vertexType, count * 72));
    }

    static byte[] Bytes(object entity)
    {
        Array vertices = (Array) Field(entity, "vertices");
        byte[] bytes = new byte[vertices.Length * Marshal.SizeOf(vertexType)];
        GCHandle pinned = GCHandle.Alloc(vertices, GCHandleType.Pinned);
        try { Marshal.Copy(pinned.AddrOfPinnedObject(), bytes, 0, bytes.Length); }
        finally { pinned.Free(); }
        return bytes;
    }

    static void Tint(object entity, int frame)
    {
        Array vertices = (Array) Field(entity, "vertices");
        object color = Activator.CreateInstance(fna.GetType("Microsoft.Xna.Framework.Color"),
            frame % 256, 89, 137, 255 - frame % 256);
        for (int i = 0; i < vertices.Length; i++)
        {
            object vertex = vertices.GetValue(i);
            vertexType.GetField("Color").SetValue(vertex, color);
            vertices.SetValue(vertex, i);
        }
    }

    static void Equal(object expected, object actual)
    {
        byte[] a = Bytes(expected), b = Bytes(actual);
        if (!Field(expected, "vertexCount").Equals(Field(actual, "vertexCount")) || a.Length != b.Length)
            throw new Exception("Vertex counts changed");
        for (int i = 0; i < a.Length; i++)
            if (a[i] != b[i]) throw new Exception("Vertex data changed at byte " + i);
    }

    static void Main(string[] args)
    {
        fna = Assembly.LoadFrom(Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        entityType = game.GetType("Celeste.ReflectionTentacles");
        vectorType = fna.GetType("Microsoft.Xna.Framework.Vector2");
        vertexType = fna.GetType("Microsoft.Xna.Framework.Graphics.VertexPositionColorTexture");
        original = entityType.GetMethod("UpdateVertices", All);
        if (TentacleMeshRender.Build().Length != 2 || TentacleMeshUpdate.Build().Length != 2)
            throw new Exception("Actual game methods did not rebuild");
        TentacleMeshRender.VerifyReference();
        TentacleMeshUpdate.VerifyReference();

        object expected = Fixture(), actual = Fixture();
        for (int frame = 1; frame <= 100; frame++)
        {
            int count = 2 + frame % 4;
            // Catch-up frames can run up to 29 updates before one render.
            for (int step = 0; step <= frame % 29; step++)
            {
                int seed = frame * 100 + step;
                State(expected, seed, count);
                State(actual, seed, count);
                original.Invoke(expected, null);
                TentacleMesh.Request(actual);
            }
            // Later entity updates may alter motion/clock; the mesh must still
            // use precisely the inputs from its most recent update request.
            Field(actual, "outwards", Vector(700f, -800f));
            Array particles = (Array) Field(actual, "tentacles");
            particles.SetValue(Activator.CreateInstance(particles.GetType().GetElementType()), 0);
            object scene = entityType.GetProperty("Scene").GetValue(actual, null);
            scene.GetType().GetField("TimeActive").SetValue(scene, 999999f);
            Tint(expected, frame);
            Tint(actual, frame);
            TentacleMesh.Prepare(actual);
            Equal(expected, actual);
            TentacleMesh.Prepare(actual);
            Equal(expected, actual);
        }
        Console.WriteLine("100 actual mesh comparisons passed: catch-up, later mutations, color fades, array resizing and repeated renders");
    }
}
