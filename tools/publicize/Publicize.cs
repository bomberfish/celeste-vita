// Writes a reference-only copy of an assembly with every type, method and field
// made public, so the port's compiled hooks (src/fasthook) can name private
// game and FNA members. Only the C# compiler reads the output; it is never
// deployed. At run time the real assemblies are used and the runtime skips
// access checks for CelesteVitaFast (method-to-ir.c, HOST_VITA). Fields that
// share a name with an event stay as they are, or C# would find them ambiguous.
// Usage: mono publicize.exe in.dll out.dll
using System;
using System.Collections.Generic;
using System.Linq;
using Mono.Cecil;

class Publicize
{
    static void Visit(TypeDefinition type)
    {
        if (type.IsNested)
            type.Attributes = (type.Attributes & ~TypeAttributes.VisibilityMask) | TypeAttributes.NestedPublic;
        else
            type.Attributes = (type.Attributes & ~TypeAttributes.VisibilityMask) | TypeAttributes.Public;
        var events = new HashSet<string>(type.Events.Select(e => e.Name));
        foreach (MethodDefinition m in type.Methods)
            m.Attributes = (m.Attributes & ~MethodAttributes.MemberAccessMask) | MethodAttributes.Public;
        foreach (FieldDefinition f in type.Fields)
            if (!events.Contains(f.Name))
                f.Attributes = (f.Attributes & ~FieldAttributes.FieldAccessMask) | FieldAttributes.Public;
        foreach (TypeDefinition nested in type.NestedTypes)
            Visit(nested);
    }

    static void Main(string[] args)
    {
        var resolver = new DefaultAssemblyResolver();
        resolver.AddSearchDirectory(System.IO.Path.GetDirectoryName(System.IO.Path.GetFullPath(args[0])));
        var module = ModuleDefinition.ReadModule(args[0], new ReaderParameters { AssemblyResolver = resolver });
        foreach (TypeDefinition type in module.Types)
            Visit(type);
        module.Write(args[1]);
    }
}
