/* Managed-to-managed detours with runtime-derived signatures. The generated
 * methods have an explicit SpriteBatch argument in place of instance `this`;
 * every remaining type is identical. Both sides retain Mono's GC stack maps.
 * No unmanaged struct ABI, object access, or allocation in the drawing path. */
#include <stdint.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
#include <mono/metadata/loader.h>
#include <mono/metadata/object.h>
#include <mono/jit/jit.h>

extern void monovita_logf(const char *, ...);
extern void vita_jit_no_inline(MonoMethod *method);
extern void vita_codeman_begin_write(void);
extern void vita_codeman_end_write(void);
extern void vita_codeman_flush_icache(void *, size_t);
extern int vita_codeman_is_aot_image(const void *ptr);

void vita_sprite_fast_install(MonoDomain *domain, const char *hook_path)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/sprite-fast.txt", SCE_O_RDONLY, 0777);
    MonoAssembly *fna, *hook;
    MonoClass *batch, *factory;
    MonoMethod *method, *build, *verify, *originals[2], *pairs[4];
    MonoArray *handles;
    MonoObject *exception = NULL;
    void *iter = NULL;
    unsigned count = 0, i;
    unsigned char *code[2];
    unsigned char saved[2][8];
    uintptr_t targets[2];
    if (fd < 0) return;
    sceIoClose(fd);
    fna = mono_assembly_load_with_partial_name("FNA", NULL);
    hook = mono_domain_assembly_open(domain, hook_path);
    batch = fna ? mono_class_from_name(mono_assembly_get_image(fna), "Microsoft.Xna.Framework.Graphics", "SpriteBatch") : NULL;
    factory = hook ? mono_class_from_name(mono_assembly_get_image(hook), "CelesteVita", "SpriteFastPath") : NULL;
    build = factory ? mono_class_get_method_from_name(factory, "Build", 0) : NULL;
    verify = factory ? mono_class_get_method_from_name(factory, "VerifyPatched", 0) : NULL;
    if (!batch || !build || !verify) goto failed;
    while ((method = mono_class_get_methods(batch, &iter))) {
        MonoMethodSignature *sig = mono_method_signature(method);
        if (!strcmp(mono_method_get_name(method), "Draw") && mono_signature_is_instance(sig)
            && mono_signature_get_param_count(sig) == 9) {
            if (count >= 2) goto failed;
            originals[count++] = method;
            vita_jit_no_inline(method);
        }
    }
    if (count != 2) goto failed;
    handles = (MonoArray *) mono_runtime_invoke(build, NULL, NULL, &exception);
    if (exception || !handles || mono_array_length(handles) != 4) goto failed;
    /* Copy the handles before compilation can allocate/collect the result array.
     * Dynamic methods themselves are rooted by the factory's static delegates. */
    for (i = 0; i < 4; i++) pairs[i] = (MonoMethod *)mono_array_get(handles, uintptr_t, i);
    if (pairs[0] == pairs[2]) goto failed;
    /* Resolve all code before changing either entry. The managed factory has
     * already compared both replacements against the original on this device. */
    for (i = 0; i < 2; i++) {
        MonoMethod *original = pairs[i * 2];
        MonoMethod *replacement = pairs[i * 2 + 1];
        if ((original != originals[0] && original != originals[1]) || !replacement) goto failed;
        code[i] = mono_compile_method(original);
        targets[i] = (uintptr_t) mono_compile_method(replacement);
        if (!code[i] || !targets[i]) goto failed;
        if (vita_codeman_is_aot_image(code[i])) {
            monovita_logf("sprite-fast: Draw is precompiled AOT code; hook skipped");
            goto failed;
        }
    }
    vita_codeman_begin_write();
    for (i = 0; i < 2; i++) {
        int thumb = (uintptr_t) code[i] & 1;
        unsigned char *at = (unsigned char *) ((uintptr_t) code[i] & ~(uintptr_t)1);
        uint32_t jump[2] = { thumb ? 0xf000f8dfu : 0xe51ff004u, (uint32_t)targets[i] };
        memcpy(saved[i], at, 8);
        memcpy(at, jump, sizeof(jump));
        vita_codeman_flush_icache(at, sizeof(jump));
    }
    vita_codeman_end_write();
    mono_runtime_invoke(verify, NULL, NULL, &exception);
    if (exception) {
        MonoObject *inner = NULL;
        MonoString *text = mono_object_to_string(exception, &inner);
        char *utf8 = (text && !inner) ? mono_string_to_utf8(text) : NULL;
        monovita_logf("sprite-fast: post-install check threw: %s", utf8 ? utf8 : "(no message)");
        if (utf8) mono_free(utf8);
        vita_codeman_begin_write();
        for (i = 0; i < 2; i++) {
            unsigned char *at = (unsigned char *)((uintptr_t)code[i] & ~(uintptr_t)1);
            memcpy(at, saved[i], 8);
            vita_codeman_flush_icache(at, 8);
        }
        vita_codeman_end_write();
        goto failed;
    }
    monovita_logf("sprite-fast: two scaled Draw wrappers enabled; runtime reference checks passed");
    return;
failed:
    monovita_logf("sprite-fast: installation failed; original Draw retained");
}
