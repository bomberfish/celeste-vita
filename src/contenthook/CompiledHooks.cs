// The port's compiled hooks (src/fasthook, CelesteVitaFast.dll) are built with
// the AOT images from the player's own Celeste.exe and FNA.dll, and installed
// beside them in ux0:data/Celeste/aot/. When present and enabled
// (compiled-hooks.txt), factories hand the installer a compiled method instead
// of generating a DynamicMethod; the same reference checks apply either way.
using System;
using System.IO;
using System.Reflection;

namespace CelesteVita
{
    public static class CompiledHooks
    {
        // Settable so the desktop test (tools/tests/fasthook) can point it elsewhere.
        public static string Root = "ux0:data/Celeste/";
        static Assembly assembly;
        static bool tried;

        public static Type Type(string name)
        {
            if (!tried)
            {
                tried = true;
                try
                {
                    // Built on the player's PC (data directory) or shipped in the VPK.
                    string path = File.Exists(Root + "aot/CelesteVitaFast.dll") ? Root + "aot/CelesteVitaFast.dll"
                                : File.Exists("app0:aot/CelesteVitaFast.dll") ? "app0:aot/CelesteVitaFast.dll" : null;
                    if (File.Exists(Root + "compiled-hooks.txt") && path != null)
                    {
                        assembly = Assembly.LoadFrom(path);
                        Console.WriteLine("compiled-hooks: loaded " + assembly.FullName);
                    }
                }
                catch (Exception e)
                {
                    Console.WriteLine("compiled-hooks: load failed, generated hooks used instead: " + e.Message);
                }
            }
            return assembly == null ? null : assembly.GetType(name, false);
        }
    }
}
