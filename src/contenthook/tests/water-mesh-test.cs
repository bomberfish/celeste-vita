using System;
using System.Collections;
using System.Reflection;
using System.Runtime.InteropServices;
using CelesteVita;

class WaterMeshTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Type surface, vector, color;
    static FieldInfo random, mesh, rayColor;
    static MethodInfo update, delta, ripple;
    static int frames, steps;

    static object Get(object owner, string name)
    {
        return owner.GetType().GetField(name, All).GetValue(owner);
    }

    static void Set(object owner, string name, object value)
    {
        owner.GetType().GetField(name, All).SetValue(owner, value);
    }

    static object Vec(float x, float y)
    {
        return Activator.CreateInstance(vector, x, y);
    }

    static object Color(uint packed)
    {
        object value = Activator.CreateInstance(color);
        color.GetProperty("PackedValue").SetValue(value, packed, null);
        return value;
    }

    static void CompareState(object expected, object actual)
    {
        foreach (FieldInfo field in expected.GetType().GetFields(All))
        {
            if (field.IsStatic || field.Name == "mesh") continue;
            object left = field.GetValue(expected), right = field.GetValue(actual);
            if (left is IList)
            {
                var a = (IList) left;
                var b = (IList) right;
                if (a.Count != b.Count) throw new Exception("Water list count changed");
                for (int i = 0; i < a.Count; i++) CompareState(a[i], b[i]);
            }
            else if (!Equals(left, right))
                throw new Exception("Water state changed: " + field.Name);
        }
    }

    static void CompareMesh(object expected, object actual)
    {
        Array left = (Array) mesh.GetValue(expected), right = (Array) mesh.GetValue(actual);
        if (left.Length != right.Length) throw new Exception("Mesh size changed");
        byte[] a = Bytes(left), b = Bytes(right);
        for (int i = 0; i < a.Length; i++)
            if (a[i] != b[i])
                throw new Exception("Mesh byte changed at " + i + " of " + a.Length);
        frames++;
    }

    static byte[] Bytes(Array vertices)
    {
        byte[] result = new byte[vertices.Length * Marshal.SizeOf(vertices.GetType().GetElementType())];
        GCHandle pinned = GCHandle.Alloc(vertices, GCHandleType.Pinned);
        try { Marshal.Copy(pinned.AddrOfPinnedObject(), result, 0, result.Length); }
        finally { pinned.Free(); }
        return result;
    }

    public static float DifferentEase(float value) { return value * 0.25f; }

    static void Main(string[] args)
    {
        Assembly fna = Assembly.LoadFrom(args[0]);
        Assembly game = Assembly.LoadFrom(args[1]);
        surface = game.GetType("Celeste.Water+Surface", true);
        vector = fna.GetType("Microsoft.Xna.Framework.Vector2", true);
        color = fna.GetType("Microsoft.Xna.Framework.Color", true);
        random = game.GetType("Monocle.Calc").GetField("Random");
        mesh = surface.GetField("mesh", All);
        rayColor = game.GetType("Celeste.Water").GetField("RayTopColor");
        update = surface.GetMethod("Update");
        ripple = surface.GetMethod("DoRipple");
        delta = game.GetType("Monocle.Engine").GetProperty("DeltaTime", All).GetSetMethod(true);
        WaterMesh.Initialize(game);
        object originalRandom = random.GetValue(null), originalColor = rayColor.GetValue(null);
        Type ease = game.GetType("Monocle.Ease");
        FieldInfo cubeIn = ease.GetField("CubeIn"), cubeOut = ease.GetField("CubeOut");
        object originalIn = cubeIn.GetValue(null);
        var outDelegate = (Delegate) cubeOut.GetValue(null);
        FieldInfo inner = outDelegate.Target.GetType().GetField("easer", All);
        object originalInner = inner.GetValue(outDelegate.Target);
        Delegate different = Delegate.CreateDelegate(cubeIn.FieldType,
            typeof(WaterMeshTest).GetMethod("DifferentEase"));
        try
        {
            foreach (int width in new[] { 4, 16, 64, 320, 608, 1920 })
            foreach (object direction in new[] { Vec(0f, -1f), Vec(0f, 1f), Vec(0.6f, -0.8f) })
            {
                Console.WriteLine("Checking width " + width + " direction " + direction);
                var leftRandom = new Random(731);
                var rightRandom = new Random(731);
                random.SetValue(null, leftRandom);
                object expected = Activator.CreateInstance(surface, Vec(-71f, 35f), direction, (float) width, 176f);
                random.SetValue(null, rightRandom);
                object actual = Activator.CreateInstance(surface, Vec(-71f, 35f), direction, (float) width, 176f);
                for (int frame = 0; frame < 16; frame++)
                {
                    int count = frame == 15 ? 29 : frame % 8 + 1;
                    for (int step = 0; step < count; step++)
                    {
                        float dt = frame % 5 == 0 ? 0.2f : (1f + step % 2) / 60f;
                        delta.Invoke(null, new object[] { dt });
                        rayColor.SetValue(null, Color((uint) (0x5f778899 + frame)));
                        if (step == 0)
                        {
                            random.SetValue(null, leftRandom);
                            ripple.Invoke(expected, new[] { Vec(frame * 13f - 100f, 35f), (object) 0.8f });
                            random.SetValue(null, rightRandom);
                            ripple.Invoke(actual, new[] { Vec(frame * 13f - 100f, 35f), (object) 0.8f });
                        }
                        // Exercise repeated updates before drawing and a shrinking ray list.
                        if (frame == 7 && step == 1)
                        {
                            IList a = (IList) Get(expected, "Rays"), b = (IList) Get(actual, "Rays");
                            if (a.Count > 2) { a.RemoveAt(a.Count - 1); b.RemoveAt(b.Count - 1); }
                        }
                        if (frame == 9 && step == 0)
                        {
                            IList a = (IList) Get(expected, "Rays"), b = (IList) Get(actual, "Rays");
                            if (a.Count > 1) { a[1] = a[0]; b[1] = b[0]; }
                        }
                        if ((frame == 2 || frame == 5 || frame == 11) && step == 0)
                        {
                            foreach (object value in new[] { expected, actual })
                            {
                                IList ripples = (IList) Get(value, "Ripples");
                                if (ripples.Count > 0)
                                    Set(ripples[0], "Height", frame == 5 ? float.NaN :
                                        frame == 2 ? -0.4f : float.Epsilon);
                            }
                        }
                        random.SetValue(null, leftRandom);
                        update.Invoke(expected, null);
                        random.SetValue(null, rightRandom);
                        WaterMesh.Request(actual);
                        CompareState(expected, actual);
                        steps++;
                    }
                    // Interactions happen after Surface.Update in the real Water.Update.
                    foreach (object value in new[] { expected, actual })
                    {
                        IList tensions = (IList) Get(value, "Tensions");
                        if (tensions.Count == 0)
                            tensions.Add(Activator.CreateInstance(game.GetType("Celeste.Water+Tension")));
                        Set(tensions[0], "Position", frame * 3f);
                        Set(tensions[0], "Strength", frame == 12 ? float.PositiveInfinity :
                            frame == 9 ? -0.3f : 0.3f);
                        Set(value, "Position", Vec(-71f + frame, 35f));
                    }
                    rayColor.SetValue(null, Color(0xff000000));
                    cubeIn.SetValue(null, different);
                    inner.SetValue(outDelegate.Target, different);
                    WaterMesh.Prepare(actual);
                    cubeIn.SetValue(null, originalIn);
                    inner.SetValue(outDelegate.Target, originalInner);
                    CompareMesh(expected, actual);
                    WaterMesh.Prepare(actual);
                    CompareMesh(expected, actual);
                    if (leftRandom.NextDouble() != rightRandom.NextDouble())
                        throw new Exception("Water changed the random stream");
                }
                // Modified easing uses the complete original update immediately.
                cubeIn.SetValue(null, different);
                random.SetValue(null, leftRandom);
                update.Invoke(expected, null);
                random.SetValue(null, rightRandom);
                WaterMesh.Request(actual);
                CompareState(expected, actual);
                CompareMesh(expected, actual);
                cubeIn.SetValue(null, originalIn);
            }
        }
        finally
        {
            random.SetValue(null, originalRandom);
            rayColor.SetValue(null, originalColor);
            cubeIn.SetValue(null, originalIn);
            inner.SetValue(outDelegate.Target, originalInner);
        }
        Console.WriteLine("PASS: " + steps + " complete state comparisons; " + frames +
            " exact meshes, including deferred interactions, ray aliases, list edits, colors and easing fallback");
    }
}
