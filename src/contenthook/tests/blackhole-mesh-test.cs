using System;
using System.Collections;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using CelesteVita;

class BlackholeMeshTest
{
    const BindingFlags All = BindingFlags.Instance | BindingFlags.Static |
                             BindingFlags.Public | BindingFlags.NonPublic;
    static Assembly game, fna;
    static Type backdrop;

    static object Empty(Type type)
    {
        object result = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(result);
        return result;
    }

    static void Set(object target, string field, object value)
    {
        target.GetType().GetField(field, All).SetValue(target, value);
    }

    static object Get(object target, string field)
    {
        return target.GetType().GetField(field, All).GetValue(target);
    }

    static object Color(uint packed)
    {
        object color = Activator.CreateInstance(fna.GetType("Microsoft.Xna.Framework.Color"));
        color.GetType().GetProperty("PackedValue").SetValue(color, packed, null);
        return color;
    }

    static object MakeBackdrop()
    {
        object result = Empty(backdrop);
        foreach (FieldInfo field in backdrop.GetFields(All))
        {
            if (field.IsStatic)
                continue;
            if (field.FieldType.IsArray)
            {
                int[] size;
                switch (field.Name)
                {
                    case "streams": size = new[] { 50 }; break;
                    case "particles": size = new[] { 220 }; break;
                    case "spirals": size = new[] { 10 }; break;
                    case "streamVerts": size = new[] { 300 }; break;
                    case "spiralVerts": size = new[] { 720 }; break;
                    case "colorsLerpBlack":
                    case "colorsLerpTransparent": size = new[] { 3, 20 }; break;
                    default: size = new[] { 3 }; break;
                }
                field.SetValue(result, Array.CreateInstance(field.FieldType.GetElementType(), size));
            }
            else if (field.FieldType.FullName == "Microsoft.Xna.Framework.Color")
                field.SetValue(result, Color(0xff987645));
        }
        Set(result, "checkedFlag", true);
        Set(result, "ForceVisible", true);
        Set(result, "Direction", 1f);
        Set(result, "StrengthMultiplier", 1f);
        Set(result, "FadeAlphaMultiplier", 1f);
        foreach (string name in new[] { "colorsMild", "colorsWild" })
        {
            var colors = (Array) Get(result, name);
            for (int i = 0; i < 3; i++)
                colors.SetValue(Color((uint) (0xff234567 + i * 323244)), i);
        }
        foreach (string name in new[] { "streams", "particles", "spirals" })
        {
            var array = (Array) Get(result, name);
            for (int i = 0; i < array.Length; i++)
            {
                object value = array.GetValue(i);
                Set(value, "Percent", i * 0.003f);
                if (name == "streams") Set(value, "Speed", 0.2f + i * 0.001f);
                if (name != "spirals")
                    Set(value, "Normal", Activator.CreateInstance(
                        fna.GetType("Microsoft.Xna.Framework.Vector2"), 0.6f, 0.8f));
                array.SetValue(value, i);
            }
        }
        return result;
    }

    static void Compare(object expected, object actual, string path)
    {
        if (expected is Array)
        {
            var left = ((Array) expected).GetEnumerator();
            var right = ((Array) actual).GetEnumerator();
            int index = 0;
            while (left.MoveNext())
            {
                if (!right.MoveNext()) throw new Exception("Array truncated: " + path);
                Compare(left.Current, right.Current, path + "[" + index++ + "]");
            }
        }
        else if (expected is float)
        {
            if (BitConverter.ToInt32(BitConverter.GetBytes((float) expected), 0) !=
                BitConverter.ToInt32(BitConverter.GetBytes((float) actual), 0))
                throw new Exception("Float changed: " + path);
        }
        else if (expected != null && expected.GetType().IsValueType &&
                 !expected.GetType().IsPrimitive && !expected.GetType().IsEnum)
        {
            foreach (FieldInfo field in expected.GetType().GetFields(All))
                if (!field.IsStatic)
                    Compare(field.GetValue(expected), field.GetValue(actual), path + "." + field.Name);
        }
        else if (!Equals(expected, actual))
            throw new Exception("State changed: " + path);
    }

