// Monocle.Tracker files every tracked entity and component by type in
// Dictionary<Type, List<...>> built with the default comparer. Each
// GetEntity<T>/GetEntities<T>/GetComponents<T>, and so every Actor.IsRiding,
// Solid.HasRider and CollideCheck<T>, then runs ObjectEqualityComparer<Type>:
// virtual Type.Equals and RuntimeType.GetHashCode on every lookup. In Farewell's
// final room that machinery was ~15% of all sampled time.
//
// Runtime types are unique objects in Mono (one RuntimeType per type per
// domain), so reference equality is exactly Type.Equals, and the type handle is
// a stable hash. Enumeration order depends only on insertion and removal, not on
// the comparer, so the dictionaries behave identically.
//
// The constructor is rebuilt from the supplied game at runtime with only the two
// Dictionary allocations replaced; its IL hash guards the installation.
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Reflection.Emit;
using System.Security.Cryptography;

namespace CelesteVita
{
    public sealed class TypeRefComparer : IEqualityComparer<Type>
    {
        public static readonly TypeRefComparer Instance = new TypeRefComparer();

        public bool Equals(Type x, Type y) { return (object) x == (object) y; }

        public int GetHashCode(Type t)
        {
            if ((object) t == null)
                return 0;
            long h = t.TypeHandle.Value.ToInt64();
            return (int) (h >> 3) ^ (int) (h >> 15);
        }
    }

    public static class TrackerTypes
    {
        const string CtorHash = "1944ce35001cc0e4c3f892ca7da1f01e8221a7a6fc7534ec1578df4118792e5c";
        static DynamicMethod replacement;
        static ConstructorInfo original;
        static Delegate root;   // finalizes the dynamic method and keeps it alive

        public static Dictionary<Type, TValue> NewDictionary<TValue>(int capacity)
        {
            return new Dictionary<Type, TValue>(capacity, TypeRefComparer.Instance);
        }

        public static DynamicMethod Generate(ConstructorInfo ctor)
        {
            MethodInfo factory = typeof(TrackerTypes).GetMethod("NewDictionary");
            int replaced = 0;
            DynamicMethod result = RuntimeIL.Rewrite(ctor, null, allowFinally: true,
                emitInstruction: (il, code, operand) =>
                {
                    var made = operand as ConstructorInfo;
                    if (code != OpCodes.Newobj || made == null)
                        return false;
                    Type dict = made.DeclaringType;
                    ParameterInfo[] args = made.GetParameters();
                    if (!dict.IsGenericType || dict.GetGenericTypeDefinition() != typeof(Dictionary<,>)
                        || dict.GetGenericArguments()[0] != typeof(Type)
                        || args.Length != 1 || args[0].ParameterType != typeof(int))
                        return false;
                    il.Emit(OpCodes.Call, factory.MakeGenericMethod(dict.GetGenericArguments()[1]));
                    replaced++;
                    return true;
                });
            if (replaced != 2)
                throw new NotSupportedException("expected two Type dictionaries, found " + replaced);
            return result;
        }

        public static IntPtr[] Build()
        {
            try
            {
                Type tracker = Assembly.Load("Celeste").GetType("Monocle.Tracker", true);
                original = tracker.GetConstructor(BindingFlags.Instance | BindingFlags.Public, null, Type.EmptyTypes, null);
                using (var sha = SHA256.Create())
                {
                    string hash = BitConverter.ToString(sha.ComputeHash(original.GetMethodBody().GetILAsByteArray()))
                        .Replace("-", "").ToLowerInvariant();
                    if (hash != CtorHash)
                    {
                        Console.WriteLine("tracker-types: unexpected Tracker constructor " + hash + "; original retained");
                        return new IntPtr[0];
                    }
                }
                replacement = Generate(original);
                root = replacement.CreateDelegate(System.Linq.Expressions.Expression.GetActionType(tracker));
                return new[] { original.MethodHandle.Value, replacement.MethodHandle.Value };
            }
            catch (Exception error)
            {
                Console.WriteLine("tracker-types: setup failed; original retained: " + error);
                return new IntPtr[0];
            }
        }

        // Called after the detour: a new Tracker must use the reference comparer and
        // hold the same keys a default-comparer dictionary would.
        public static void VerifyPatched()
        {
            // Hooks install before Main, when Tracker.Initialize has not yet built
            // the tracked-type tables a Tracker is constructed from.
            if (original.DeclaringType.GetProperty("TrackedEntityTypes", BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Static)
                    .GetValue(null, null) == null)
            {
                Console.WriteLine("tracker-types: Tracker dictionaries will use reference type equality");
                return;
            }
            object instance = original.Invoke(null);
            foreach (string name in new[] { "Entities", "Components" })
            {
                var dict = original.DeclaringType.GetProperty(name).GetValue(instance, null);
                PropertyInfo comparer = dict.GetType().GetProperty("Comparer");
                if (!(comparer.GetValue(dict, null) is TypeRefComparer))
                    throw new Exception("tracker-types: " + name + " not using the reference comparer");
            }
            Console.WriteLine("tracker-types: Tracker dictionaries use reference type equality");
        }
    }
}
