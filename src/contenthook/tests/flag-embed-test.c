/* Boot-time embedding has no managed entry assembly yet. Reject the flag
 * verifier before it can initialize Monocle.Engine in that state. */
#include <stdio.h>
#include <mono/jit/jit.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
#include <mono/metadata/object.h>

int main(int argc, char **argv)
{
    MonoDomain *domain;
    MonoAssembly *assembly;
    MonoClass *factory;
    MonoMethod *build;
    MonoObject *exception = NULL;
    MonoArray *handles;
    int ok;

    if (argc != 4) return 2;
    mono_set_dirs(argv[2], argv[3]);
    domain = mono_jit_init_version("flag-before-main", "v4.0.30319");
    assembly = mono_domain_assembly_open(domain, argv[1]);
    factory = assembly ? mono_class_from_name(mono_assembly_get_image(assembly),
        "CelesteVita", "FlagFast") : NULL;
    build = factory ? mono_class_get_method_from_name(factory, "Build", 0) : NULL;
    handles = build ? (MonoArray *)mono_runtime_invoke(build, NULL, NULL, &exception) : NULL;
    ok = !exception && handles && mono_array_length(handles) == 0;
    puts(ok ? "PASS: flag setup safely rejected before managed Main"
            : "FAIL: flag setup ran before managed Main");
    mono_jit_cleanup(domain);
    return ok ? 0 : 1;
}
