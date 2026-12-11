using System;
using System.IO;
using System.Reflection;
using System.Reflection.Emit;
using CelesteVita;

class CollisionFastTest
{
    static Type entity, vector, hitbox;
    static FieldInfo position;
    static PropertyInfo collider;
    static MethodInfo pair, at;
    static Delegate fastPair, fastAt;
    static int checks;

    static object Vector(float x, float y)
    {
        return Activator.CreateInstance(vector, x, y);
    }

    static object Entity(float x, float y, float width, float height, float left, float top)
    {
        object result = Activator.CreateInstance(entity);
        position.SetValue(result, Vector(x, y));
        collider.SetValue(result, Activator.CreateInstance(hitbox, width, height, left, top), null);
        return result;
    }

    static byte[] PositionBytes(object value)
    {
        object point = position.GetValue(value);
        var bytes = new byte[8];
        Buffer.BlockCopy(BitConverter.GetBytes((float) vector.GetField("X").GetValue(point)), 0, bytes, 0, 4);
        Buffer.BlockCopy(BitConverter.GetBytes((float) vector.GetField("Y").GetValue(point)), 0, bytes, 4, 4);
        return bytes;
    }

    static void Check(object a, object b, object offset)
    {
        object[][] arguments = { new[] { a, b }, new[] { a, b, offset } };
        MethodInfo[] originals = { pair, at };
        Delegate[] candidates = { fastPair, fastAt };
        for (int i = 0; i < arguments.Length; i++)
        {
            byte[] before = PositionBytes(a);
            bool expected = (bool) originals[i].Invoke(null, arguments[i]);
            bool actual = (bool) candidates[i].DynamicInvoke(arguments[i]);
            if (expected != actual || BitConverter.ToString(before) != BitConverter.ToString(PositionBytes(a)))
                throw new Exception("Collision result or position changed at case " + checks + ", overload " + i);
            checks++;
        }
    }

    static Type CustomHitbox()
    {
        var assembly = AppDomain.CurrentDomain.DefineDynamicAssembly(
            new AssemblyName("CollisionTestExtension"), AssemblyBuilderAccess.Run);
        var type = assembly.DefineDynamicModule("test").DefineType("CustomHitbox", TypeAttributes.Public, hitbox);
        var ctor = type.DefineConstructor(MethodAttributes.Public, CallingConventions.Standard, Type.EmptyTypes);
        ILGenerator il = ctor.GetILGenerator();
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldc_R4, 1f);
        il.Emit(OpCodes.Ldc_R4, 1f);
        il.Emit(OpCodes.Ldc_R4, 0f);
        il.Emit(OpCodes.Ldc_R4, 0f);
        il.Emit(OpCodes.Call, hitbox.GetConstructor(new[] { typeof(float), typeof(float), typeof(float), typeof(float) }));
        il.Emit(OpCodes.Ret);
        var method = type.DefineMethod("Collide", MethodAttributes.Public | MethodAttributes.Virtual,
            typeof(bool), new[] { hitbox });
        il = method.GetILGenerator();
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Ret);
        type.DefineMethodOverride(method, hitbox.GetMethod("Collide", new[] { hitbox }));
        return type.CreateType();
    }

    static void Main(string[] args)
    {
        Assembly.LoadFrom(Path.GetFullPath(args[0]));
        Assembly game = Assembly.LoadFrom(Path.GetFullPath(args[1]));
        entity = game.GetType("Monocle.Entity");
        hitbox = game.GetType("Monocle.Hitbox");
        position = entity.GetField("Position");
        vector = position.FieldType;
        collider = entity.GetProperty("Collider");
        pair = game.GetType("Monocle.Collide").GetMethod("Check", new[] { entity, entity });
        at = game.GetType("Monocle.Collide").GetMethod("Check", new[] { entity, entity, vector });
        fastPair = CollisionFast.Generate(pair).CreateDelegate(
            System.Linq.Expressions.Expression.GetFuncType(entity, entity, typeof(bool)));
        fastAt = CollisionFast.Generate(at).CreateDelegate(
            System.Linq.Expressions.Expression.GetFuncType(entity, entity, vector, typeof(bool)));

        var random = new Random(5318);
        for (int i = 0; i < 10000; i++)
        {
            float x = random.Next(-20000, 20000) + (float) random.NextDouble();
            float y = random.Next(-20000, 20000) + (float) random.NextDouble();
            object a = Entity(x, y, random.Next(0, 70), random.Next(0, 70), -4.5f, -8f);
            object b = Entity(x + random.Next(-80, 80), y + random.Next(-80, 80),
                              random.Next(0, 70), random.Next(0, 70), -2f, 3.25f);
            entity.GetField("Collidable").SetValue(b, i % 7 != 0);
            Check(a, b, Vector(x + random.Next(-10, 10), y + random.Next(-10, 10)));
        }

        // Include touching edges, degenerate boxes and floating-point extremes.
        foreach (float x in new[] { -8f, -7.999f, 0f, 7.999f, 8f, float.NaN,
                                    float.PositiveInfinity, float.NegativeInfinity, 16777216f })
        foreach (float y in new[] { -8f, -7.999f, 0f, 7.999f, 8f })
        foreach (float width in new[] { 0f, 8f, -8f, float.NaN })
        {
            object a = Entity(0f, 0f, width, 8f, 0f, 0f);
            object b = Entity(x, y, 8f, 8f, 0f, 0f);
            Check(a, b, Vector(x, y));
            Check(a, a, Vector(x, y));
        }

        object first = Entity(0, 0, 8, 8, 0, 0);
        object second = Entity(100, 100, 8, 8, 0, 0);
        collider.SetValue(first, Activator.CreateInstance(CustomHitbox()), null);
        Check(first, second, Vector(0, 0));
        collider.SetValue(first, Activator.CreateInstance(game.GetType("Monocle.Circle"), 8f, 0f, 0f), null);
        Check(first, second, Vector(96, 96));
        collider.SetValue(second, null, null);
        Check(first, second, Vector(0, 0));
        collider.SetValue(first, null, null);
        Check(first, second, Vector(0, 0));

        first = Entity(0, 0, 8, 8, 0, 0);
        second = Entity(100, 100, 8, 8, 0, 0);
        object shared = collider.GetValue(first, null);
        collider.SetValue(second, shared, null);
        Check(first, second, Vector(100, 100));

        if (CollisionPair.Build().Length != 2 || CollisionAt.Build().Length != 2)
            throw new Exception("Actual game collision hooks did not build");
        CollisionPair.VerifyReference();
        CollisionAt.VerifyReference();
        Console.WriteLine(checks + " collision comparisons passed against the supplied game; positions unchanged");
    }
}
