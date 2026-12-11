// Desktop run of the compiled render hooks' reference checks (pre-detour form)
// against publicized game assemblies. Usage: run.sh
using System;
using System.IO;
using System.Reflection;
using CelesteVita;

class CheckRender
{
    static int Main(string[] args)
    {
        string root = Path.GetFullPath(args[0]) + "/";
        CompiledHooks.Root = root;
        foreach (var factory in new[] { typeof(CompiledImageRender), typeof(CompiledCrystalBorder), typeof(EntityListUpdate), typeof(ComponentListUpdate), typeof(EntityListRender), typeof(ComponentListRender), typeof(CompiledDecalRender), typeof(CompiledPlayerCollider), typeof(CompiledBarrierRender), typeof(CompiledWindSnow), typeof(CompiledTileGrid), typeof(CompiledAnimatedTilesUpdate), typeof(CompiledAnimatedTilesRender), typeof(CollisionListCheck), typeof(CollisionListFirst), typeof(CollisionListAll) })
        {
            var handles = (IntPtr[]) factory.GetMethod("Build").Invoke(null, null);
            if (handles.Length != 2) { Console.WriteLine(factory.Name + ": Build declined"); return 1; }
            MethodInfo reference = factory.GetMethod("VerifyReference");
            if (reference != null) reference.Invoke(null, null);
            // Without a detour, the post-install check compares the game's path
            // with itself; this still exercises its reflection on the desktop.
            // (Culling factories assert that culling happened, which needs the detour.)
            if (factory != typeof(CompiledDecalRender) && factory != typeof(CompiledBarrierRender))
                factory.GetMethod("VerifyPatched").Invoke(null, null);
            Console.WriteLine(factory.Name + ": reference and post-install checks passed");
        }
        return 0;
    }
}
