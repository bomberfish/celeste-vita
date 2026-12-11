/* Compiled against the same internal headers as our Mono runtime. Set the
 * normal NoInlining flag before a detoured method or any caller is compiled.
 * Otherwise the JIT can embed the original IL and bypass a reversible patch.
 * Called only during single-threaded startup, before entering managed Main.
 *
 * Every detour site calls vita_jit_no_inline on its target, so this is also
 * where the hooked-method list for the AOT compiler comes from: each target is
 * logged as "aot-hooked: <assembly> <token> <name>" (scripts/build-aot.sh keeps
 * those methods out of the AOT images and marks them no-inline there too). */
#include <config.h>
#include <mono/metadata/class-internals.h>
#include <mono/metadata/attrdefs.h>
#include <mono/metadata/tabledefs.h>
#include <mono/metadata/debug-helpers.h>
#include <mono/metadata/image.h>

extern void monovita_logf (const char *fmt, ...);

void vita_jit_no_inline(MonoMethod *method)
{
    if (!method) return;
    method->iflags |= MONO_METHOD_IMPL_ATTR_NOINLINING;
    {
        char *name = mono_method_full_name (method, TRUE);
        monovita_logf ("aot-hooked: %s 0x%08x %s", mono_image_get_name (m_class_get_image (method->klass)),
                       mono_method_get_token (method), name);
        g_free (name);
    }
}

int vita_jit_aggressive_inline(MonoMethod *method)
{
    if (!method || (method->iflags & MONO_METHOD_IMPL_ATTR_NOINLINING)) return 0;
    method->iflags |= METHOD_IMPL_ATTRIBUTE_AGGRESSIVE_INLINING;
    return 1;
}

/* ---- jit-census.txt -------------------------------------------------------
 * Every method the JIT compiles, as "<assembly> 0x<token>" of its generic
 * definition, appended once each to ux0:data/Celeste/jit-census.log. That is the
 * method list for profile-guided AOT (scripts/build-aot.sh --census): only code
 * the game actually runs needs room in the ~20 MiB of executable memory. */
#include <mono/metadata/class-internals.h>
#include <psp2/io/fcntl.h>
#include <stdio.h>

static int g_census = -1;
static GHashTable *g_census_seen;
static int g_jitmap = -1;
static SceUID g_jitmap_fd = -1;

/* jit-map.txt: every JIT-compiled method's code range and name, appended to
 * jit-map.log, so addresses in a coredump or the sampler can be named. */
static void vita_jit_map (MonoMethod *method, void *code, int code_len)
{
    char line[400];
    char *name;
    int n;
    if (g_jitmap < 0) {
        SceUID fd = sceIoOpen ("ux0:data/Celeste/jit-map.txt", SCE_O_RDONLY, 0);
        g_jitmap = fd >= 0;
        if (fd >= 0) {
            sceIoClose (fd);
            g_jitmap_fd = sceIoOpen ("ux0:data/Celeste/jit-map.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
        }
    }
    if (!g_jitmap || g_jitmap_fd < 0 || !code)
        return;
    name = mono_method_full_name (method, TRUE);
    n = snprintf (line, sizeof (line), "%08x %6d %s\n", (unsigned) (uintptr_t) code, code_len, name ? name : "?");
    if (name)
        g_free (name);
    if (n > (int) sizeof (line) - 1)
        n = sizeof (line) - 1;
    sceIoWrite (g_jitmap_fd, line, n);
}

void vita_jit_census (MonoMethod *method, void *code, int code_len)
{
    char line[160];
    MonoMethod *def = method;
    SceUID fd;
    int n;
    if (method)
        vita_jit_map (method, code, code_len);
    if (g_census == 0 || !method)
        return;
    if (g_census < 0) {
        fd = sceIoOpen ("ux0:data/Celeste/jit-census.txt", SCE_O_RDONLY, 0);
        g_census = fd >= 0;
        if (fd >= 0)
            sceIoClose (fd);
        if (!g_census)
            return;
        g_census_seen = g_hash_table_new (NULL, NULL);
    }
    if (method->wrapper_type != MONO_WRAPPER_NONE)
        return;
    if (method->is_inflated)
        def = ((MonoMethodInflated *) method)->declaring;
    if (g_hash_table_lookup (g_census_seen, def))
        return;
    g_hash_table_insert (g_census_seen, def, def);
    n = snprintf (line, sizeof (line), "%s 0x%08x\n", mono_image_get_name (m_class_get_image (def->klass)),
                  mono_method_get_token (def));
    fd = sceIoOpen ("ux0:data/Celeste/jit-census.log", SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
    if (fd >= 0) {
        sceIoWrite (fd, line, n);
        sceIoClose (fd);
    }
}
