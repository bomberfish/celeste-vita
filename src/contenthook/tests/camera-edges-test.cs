using System;
using System.Linq.Expressions;
using System.Reflection;
using CelesteVita;

static class CameraEdgesTest
{
    const BindingFlags All = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
    static int checks;

    static int Bits(float value)
    {
        return BitConverter.ToInt32(BitConverter.GetBytes(value), 0);
    }

    static void Main(string[] args)
    {
        Assembly.LoadFrom(args[0]);
        Type camera = Assembly.LoadFrom(args[1]).GetType("Monocle.Camera", true);
        Type vector = camera.GetField("position", All).FieldType;
        FieldInfo changed = camera.GetField("changed", All);
        FieldInfo inverse = camera.GetField("inverse", All);
        var random = new Random(728);
        int edge = 0;
        foreach (string name in new[] { "Left", "Right", "Top", "Bottom" })
        {
            MethodInfo original = camera.GetProperty(name).GetGetMethod();
            Delegate fast = CameraEdges.Generate(camera, edge++)
                .CreateDelegate(Expression.GetFuncType(camera, typeof(float)));
            object instance = Activator.CreateInstance(camera, 320, 180);
            for (int i = 0; i < 2500; i++)
            {
                // Use real property setters, including repeated reads after a
                // camera move and unusual zoom/rotation combinations.
                camera.GetProperty("Position").SetValue(instance, Activator.CreateInstance(vector,
                    (float) (random.NextDouble() * 50000 - 25000),
                    (float) (random.NextDouble() * 50000 - 25000)), null);
                camera.GetProperty("Origin").SetValue(instance, Activator.CreateInstance(vector,
                    (float) random.NextDouble() * 100, (float) random.NextDouble() * 100), null);
                camera.GetProperty("Angle").SetValue(instance, i % 2 == 0 ? 0f : (float) random.NextDouble() * 6, null);
                camera.GetProperty("Zoom").SetValue(instance, (float) (random.NextDouble() * 4 - 2), null);
                if (i % 3 == 0)
                    camera.GetField("zoom", All).SetValue(instance, Activator.CreateInstance(vector,
                        (float) (random.NextDouble() * 4 - 2), (float) (random.NextDouble() * 4 - 2)));
                for (int read = 0; read < 2; read++)
                {
                    float expected = (float) original.Invoke(instance, null);
                    object expectedMatrix = inverse.GetValue(instance);
                    changed.SetValue(instance, read == 0);
                    float actual = (float) fast.DynamicInvoke(instance);
                    if (Bits(actual) != Bits(expected) || !expectedMatrix.Equals(inverse.GetValue(instance)) ||
                        (bool) changed.GetValue(instance))
                        throw new Exception("Camera mismatch: " + name + " case " + i);
                    checks++;
                }
            }

            // Inject extreme matrices to cover arithmetic that normal camera
            // construction rarely produces, including signed zero and NaNs.
            foreach (float value in new[] { -0f, 0f, float.NaN, float.PositiveInfinity,
                                            float.NegativeInfinity, float.MaxValue, float.Epsilon })
            foreach (string field in new[] { "M11", "M12", "M21", "M22", "M41", "M42" })
            {
                object matrix = Activator.CreateInstance(inverse.FieldType);
                inverse.FieldType.GetField(field).SetValue(matrix, value);
                inverse.SetValue(instance, matrix);
                changed.SetValue(instance, false);
                float expected = (float) original.Invoke(instance, null);
                float actual = (float) fast.DynamicInvoke(instance);
                if (Bits(expected) != Bits(actual) && !(float.IsNaN(expected) && float.IsNaN(actual)))
                    throw new Exception("Extreme camera mismatch: " + name + " " + field);
                checks++;
            }
        }
        foreach (Type factory in new[] { typeof(CameraLeft), typeof(CameraRight), typeof(CameraTop), typeof(CameraBottom) })
        {
            if (((IntPtr[]) factory.GetMethod("Build").Invoke(null, null)).Length != 2)
                throw new Exception("Factory failed: " + factory.Name);
            factory.GetMethod("VerifyReference").Invoke(null, null);
        }
        Console.WriteLine("PASS: " + checks + " camera comparisons, including invalidation and extreme matrices");
    }
}
