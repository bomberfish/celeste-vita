/* Opt-in replacement of FNA's private vertex generator, resolved at runtime.
 * The ARM hard-float managed ABI passes its pointer in r0, the four-byte Color
 * in r1, the byte effects in r2, and all thirteen floats in s0-s12. This is the
 * C function's ABI too (mini-arm.c:get_call_info, RegTypeStructByVal).
 * No Celeste/FNA build reference, object-layout guesses, GC transitions or heap
 * accesses in the replacement. Verify the signature/layout and compare with the
 * original managed method on this device before installing the jump. */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifndef CV_SPRITE_VERIFY_HOST
#include <psp2/io/fcntl.h>
#endif
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
#include <mono/metadata/loader.h>
#include <mono/metadata/object.h>
#include <mono/jit/jit.h>
#include "vita_sprite_vertices.h"

extern void monovita_logf(const char *, ...);
extern void vita_codeman_begin_write(void);
extern void vita_codeman_end_write(void);
extern void vita_codeman_flush_icache(void *, size_t);

static int field_at(MonoClass *klass, const char *name, int offset)
{
    MonoClassField *f = mono_class_get_field_from_name(klass, name);
    int ok = f && mono_field_get_offset(f) == sizeof(MonoObject) + (unsigned) offset;
    if (!ok) monovita_logf("native-sprites: field %s offset %d, expected %u", name,
        f ? (int) mono_field_get_offset(f) : -1, (unsigned) sizeof(MonoObject) + offset);
    return ok;
}

static int compatible(MonoMethod *method)
{
    MonoMethodSignature *sig = mono_method_signature(method);
    MonoType *p[16];
    MonoClass *quad, *color;
    void *iter = NULL;
    unsigned i;
    static const char *fields[] = {
        "Position0", "Color0", "TextureCoordinate0", "Position1", "Color1", "TextureCoordinate1",
        "Position2", "Color2", "TextureCoordinate2", "Position3", "Color3", "TextureCoordinate3"
    };
    static const int offsets[] = { 0,12,16,24,36,40,48,60,64,72,84,88 };
    if (!sig || mono_signature_is_instance(sig) || mono_signature_get_param_count(sig) != 16
        || mono_type_get_type(mono_signature_get_return_type(sig)) != MONO_TYPE_VOID) return 0;
    for (i = 0; i < 16; i++) p[i] = mono_signature_get_params(sig, &iter);
    if (mono_type_get_type(p[0]) != MONO_TYPE_PTR
        || mono_type_get_type(p[9]) != MONO_TYPE_VALUETYPE
        || mono_type_get_type(p[15]) != MONO_TYPE_U1) return 0;
    for (i = 1; i < 15; i++)
        if (i != 9 && mono_type_get_type(p[i]) != MONO_TYPE_R4) return 0;
    quad = mono_class_from_mono_type(mono_type_get_ptr_type(p[0]));
    color = mono_class_from_mono_type(p[9]);
    if (!quad || !color || mono_class_value_size(quad, NULL) != 96
        || mono_class_value_size(color, NULL) != 4) return 0;
    for (i = 0; i < 12; i++) if (!field_at(quad, fields[i], offsets[i])) return 0;
    return 1;
}

