using System;
using System.IO;
using System.Reflection;
using CelesteVita;

class TargetFixture
{
    public string Name { get; set; }
    public int Width { get; set; }
    public int Height { get; set; }
    public static int CurrentRole;
    public int SeenRole, Reloads;
    public bool Fail;
    public Action Nested;

    public void Reload()
    {
        SeenRole = CurrentRole;
        Reloads++;
        if (Nested != null)
            Nested();
        if (Fail)
            throw new InvalidOperationException("fixture allocation failed");
    }
}

class TargetNamesTest
{
    static void Check(bool condition, string message)
    {
        if (!condition)
            throw new Exception(message);
    }

    static void Main(string[] args)
    {
        TargetNames.SetRole = delegate(int role)
        {
            int previous = TargetFixture.CurrentRole;
            TargetFixture.CurrentRole = role;
            return previous;
        };
        var reload = (Action<TargetFixture>) TargetNames.Generate(typeof(TargetFixture).GetMethod("Reload"))
            .CreateDelegate(typeof(Action<TargetFixture>));
        var bloom = new TargetFixture { Name = "gameplay-buffer-10", Width = 320, Height = 180 };
        var backdrop = new TargetFixture { Name = "Black Hole", Width = 320, Height = 180 };
        var light = new TargetFixture { Name = "gameplay-buffer-5", Width = 1024, Height = 1024 };

        for (int chapter = 0; chapter < 5; chapter++)
        {
            reload(backdrop);
            reload(bloom);
            reload(light);
            Check(backdrop.SeenRole == 1 && bloom.SeenRole == 8 && light.SeenRole == 7,
                  "Target identity drifted across reloads");
            Check(TargetFixture.CurrentRole == 0, "Scope leaked past Reload");
        }
        Check(bloom.Reloads == 5 && backdrop.Reloads == 5, "Reload behavior was dropped");

        bloom.Nested = delegate
        {
            reload(backdrop);
            Check(TargetFixture.CurrentRole == 8, "Nested scope lost its parent");
        };
        reload(bloom);
        bloom.Fail = true;
        bool threw = false;
        try { reload(bloom); }
        catch (InvalidOperationException) { threw = true; }
        Check(threw && TargetFixture.CurrentRole == 0, "Exception did not restore scope");
        Check(TargetNames.Classify("gameplay-buffer-11", 320, 180) == 9, "TempB classification");
        Check(TargetNames.Classify("gameplay-buffer-10", 640, 360) == 1, "Unexpected dimensions were scaled");
        Check(TargetNames.Classify(null, 320, 180) == 1, "Unnamed target was guessed");

        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly.LoadFrom(Path.GetFullPath(args[1]));
        Check(TargetNames.Build().Length == 2, "Actual game Reload did not rebuild");
        TargetNames.VerifyReference();
        Console.WriteLine("Target identity, repeated reloads, nested scopes, exception cleanup and game entry passed");
    }
}
