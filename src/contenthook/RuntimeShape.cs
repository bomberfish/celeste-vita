// Runtime replacements only accept the supplied methods they were checked
// against. Unknown game versions keep their original implementation.
using System;
using System.Reflection;
using System.Security.Cryptography;

namespace CelesteVita
{
    internal static class RuntimeShape
    {
        internal static void RequireHash(MethodBase method, string expected)
        {
            using (var sha = SHA256.Create())
            {
                string actual = BitConverter.ToString(sha.ComputeHash(
                    method.GetMethodBody().GetILAsByteArray())).Replace("-", "").ToLowerInvariant();
                if (actual != expected)
                    throw new NotSupportedException("Unrecognized runtime dependency: " + method);
            }
        }

        // Avoid copying vectors/rectangles through trivial getters in a hot
        // loop. Only inline a non-overridable, field-returning IL shape.
        internal static FieldInfo GetterField(MethodInfo getter)
        {
            byte[] bytes = getter.GetMethodBody().GetILAsByteArray();
            if ((getter.IsVirtual && !getter.IsFinal) || bytes.Length != 7 || bytes[0] != 0x02 ||
                bytes[1] != 0x7b || bytes[6] != 0x2a)
                throw new NotSupportedException("Expected a plain field getter: " + getter);
            return getter.Module.ResolveField(BitConverter.ToInt32(bytes, 2),
                getter.DeclaringType.IsGenericType ? getter.DeclaringType.GetGenericArguments() : null, null);
        }
    }
}
