using System;
using System.Collections;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.Serialization;
using CelesteVita;

class BlackholeColorsTest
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
        else if (!Equals(expected, actual))
            throw new Exception("State changed: " + path);
    }

    static void Main(string[] args)
    {
        fna = Assembly.LoadFrom(Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        backdrop = game.GetType("Celeste.BlackholeBG");
        if (BlackholeColors.Build().Length != 2)
            throw new Exception("Supplied game method did not rebuild");
        BlackholeColors.VerifyReference();
        MethodInfo original = backdrop.GetMethod("Update");
        Type sceneType = game.GetType("Monocle.Scene");
        Delegate update = BlackholeColors.Generate(original).CreateDelegate(
            Expression.GetActionType(backdrop, sceneType));
        object scene = Empty(game.GetType("Celeste.Level"));
        Type engine = game.GetType("Monocle.Engine");
        engine.GetProperty("DeltaTime").SetValue(null, 1f / 60f, null);
        FieldInfo random = game.GetType("Monocle.Calc").GetField("Random");
        object expected = MakeBackdrop(), actual = MakeBackdrop();
        float time = 0f;
        for (int frame = 0; frame < 1500; frame++)
        {
            time += 1f / 60f;
            sceneType.GetField("TimeActive").SetValue(scene, time);
            foreach (object target in new[] { expected, actual })
            {
                Set(target, "strength", Enum.ToObject(backdrop.GetField("strength", All).FieldType,
                    frame / 300 % 4));
                Set(target, "Direction", frame % 100 < 60 ? 1f : -1f);
                Set(target, "FadeAlphaMultiplier", frame % 41 < 30 ? 1f : (frame % 11) * 0.1f);
                if (frame % 79 == 0)
                    ((Array) Get(target, "colorsMild")).SetValue(Color((uint) frame), 1);
                if (frame % 101 == 0)
                    Set(target, "colorsLerpBlack", Array.CreateInstance(
                        fna.GetType("Microsoft.Xna.Framework.Color"), 3, 20));
            }
            random.SetValue(null, new Random(frame));
            original.Invoke(expected, new[] { scene });
            int expectedRandom = ((Random) random.GetValue(null)).Next();
            random.SetValue(null, new Random(frame));
            update.DynamicInvoke(actual, scene);
            if (((Random) random.GetValue(null)).Next() != expectedRandom)
                throw new Exception("Random stream changed");
            foreach (FieldInfo field in backdrop.GetFields(All))
                if (!field.IsStatic)
                    Compare(field.GetValue(expected), field.GetValue(actual), field.Name);
        }

        if (!BlackholeColors.NeedColors(true, MakeBackdrop()))
            throw new Exception("Independent background reused another instance's tables");
        var assembly = AppDomain.CurrentDomain.DefineDynamicAssembly(
            new AssemblyName("CustomBackdrop"), AssemblyBuilderAccess.Run);
        Type subclass = assembly.DefineDynamicModule("main").DefineType(
            "CustomBlackhole", TypeAttributes.Public, backdrop).CreateType();
        object custom = Empty(subclass);
        if (!BlackholeColors.NeedColors(true, custom))
            throw new Exception("Subclass should retain its original colour updates");
        Console.WriteLine("1500 actual-game updates match: colours, vertices, particle state and random stream; " +
                          "strength/fade changes, palette edits, replaced tables and instance guards passed");
    }
}