    static void Main(string[] args)
    {
        fna = Assembly.LoadFrom(Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        backdrop = game.GetType("Celeste.BlackholeBG");
        if (BlackholeMeshUpdate.Build().Length != 2 || BlackholeMeshRender.Build().Length != 2)
            throw new Exception("Supplied black-hole methods did not rebuild");
        BlackholeMeshUpdate.VerifyReference();
        BlackholeMeshRender.VerifyReference();
        MethodInfo original = backdrop.GetMethod("Update");
        Type sceneType = game.GetType("Monocle.Scene");
        Delegate update = (Delegate) typeof(BlackholeMesh).GetField("updateRoot", All).GetValue(null);
        object scene = Empty(game.GetType("Celeste.Level"));
        Type engine = game.GetType("Monocle.Engine");
        engine.GetProperty("DeltaTime").SetValue(null, 1f / 60f, null);
        FieldInfo random = game.GetType("Monocle.Calc").GetField("Random");
        object expected = MakeBackdrop(), actual = MakeBackdrop();
        float time = 0f;
        int steps = 0;
        for (int frame = 0; frame < 180; frame++)
        {
            int updates = 1 + frame % 29;
            for (int tick = 0; tick < updates; tick++)
            {
                steps++;
                time += 1f / 60f;
                sceneType.GetField("TimeActive").SetValue(scene, time);
                foreach (object target in new[] { expected, actual })
                {
                    int strength = steps / 100 % 4;
                    Set(target, "strength", Enum.ToObject(backdrop.GetField("strength", All).FieldType, strength));
                    // Exercise shrinking meshes between two displayed frames.
                    if (steps % 37 == 0) Set(target, "StrengthMultiplier", 1f + strength);
                    Set(target, "Direction", steps % 100 < 60 ? 1f : -1f);
                    Set(target, "FadeAlphaMultiplier", steps % 41 < 30 ? 1f : (steps % 11) * 0.1f);
                    if (steps % 79 == 0)
                        ((Array) Get(target, "colorsMild")).SetValue(Color((uint) steps), 1);
                    if (steps % 101 == 0)
                        Set(target, "colorsLerpBlack", Array.CreateInstance(
                            fna.GetType("Microsoft.Xna.Framework.Color"), 3, 20));
                }
                random.SetValue(null, new Random(steps));
                original.Invoke(expected, new[] { scene });
                int expectedRandom = ((Random) random.GetValue(null)).Next();
                random.SetValue(null, new Random(steps));
                update.DynamicInvoke(actual, scene);
                if (((Random) random.GetValue(null)).Next() != expectedRandom)
                    throw new Exception("Random stream changed");
                foreach (FieldInfo field in backdrop.GetFields(All))
                    if (!field.IsStatic && field.Name != "streamVerts" && field.Name != "spiralVerts")
                        Compare(field.GetValue(expected), field.GetValue(actual), field.Name);
            }

            // Changes made after Update must not leak into its deferred mesh.
            if (frame % 11 == 0)
                foreach (object target in new[] { expected, actual })
                {
                    Set(target, "StrengthMultiplier", 1f + frame % 4);
                    ((Array) Get(target, "colorsLerpBlack")).SetValue(Color(0xffabcdef), 1, 7);
                    Array streams = (Array) Get(target, "streams");
                    object stream = streams.GetValue(0);
                    Set(stream, "Percent", 0.73f);
                    streams.SetValue(stream, 0);
                }
            random.SetValue(null, new Random(frame));
            BlackholeMesh.Prepare(actual);
            if (((Random) random.GetValue(null)).Next() != new Random(frame).Next())
                throw new Exception("Drawing advanced the random stream");
            foreach (FieldInfo field in backdrop.GetFields(All))
                if (!field.IsStatic)
                    Compare(field.GetValue(expected), field.GetValue(actual), field.Name);
            BlackholeMesh.Prepare(actual);
        }
        var assembly = AppDomain.CurrentDomain.DefineDynamicAssembly(
            new AssemblyName("CustomMeshBackdrop"), AssemblyBuilderAccess.Run);
        Type subclass = assembly.DefineDynamicModule("main").DefineType(
            "CustomBlackhole", TypeAttributes.Public, backdrop).CreateType();
        if (BlackholeMesh.CanDefer(Empty(subclass)))
            throw new Exception("Subclass should retain immediate geometry");
        Console.WriteLine(steps + " actual-game updates across 180 rendered frames match: full vertices, " +
            "particle state and random stream; 1-29 updates/frame, strength/fade transitions, " +
            "palette/table changes and post-update mutation snapshots passed.");
    }
}
