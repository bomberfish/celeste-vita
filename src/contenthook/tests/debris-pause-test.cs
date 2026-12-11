using System;
using System.Collections;
using System.IO;
using System.Linq.Expressions;
using System.Reflection;
using System.Runtime.Serialization;
using CelesteVita;

class DebrisPauseTest
{
    const BindingFlags All = BindingFlags.Public | BindingFlags.NonPublic |
                             BindingFlags.Instance | BindingFlags.Static;
    static Assembly game, fna;
    static Type debrisType, entityType, vectorType, componentType;
    static MethodInfo original;
    static Delegate update;

    static object Empty(Type type)
    {
        object result = FormatterServices.GetUninitializedObject(type);
        GC.SuppressFinalize(result);
        return result;
    }

    static object Get(object target, string name)
    {
        for (Type type = target.GetType(); type != null; type = type.BaseType)
        {
            FieldInfo field = type.GetField(name, All);
            if (field != null) return field.GetValue(target);
            PropertyInfo property = type.GetProperty(name, All);
            if (property != null) return property.GetValue(target, null);
        }
        throw new Exception("Missing member " + name);
    }

    static void Set(object target, string name, object value)
    {
        for (Type type = target.GetType(); type != null; type = type.BaseType)
        {
            FieldInfo field = type.GetField(name, All);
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

    static object Vector(float x, float y) { return Activator.CreateInstance(vectorType, x, y); }
    static object Camera(object debris) { return Get(Get(debris, "Scene"), "Camera"); }

    static object Make(float x = 1000f, float y = 100f)
    {
        object debris = Empty(debrisType);
        object components = Activator.CreateInstance(game.GetType("Monocle.ComponentList"), All,
            null, new[] { debris }, null);
        Set(debris, "Components", components);
        object image = Activator.CreateInstance(game.GetType("Monocle.Image"), new object[] { null });
        object sine = Activator.CreateInstance(game.GetType("Monocle.SineWave"), 0.4f, 0f);
        Type callbackType = Expression.GetActionType(game.GetType("Celeste.Player"));
        Delegate callback = Delegate.CreateDelegate(callbackType, debris, debrisType.GetMethod("OnPlayer", All));
        object collider = Activator.CreateInstance(game.GetType("Celeste.PlayerCollider"), callback, null, null);
        MethodInfo add = components.GetType().GetMethod("Add", new[] { componentType });
        foreach (object component in new[] { image, sine, collider })
            add.Invoke(components, new[] { component });
        Set(debris, "image", image);
        Set(debris, "sine", sine);
        Set(debris, "Position", Vector(x, y));
        Set(debris, "start", Vector(x, y));
        Set(debris, "accelMult", 1f);
        Set(debris, "rotateSpeed", 0.5f);
        object scene = Empty(game.GetType("Celeste.Level"));
        Set(scene, "Camera", Activator.CreateInstance(game.GetType("Monocle.Camera"), 320, 180));
        Set(debris, "Scene", scene);
        return debris;
    }

    static float Counter(object debris) { return (float) Get(Get(debris, "sine"), "Counter"); }

    static void Check(bool condition, string message)
    {
        if (!condition) throw new Exception(message);
    }

    static void Motion(string method, object[] arguments)
    {
        object expected = Make(), actual = Make();
        MethodInfo trigger = debrisType.GetMethod(method, All);
        trigger.Invoke(expected, arguments);
        trigger.Invoke(actual, arguments);
        int moving = 0;
        for (int frame = 0; frame < 1500; frame++)
        {
            bool paused = DebrisPause.Pause(actual);
            float before = Counter(actual);
            original.Invoke(expected, null);
            update.DynamicInvoke(actual);
            foreach (string field in new[] { "Position", "pushOut", "accelMult" })
                Check(Equals(Get(actual, field), Get(expected, field)), method + " changed " + field);
            if (!paused)
            {
                moving++;
                Check(Counter(actual) != before, "Moving debris animation was paused");
            }
        }
        Check(moving > 30 && moving < 1500, method + " did not exercise motion and settling");
    }

    static void Main(string[] args)
    {
        fna = Assembly.LoadFrom(Path.GetFullPath(args[0]));
        game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        debrisType = game.GetType("Celeste.FloatingDebris");
        entityType = game.GetType("Monocle.Entity");
        componentType = game.GetType("Monocle.Component");
        vectorType = fna.GetType("Microsoft.Xna.Framework.Vector2");
        game.GetType("Monocle.Engine").GetProperty("DeltaTime").SetValue(null, 1f / 60f, null);
        Check(DebrisPause.Build().Length == 2, "Actual debris method did not rebuild");
        DebrisPause.VerifyReference();
        original = debrisType.GetMethod("Update");
        update = DebrisPause.Generate(original).CreateDelegate(Expression.GetActionType(debrisType));

        object hidden = Make();
        for (int i = 0; i < 120; i++) update.DynamicInvoke(hidden);
        Check(Counter(hidden) == 0f && (float) Get(Get(hidden, "image"), "Rotation") == 0f,
            "Stationary hidden animation advanced");
        Set(Camera(hidden), "X", 900f);
        update.DynamicInvoke(hidden);
        Check(Counter(hidden) != 0f, "Animation did not resume in view");

        Motion("OnExplode", new[] { Vector(900f, 100f) });
        object player = Empty(game.GetType("Celeste.Player"));
        Set(player, "Position", Vector(992f, 100f));
        Set(player, "Speed", Vector(400f, 0f));
        entityType.GetProperty("Collider").SetValue(player,
            Activator.CreateInstance(game.GetType("Monocle.Hitbox"), 8f, 16f, -4f, -8f), null);
        Motion("OnPlayer", new[] { player });
        Check(Equals(Get(player, "Speed"), Vector(400f, 0f)), "Debris changed player speed");

        foreach (float x in new[] { -25f, -24f, 0f, 344f, 345f })
        foreach (float y in new[] { -25f, -24f, 0f, 204f, 205f })
        {
            object debris = Make(x, y);
            bool outside = x < -24f || x > 344f || y < -24f || y > 204f;
            update.DynamicInvoke(debris);
            Check((Counter(debris) == 0f) == outside, "Camera margin changed");
        }
        foreach (string property in new[] { "Angle", "Zoom" })
        {
            object debris = Make();
            Set(Camera(debris), property, 0.5f);
            update.DynamicInvoke(debris);
            Check(Counter(debris) != 0f, "Unusual camera was culled");
        }
        object callbacks = Make();
        int calls = 0;
        Set(Get(callbacks, "sine"), "OnUpdate", new Action<float>(value => calls++));
        update.DynamicInvoke(callbacks);
        Check(calls == 1, "Sine callback was skipped");

        object changed = Make();
        object list = Get(changed, "Components");
        Set(list, "lockMode", Enum.ToObject(Get(list, "lockMode").GetType(), 1));
        list.GetType().GetMethod("Add", new[] { componentType }).Invoke(list,
            new[] { Activator.CreateInstance(componentType, true, false) });
        Set(list, "lockMode", Enum.ToObject(Get(list, "lockMode").GetType(), 0));
        Check(!DebrisPause.Pause(changed), "Pending component addition was ignored");

        Console.WriteLine("3000 actual-game motion/settling updates match; hidden pause, camera re-entry, " +
                          "25 margins, unusual cameras, player/explosion responses and callback guards passed");
    }
}
