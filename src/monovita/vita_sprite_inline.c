#include <mono/metadata/appdomain.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
#include <mono/metadata/loader.h>
#include <string.h>
#include <psp2/io/fcntl.h>

extern void monovita_logf(const char *, ...);
extern int vita_jit_aggressive_inline(MonoMethod *method);

/* Restrict the larger budget to sprite wrappers. Raising MONO_INLINELIMIT
 * globally also expands unrelated game code and exhausted the 24 MiB C heap
 * while JIT-compiling a level. Keep the original IL and all JIT safety guards;
 * only relax its size/cost heuristic for these named methods. NoInlining on
 * detours always wins, including GenerateVertexInfo (never selected here).
 * Run after the content/native hooks and before managed Main. In particular,
 * keep the native vertex verifier's startup class initialization outside this
 * experiment. Previously compiled effect entry points retain their defaults. */
static int inline_class(MonoImage *image, const char *space, const char *name,
                        int selection)
{
    MonoClass *klass = image ? mono_class_from_name(image, space, name) : NULL;
    MonoMethod *method;
    void *iter = NULL;
    int count = 0;
    while (klass && (method = mono_class_get_methods(klass, &iter))) {
        const char *m = mono_method_get_name(method);
        int selected = selection == 0 ? !strncmp(m, "op_", 3) :
            !strcmp(m, "Draw") ||
            !strcmp(m, selection == 1 ? "DrawCentered" : "CheckBegin");
        if (selected) count += vita_jit_aggressive_inline(method);
    }
    return count;
}

void vita_jit_sprite_inline(MonoImage *game)
{
    char mode[16] = {0};
    SceUID fd = sceIoOpen("ux0:data/Celeste/jit-sprite-inline.txt", SCE_O_RDONLY, 0777);
    MonoAssembly *fna;
    MonoImage *image;
    int vectors, textures = 0, sprites = 0;
    if (fd < 0) return;
    sceIoRead(fd, mode, sizeof(mode) - 1);
    sceIoClose(fd);
    mode[strcspn(mode, "\r\n")] = 0;
    if (strcmp(mode, "math") && strcmp(mode, "sprites")) return;
    fna = mono_assembly_load_with_partial_name("FNA", NULL);
    image = fna ? mono_assembly_get_image(fna) : NULL;
    vectors = inline_class(image, "Microsoft.Xna.Framework", "Vector2", 0);
    if (!strcmp(mode, "sprites")) {
        textures = inline_class(game, "Monocle", "MTexture", 1);
        sprites = inline_class(image, "Microsoft.Xna.Framework.Graphics", "SpriteBatch", 2);
    }
    if (!vectors || (!strcmp(mode, "sprites") && (!textures || !sprites))) {
        monovita_logf("sprite-inline: lookup failed; reject this experiment");
        return;
    }
    monovita_logf("sprite-inline: mode=%s vector=%d mtexture=%d spritebatch=%d",
                 mode, vectors, textures, sprites);
}

/* jit-list-inline.txt: let the JIT inline List<T>'s indexer, Count and its
 * struct enumerator (GetEnumerator/MoveNext/Current/Dispose). Each is a few
 * field loads and a compare, but slightly over the default 20-byte IL limit, so
 * every `foreach (X x in list)` in JIT-compiled game code paid a call per step:
 * 205 ns an element against 60 ns for an array (microbench.txt). Inlining keeps
 * the IL and its checks (version, bounds), so behaviour is unchanged. Set
 * before managed Main, i.e. before the game's List<T> instantiations exist
 * (an inflated method copies these flags from its definition). */
static int inline_named(MonoClass *klass, const char *const *names)
{
    MonoMethod *method;
    void *iter = NULL;
    int count = 0, i;
    while (klass && (method = mono_class_get_methods(klass, &iter)))
        for (i = 0; names[i]; i++)
            if (!strcmp(mono_method_get_name(method), names[i]))
                count += vita_jit_aggressive_inline(method);
    return count;
}

void vita_jit_list_inline(void)
{
    static const char *const list_names[] = { "get_Item", "get_Count", "GetEnumerator", NULL };
    static const char *const enum_names[] = { ".ctor", "MoveNext", "get_Current", "Dispose", NULL };
    SceUID fd = sceIoOpen("ux0:data/Celeste/jit-list-inline.txt", SCE_O_RDONLY, 0777);
    MonoClass *list, *nested, *enumerator = NULL;
    void *iter = NULL;
    int a, b;
    if (fd < 0) return;
    sceIoClose(fd);
    list = mono_class_from_name(mono_get_corlib(), "System.Collections.Generic", "List`1");
    while (list && (nested = mono_class_get_nested_types(list, &iter)))
        if (!strcmp(mono_class_get_name(nested), "Enumerator"))
            enumerator = nested;
    a = inline_named(list, list_names);
    b = inline_named(enumerator, enum_names);
    monovita_logf("list-inline: List<T> %d methods, enumerator %d methods marked for inlining", a, b);
}
