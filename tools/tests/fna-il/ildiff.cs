// Compare method IL between two builds of an assembly: prints methods whose IL
// hashes per method, one assembly per process. Usage: mono ildiff.exe A.dll > a.txt; diff a.txt b.txt
using System;
using System.Collections.Generic;
using System.Reflection;
using System.Security.Cryptography;

class ILDiff
{
    static Dictionary<string, string> Hashes(string path)
    {
        var result = new Dictionary<string, string>();
        Assembly a = Assembly.LoadFile(System.IO.Path.GetFullPath(path));
        Type[] types;
        try { types = a.GetTypes(); } catch (ReflectionTypeLoadException e) { types = Array.FindAll(e.Types, t => t != null); }
        const BindingFlags all = BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.Instance | BindingFlags.Static | BindingFlags.DeclaredOnly;
        using (var sha = SHA256.Create())
            foreach (Type t in types)
            {
                var members = new List<MethodBase>();
                members.AddRange(t.GetMethods(all)); members.AddRange(t.GetConstructors(all));
                foreach (MethodBase m in members)
                {
                    MethodBody body = null;
                    try { body = m.GetMethodBody(); } catch { }
                    string key = t.FullName + "::" + m.ToString();
                    result[key] = body == null ? "-" : BitConverter.ToString(sha.ComputeHash(body.GetILAsByteArray()));
                }
            }
        return result;
    }

    // ildiff dump A.dll > a.txt ; run per assembly (one load per process)
    static void Main(string[] args)
    {
        var h = Hashes(args[0]);
        var keys = new List<string>(h.Keys); keys.Sort(StringComparer.Ordinal);
        foreach (var k in keys) Console.WriteLine(h[k] + " " + k);
    }
}