static int verify_original(MonoMethod *method)
{
    unsigned test, i;
    for (test = 0; test < 32; test++) {
        struct { uint32_t before; CvSpriteVertex vertices[4]; uint32_t after; } original, native;
        void *pointer = original.vertices;
        float f[13] = { .125f, .25f, .0625f, .125f, 17.25f, -32.5f,
                        8, 16, .5f, .25f, 0, 1, .375f };
        uint32_t color = 0x197fa2e3u ^ (test * 0x1234567u);
        uint8_t effects = test & 3;
        void *args[16];
        MonoObject *exception = NULL;
        memset(&original, 0x5a, sizeof(original));
        memset(&native, 0x5a, sizeof(native));
        if (test & 4) { f[10] = .6f; f[11] = .8f; }
        if (test & 8) { f[2] = -f[2]; f[6] = -f[6]; }
        if (test & 16) { f[8] = 0; f[9] = 1; f[4] = 1920.125f; }
        /* Runtime invoke treats pointer arguments like references: the pointer
         * value itself, unlike the address used for scalar value arguments. */
        args[0] = pointer;
        for (i = 1; i < 9; i++) args[i] = &f[i - 1];
        args[9] = &color;
        for (i = 10; i < 15; i++) args[i] = &f[i - 2];
        args[15] = &effects;
        mono_runtime_invoke(method, NULL, args, &exception);
        if (exception) {
            monovita_logf("native-sprites: reference invoke exception in case %u: %s", test,
                mono_class_get_name(mono_object_get_class(exception)));
            return 0;
        }
        vita_sprite_vertices(native.vertices, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7],
            color, f[8], f[9], f[10], f[11], f[12], effects);
        if (original.before != native.before || original.after != native.after) return 0;
        for (i = 0; i < 4; i++) {
            CvSpriteVertex *a = &original.vertices[i], *b = &native.vertices[i];
            if (a->color != b->color || !isfinite(a->x) || !isfinite(a->y)
                || fabsf(a->x-b->x) > .0001f || fabsf(a->y-b->y) > .0001f
                || a->z != b->z || a->u != b->u || a->v != b->v) {
                monovita_logf("native-sprites: case %u vertex %u: got %.7g,%.7g,%.7g %08x %.7g,%.7g; expected %.7g,%.7g,%.7g %08x %.7g,%.7g",
                    test, i, a->x,a->y,a->z,a->color,a->u,a->v,b->x,b->y,b->z,b->color,b->u,b->v);
                return 0;
            }
        }
    }
    return 1;
}

#ifdef CV_SPRITE_VERIFY_HOST
int vita_sprite_verify_host(MonoMethod *method)
{
    return compatible(method) && verify_original(method);
}
#else
void vita_sprite_hook_install(void)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/native-sprites.txt", SCE_O_RDONLY, 0777);
    MonoAssembly *assembly;
    MonoClass *klass;
    MonoMethod *method;
    unsigned char *code, *at;
    unsigned char original[8];
    uint32_t jump[2];
    if (fd < 0) return;
    sceIoClose(fd);
    assembly = mono_assembly_load_with_partial_name("FNA", NULL);
    klass = assembly ? mono_class_from_name(mono_assembly_get_image(assembly),
        "Microsoft.Xna.Framework.Graphics", "SpriteBatch") : NULL;
    method = klass ? mono_class_get_method_from_name(klass, "GenerateVertexInfo", 16) : NULL;
    if (!method) {
        monovita_logf("native-sprites: method lookup failed; original retained");
        return;
    }
    if (!compatible(method)) {
        monovita_logf("native-sprites: signature/layout check failed; original retained");
        return;
    }
    {
        extern void vita_jit_no_inline(MonoMethod *method);
        vita_jit_no_inline(method);
    }
    if (!verify_original(method)) {
        monovita_logf("native-sprites: reference check failed; original retained");
        return;
    }
    code = mono_compile_method(method);
    if (!code) return;
    {
        extern int vita_codeman_is_aot_image(const void *ptr);
        if (vita_codeman_is_aot_image(code)) {
            monovita_logf("native-sprites: target is precompiled AOT code; original retained");
            return;
        }
    }
    at = (unsigned char *) ((uintptr_t) code & ~(uintptr_t) 1);
    jump[0] = ((uintptr_t) code & 1) ? 0xf000f8dfu : 0xe51ff004u;
    jump[1] = (uint32_t) (uintptr_t) vita_sprite_vertices;
    memcpy(original, at, sizeof(original));
    vita_codeman_begin_write();
    memcpy(at, jump, sizeof(jump));
    vita_codeman_flush_icache(at, sizeof(jump));
    vita_codeman_end_write();
    /* Invoke through the patched managed entry too, testing the direct ARM ABI.
     * The original comparison above protects math/layout; this protects the jump. */
    if (!verify_original(method)) {
        vita_codeman_begin_write();
        memcpy(at, original, sizeof(original));
        vita_codeman_flush_icache(at, sizeof(original));
        vita_codeman_end_write();
        monovita_logf("native-sprites: patched ABI verification failed; original restored");
        return;
    }
    monovita_logf("native-sprites: vertex generator enabled; 32 reference and ARM ABI cases passed");
}
#endif
