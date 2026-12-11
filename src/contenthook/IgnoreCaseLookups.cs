// Monocle's Atlas (texture names) and Sprite (animation names) key their
// dictionaries with StringComparer.OrdinalIgnoreCase. Mono's implementation
// upper-cases through TextInfo and, for hashing, builds an upper-cased copy of
// the key, so every GFX.Game["..."] lookup and every Sprite.Play/IsPlaying
// allocates and walks culture tables. In the Summit sample profile that was ~6%
// of all time.
//
// FastIgnoreCase is the same relation computed directly: two strings are equal
// when they have equal length and every char pair maps to the same
// char.ToUpperInvariant -- the per-character invariant simple-case mapping Mono's
// CompareOrdinalIgnoreCase uses. ASCII letters fold arithmetically; any other
// char goes through char.ToUpperInvariant itself, so non-ASCII keys behave as
// before. The hash is computed from the same folded chars, so it is consistent
// with Equals for every input. Only dictionaries created by the rebuilt methods
// use it, so no existing table is rehashed.
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;

namespace CelesteVita
{
    public sealed class FastIgnoreCase : StringComparer
    {
        public static readonly FastIgnoreCase Instance = new FastIgnoreCase();
        public static StringComparer Comparer { get { return Instance; } }

        static char Fold(char c)
        {
            if (c < 0x80)
                return (c >= 'a' && c <= 'z') ? (char) (c - 32) : c;
            return char.ToUpperInvariant(c);
        }

        public override bool Equals(string x, string y)
        {
            if ((object) x == (object) y)
                return true;
            if ((object) x == null || (object) y == null || x.Length != y.Length)
                return false;
            for (int i = 0; i < x.Length; i++)
            {
                char a = x[i], b = y[i];
                if (a != b && Fold(a) != Fold(b))
                    return false;
            }
            return true;
        }

        public override int GetHashCode(string s)
        {
            if ((object) s == null)
                throw new ArgumentNullException("obj");
            int h = 5381;
            for (int i = 0; i < s.Length; i++)
                h = (h * 33) ^ Fold(s[i]);
            return h;
        }

        public override int Compare(string x, string y)
        {
            return StringComparer.OrdinalIgnoreCase.Compare(x, y);
        }
    }

    // One rebuilt method per factory, as the native installer expects.
    public static class IgnoreCaseLookups
    {
        static readonly List<Delegate> roots = new List<Delegate>();   // finalize and keep alive
        internal static DynamicMethod Generate(MethodBase source)
        {
            MethodInfo fast = typeof(FastIgnoreCase).GetProperty("Comparer").GetGetMethod();
            int replaced = 0;
            DynamicMethod result = RuntimeIL.Rewrite(source, call =>
            {
                if (call.DeclaringType == typeof(StringComparer) && call.Name == "get_OrdinalIgnoreCase")
                {
                    replaced++;
                    return fast;
                }
                return null;
            });
            if (replaced == 0)
                throw new NotSupportedException("no OrdinalIgnoreCase in " + source.Name);
            return result;
        }

        internal static IntPtr[] Build(string type, string name, Type[] args, string expected, out MethodBase original,
                                       out DynamicMethod replacement)
        {
            original = null;
            replacement = null;
            try
            {
                Type owner = Assembly.Load("Celeste").GetType(type, true);
                const BindingFlags all = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
                Type[] resolved = Array.ConvertAll(args, a => a ?? owner.Assembly.GetType("Monocle.Atlas", true));
                original = name == ".ctor" ? (MethodBase) owner.GetConstructor(all, null, resolved, null)
                                           : owner.GetMethod(name, all, null, resolved, null);
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != expected)
                    {
                        Console.WriteLine("ignorecase-lookups: unexpected " + type + "." + name + " " + hash + "; original retained");
                        return new IntPtr[0];
                    }
                }
                replacement = Generate(original);
                var types = new List<Type> { owner };
                foreach (ParameterInfo p in original.GetParameters())
                    types.Add(p.ParameterType);
                MethodInfo asMethod = original as MethodInfo;
                if (asMethod != null && asMethod.ReturnType != typeof(void))
                {
                    types.Add(asMethod.ReturnType);
                    roots.Add(replacement.CreateDelegate(System.Linq.Expressions.Expression.GetFuncType(types.ToArray())));
                }
                else
                    roots.Add(replacement.CreateDelegate(System.Linq.Expressions.Expression.GetActionType(types.ToArray())));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("ignorecase-lookups: " + type + "." + name + " setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }
    }

    public static class AtlasLookups
    {
        static MethodBase original; static DynamicMethod replacement;
        public static IntPtr[] Build()
        {
            return IgnoreCaseLookups.Build("Monocle.Atlas", ".ctor", Type.EmptyTypes,
                "3995d27a1de95a5910616ba2753a928f661aaf708ac215eb65d690e5f26ab592", out original, out replacement);
        }
        public static void VerifyPatched()
        {
            object atlas = ((ConstructorInfo) original).Invoke(null);
            FieldInfo textures = original.DeclaringType.GetField("textures", BindingFlags.Instance | BindingFlags.NonPublic);
            object dict = textures.GetValue(atlas);
            if (!(dict.GetType().GetProperty("Comparer").GetValue(dict, null) is FastIgnoreCase))
                throw new Exception("ignorecase-lookups: Atlas textures not using the fast comparer");
            Console.WriteLine("ignorecase-lookups: atlas texture names use the fast ignore-case comparer");
        }
    }

    public static class SpriteCtorLookups
    {
        static MethodBase original; static DynamicMethod replacement;
        public static IntPtr[] Build()
        {
            return IgnoreCaseLookups.Build("Monocle.Sprite", ".ctor", new Type[] { null, typeof(string) },
                "f0184f7848bfd6c80b51a128ba35731943e0adb811bcab1c9209d45bbb6b17aa", out original, out replacement);
        }
        public static void VerifyPatched() { Console.WriteLine("ignorecase-lookups: sprite animation names (constructor)"); }
    }

    public static class SpriteResetLookups
    {
        static MethodBase original; static DynamicMethod replacement;
        public static IntPtr[] Build()
        {
            return IgnoreCaseLookups.Build("Monocle.Sprite", "Reset", new Type[] { null, typeof(string) },
                "198a51d0ae6b53a760e678b3c1a917b6a5cebf5e894ace86b921acee66677d0e", out original, out replacement);
        }
        public static void VerifyPatched() { Console.WriteLine("ignorecase-lookups: sprite animation names (reset)"); }
    }

    public static class SpriteCloneLookups
    {
        static MethodBase original; static DynamicMethod replacement;
        public static IntPtr[] Build()
        {
            Type sprite = Assembly.Load("Celeste").GetType("Monocle.Sprite", true);
            return IgnoreCaseLookups.Build("Monocle.Sprite", "CloneInto", new Type[] { sprite },
                "1c8667597b23558b159d5299b6a0ba7755f311ca6b0c968f155e5778d7b5d2a9", out original, out replacement);
        }
        public static void VerifyPatched() { Console.WriteLine("ignorecase-lookups: sprite animation names (clone)"); }
    }
}
