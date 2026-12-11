/* Test the same embedding API verification used before the Vita detour.
 * Reflection and mono_runtime_invoke marshal pointer arguments differently. */
#include <stdio.h>
#include <stdarg.h>
#include <mono/jit/jit.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
extern int vita_sprite_verify_host(MonoMethod *);
void monovita_logf(const char *format, ...)
{
    va_list args;
    va_start(args, format); vprintf(format, args); puts(""); va_end(args);
}
int main(int argc, char **argv)
{
    MonoDomain *domain;
    MonoAssembly *assembly;
    MonoClass *klass;
    MonoMethod *method;
    int ok;
    if (argc != 4) return 2;
    mono_set_dirs(argv[2], argv[3]);
    domain = mono_jit_init_version("sprite-embed-test", "v4.0.30319");
    assembly = mono_domain_assembly_open(domain, argv[1]);
    klass = assembly ? mono_class_from_name(mono_assembly_get_image(assembly),
        "Microsoft.Xna.Framework.Graphics", "SpriteBatch") : NULL;
    method = klass ? mono_class_get_method_from_name(klass, "GenerateVertexInfo", 16) : NULL;
    ok = method && vita_sprite_verify_host(method);
    puts(ok ? "PASS: embedding signature/layout and 32 reference cases" : "FAIL: embedding check");
    mono_jit_cleanup(domain);
    return ok ? 0 : 1;
}
