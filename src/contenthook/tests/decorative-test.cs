using System;
using System.Collections;
using System.Reflection;
using System.Runtime.Serialization;
using CelesteVita;

class DecorativeTest
{
    static Assembly game;
    const BindingFlags Fields = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
    static object New(string type) { return FormatterServices.GetUninitializedObject(game.GetType(type, true)); }
    static FieldInfo Field(object obj, string name) { return obj.GetType().GetField(name, Fields); }
    static object Call(string name, params object[] args)
    {
        return typeof(DecorativeBudget).GetMethod(name, BindingFlags.Static | BindingFlags.NonPublic).Invoke(null, args);
    }
    static void Check(bool ok, string why) { if (!ok) throw new Exception(why); }
    static Array Populate(object obj, string name, int count)
    {
        FieldInfo field = Field(obj, name);
        Type element = field.FieldType.GetElementType();
        Array array = Array.CreateInstance(element, count);
        // Give every entry a distinct payload using its first public float or uint field.
        FieldInfo key = Array.Find(element.GetFields(Fields), f => f.FieldType == typeof(float) || f.FieldType == typeof(uint));
        if (key == null) throw new Exception("no test payload field: " + element);
        for (int i = 0; i < count; i++)
        {
            object entry = Activator.CreateInstance(element);
            key.SetValue(entry, key.FieldType == typeof(float) ? (object)(float)(i + 1) : (object)(uint)(i + 1));
            array.SetValue(entry, i);
        }
        field.SetValue(obj, array);
        return array;
    }
    static void CheckReduced(object obj, string name, Array original, int count)
    {
        Array result = (Array)Field(obj, name).GetValue(obj);
        Check(result.Length == count, name + " wrong length");
        for (int i = 0; i < count; i++)
            Check(result.GetValue(i).Equals(original.GetValue(i * original.Length / count)), name + " state/fade changed");
        Check(!(bool)Call("Reduce", obj), "not idempotent");
        Check(Object.ReferenceEquals(result, Field(obj, name).GetValue(obj)), "repeat allocated/reduced again");
    }
    static object Renderer(params object[] items)
    {
        object renderer = New("Celeste.BackdropRenderer");
        FieldInfo field = Field(renderer, "Backdrops");
        IList list = (IList)Activator.CreateInstance(field.FieldType);
        foreach (object item in items) list.Add(item);
        field.SetValue(renderer, list);
        return renderer;
    }
    static void Main(string[] args)
    {
        Assembly.LoadFrom(args[0]); game = Assembly.LoadFrom(args[1]);
        Call("Resolve", game);
        object bg = New("Celeste.StarsBG");
        Array colors = Populate(bg, "colors", 8);
        Array originalStars = Populate(bg, "stars", 100);
        Check((bool)Call("Reduce", bg), "StarsBG not reduced");
        CheckReduced(bg, "colors", colors, 4);
        Check(Object.ReferenceEquals(originalStars, Field(bg, "stars").GetValue(bg)), "hardcoded star population changed");
        foreach (string type in new[] { "Celeste.DreamStars", "Celeste.StardustFG" })
        {
            string name = type.EndsWith("DreamStars") ? "stars" : "particles";
            object obj = New(type); Array original = Populate(obj, name, 50);
            Check((bool)Call("Reduce", obj), type + " not reduced");
            CheckReduced(obj, name, original, 38);
            original = Populate(obj, name, 17);
            Check(!(bool)Call("Reduce", obj), "nonstandard population changed");
            Check(Object.ReferenceEquals(original, Field(obj, name).GetValue(obj)), "nonstandard array replaced");
        }
        object particles = New("Monocle.ParticleSystem");
        Array cues = Populate(particles, "particles", 50);
        Check(!(bool)Call("Reduce", particles), "gameplay particles reduced");
        Check(Object.ReferenceEquals(cues, Field(particles, "particles").GetValue(particles)), "gameplay array changed");
        Check(!(bool)Call("Reduce", New("Celeste.FloatingDebris")), "interactive debris changed");

        object scene = New("Celeste.Level");
        object replacement = New("Celeste.StarsBG"); Array fresh = Populate(replacement, "colors", 8);
        object renderer = Renderer(bg);
        Field(scene, "Background").SetValue(scene, renderer);
        Field(scene, "Foreground").SetValue(scene, Renderer());
        Call("ScanScene", scene);
        FieldInfo cache = typeof(DecorativeBudget).GetField("lastBackground", BindingFlags.Static | BindingFlags.NonPublic);
        object snapshot = cache.GetValue(null);
        Call("ScanScene", scene);
        Check(Object.ReferenceEquals(snapshot, cache.GetValue(null)), "idle scan allocated a new snapshot");
        ((IList)Field(renderer, "Backdrops").GetValue(renderer))[0] = replacement;
        Call("ScanScene", scene);
        CheckReduced(replacement, "colors", fresh, 4);
        Call("ScanScene", new object[] { null });
        Check(cache.GetValue(null) == null, "old scene retained");
        object immediate = New("Celeste.StarsBG");
        Array immediateColors = Populate(immediate, "colors", 8);
        Field(scene, "Background").SetValue(scene, Renderer(immediate));
        typeof(DecorativeBudget).GetField("ticks", BindingFlags.Static | BindingFlags.NonPublic).SetValue(null, 5);
        Call("CheckScene", scene);
        CheckReduced(immediate, "colors", immediateColors, 4);
        Console.WriteLine("PASS: backdrop sampling, idempotence, gameplay exclusions, live list replacement and scene release");
    }
}
