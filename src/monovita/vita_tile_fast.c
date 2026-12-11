/* Runtime-generated managed game hot paths. Both entries use the exact game
 * types; native code does not access game object layouts or struct ABIs. */
#include <stdint.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/class.h>
#include <mono/metadata/loader.h>
#include <mono/metadata/object.h>
#include <mono/jit/jit.h>
extern void monovita_logf(const char *, ...);
extern void monovita_host_log_flush(void) __attribute__((weak));
extern void vita_jit_no_inline(MonoMethod *);
extern int vita_codeman_is_aot_image(const void *ptr);
extern void vita_codeman_begin_write(void);
extern void vita_codeman_end_write(void);
extern void vita_codeman_flush_icache(void *, size_t);

static MonoClass *find_game_class(MonoImage *image, const char *name_space, const char *name)
{
    if (!strchr(name, '+'))
        return mono_class_from_name(image, name_space, name);

    char nested_name[256];
    size_t length = strlen(name);
    if (length >= sizeof(nested_name))
        return NULL;
    for (size_t i = 0; i <= length; ++i) {
        nested_name[i] = name[i] == '+' ? '/' : name[i];
    }

    /* This embedding API enters GC-unsafe mode before taking metadata locks.
     * The nested-type iterator does not, and these hooks also run from P/Invoke. */
    return mono_class_from_name(image, name_space, nested_name);
}

static int install_renderer(MonoDomain *domain, MonoAssembly *game, const char *hook_path,
    const char *marker, const char *type_namespace, const char *type_name,
    const char *method_name, int parameters,
    const char *factory_name, const char *tag, const char *description)
{
    SceUID fd = sceIoOpen(marker, SCE_O_RDONLY, 0777);
    MonoAssembly *hook;
    MonoClass *grid, *factory;
    MonoMethod *original, *build, *verify, *reference, *replacement;
    MonoArray *handles;
    MonoObject *exception = NULL;
    unsigned char *code, *at, saved[8];
    uintptr_t target;
    uint32_t jump[2];
    if (fd < 0) return 0;
    sceIoClose(fd);
    hook = mono_domain_assembly_open(domain, hook_path);
    grid = find_game_class(mono_assembly_get_image(game), type_namespace, type_name);
    factory = hook ? mono_class_from_name(mono_assembly_get_image(hook), "CelesteVita", factory_name) : NULL;
    /* parameters < 0: the name is overloaded with the same parameter count, so
     * the factory's Build picks the overload; it must still be a method of this
     * class with this name (checked below). */
    original = (grid && parameters >= 0) ? mono_class_get_method_from_name(grid, method_name, parameters) : NULL;
    build = factory ? mono_class_get_method_from_name(factory, "Build", 0) : NULL;
    verify = factory ? mono_class_get_method_from_name(factory, "VerifyPatched", 0) : NULL;
    reference = factory ? mono_class_get_method_from_name(factory, "VerifyReference", 0) : NULL;
    if ((!original && parameters >= 0) || !grid || !build || !verify) goto failed;
    if (original) vita_jit_no_inline(original);
    monovita_logf("%s: preparing runtime replacement", tag);
    if (monovita_host_log_flush != NULL) monovita_host_log_flush();
    handles = (MonoArray *)mono_runtime_invoke(build, NULL, NULL, &exception);
    if (exception || !handles || mono_array_length(handles) != 2) {
        monovita_logf("%s: Build %s", tag, exception ? "threw" : "returned no replacement");
        goto failed;
    }
    if (parameters < 0) {
        MonoMethod *chosen = (MonoMethod *)mono_array_get(handles, uintptr_t, 0);
        if (!chosen || mono_method_get_class(chosen) != grid || strcmp(mono_method_get_name(chosen), method_name)) {
            monovita_logf("%s: Build chose a method outside %s.%s", tag, type_name, method_name);
            goto failed;
        }
        original = chosen;
        vita_jit_no_inline(original);
    }
    if (mono_array_get(handles, uintptr_t, 0) != (uintptr_t)original) {
        monovita_logf("%s: Build chose %p, the installer resolved %s/%d to %p", tag,
                      (void *)mono_array_get(handles, uintptr_t, 0), method_name, parameters, (void *)original);
        goto failed;
    }
    replacement = (MonoMethod *)mono_array_get(handles, uintptr_t, 1);
    if (!replacement) { monovita_logf("%s: no replacement handle", tag); goto failed; }
    code = mono_compile_method(original);
    target = (uintptr_t)mono_compile_method(replacement);
    if (!code || !target) {
        monovita_logf("%s: compile failed (original %p, replacement %p)", tag, code, (void *)target);
        goto failed;
    }
    if (vita_codeman_is_aot_image(code)) {
        monovita_logf("%s: target is precompiled AOT code; hook skipped (rebuild the AOT images with it listed)", tag);
        goto failed;
    }
    if (reference != NULL) {
        monovita_logf("%s: checking original %p against replacement %p", tag, code, (void *)target);
        if (monovita_host_log_flush != NULL) monovita_host_log_flush();
        mono_runtime_invoke(reference, NULL, NULL, &exception);
        if (exception) {
            MonoObject *inner = NULL;
            MonoString *text = mono_object_to_string(exception, &inner);
            char *utf8 = (text && !inner) ? mono_string_to_utf8(text) : NULL;
            monovita_logf("%s: reference check threw: %s", tag, utf8 ? utf8 : "(no message)");
            if (utf8) mono_free(utf8);
            goto failed;
        }
    }
    at = (unsigned char *)((uintptr_t)code & ~(uintptr_t)1);
    memcpy(saved, at, 8);
    jump[0] = (uintptr_t)code & 1 ? 0xf000f8dfu : 0xe51ff004u;
    jump[1] = (uint32_t)target;
    vita_codeman_begin_write();
    memcpy(at, jump, 8);
    vita_codeman_flush_icache(at, 8);
    vita_codeman_end_write();
    mono_runtime_invoke(verify, NULL, NULL, &exception);
    if (exception) {
        MonoObject *inner = NULL;
        MonoString *text = mono_object_to_string(exception, &inner);
        char *utf8 = (text && !inner) ? mono_string_to_utf8(text) : NULL;
        vita_codeman_begin_write();
        memcpy(at, saved, 8);
        vita_codeman_flush_icache(at, 8);
        vita_codeman_end_write();
        monovita_logf("%s: post-install check threw: %s", tag, utf8 ? utf8 : "(no message)");
        if (utf8) mono_free(utf8);
        goto failed;
    }
    monovita_logf("%s: %s; reference and post-install checks passed", tag, description);
    return 1;
failed:
    monovita_logf("%s: installation failed; original %s retained", tag, method_name);
    return 0;
}

void vita_tile_fast_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/tile-fast.txt",
        "Monocle", "TileGrid", "RenderAt", 1, "TileGridFast", "tile-fast", "segment renderer enabled");
}

void vita_particle_fast_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/particle-fast.txt",
        "Monocle", "ParticleSystem", "Render", 0, "ParticleFast", "particle-fast", "active-slot renderer enabled");
}

void vita_flag_fast_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/flag-fast.txt",
        "Celeste", "CliffsideWindFlag", "Update", 0, "FlagFast", "flag-fast", "shared wind update enabled");
}

void vita_target_names_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/rt-names.txt",
        "Monocle", "VirtualRenderTarget", "Reload", 0, "TargetNames", "rt-names",
        "named render-target scopes enabled");
}

void vita_barrier_cull_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/barrier-cull.txt",
        "Celeste", "SeekerBarrier", "Update", 0, "BarrierParticles", "barrier-cull",
        "off-screen decorative particle culling enabled");
}

void vita_tentacle_math_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/tentacle-math.txt",
        "Celeste", "ReflectionTentacles", "UpdateVertices", 0, "TentacleMath", "tentacle-math",
        "cached segment powers enabled");
}

void vita_tentacle_mesh_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    /* Install the consumer first. If either patch fails, the original update
     * still produces a complete mesh for every simulation step. */
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/tentacle-mesh.txt",
        "Celeste", "ReflectionTentacles", "Render", 0, "TentacleMeshRender", "tentacle-mesh",
        "snapshot renderer enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/tentacle-mesh.txt",
        "Celeste", "ReflectionTentacles", "UpdateVertices", 0, "TentacleMeshUpdate", "tentacle-mesh",
        "mesh snapshots enabled");
}

void vita_boss_starfield_math_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/boss-starfield-math.txt",
        "Celeste", "FinalBossStarfield", "Update", 1, "BossStarfieldMath", "boss-starfield-math",
        "settled star headings reused exactly");
}

void vita_water_mesh_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    /* A failed producer install leaves the original complete mesh available. */
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/water-mesh.txt",
        "Celeste", "Water+Surface", "Render", 1, "WaterMeshRender", "water-mesh",
        "snapshot renderer enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/water-mesh.txt",
        "Celeste", "Water+Surface", "Update", 0, "WaterMeshUpdate", "water-mesh",
        "mesh snapshots enabled");
}

void vita_crystal_debris_budget_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/crystal-debris-budget.txt",
        "Celeste", "CrystalStaticSpinner", "Destroy", 1, "CrystalDebrisBudget", "crystal-debris-budget",
        "Reflection fall fragment budget enabled");
}

void vita_static_clouds_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/static-clouds.txt",
        "Celeste", "Decal", "Added", 1, "StaticClouds", "static-clouds",
        "static parallax clouds omit empty updates");
}

void vita_crystal_fillers_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    const char *marker = "ux0:data/Celeste/crystal-fillers.txt";
    char mode[16] = {0};
    if (!install_renderer(domain, game, hook_path, marker,
        "Celeste", "CrystalStaticSpinner", "AddSprite", 1, "CrystalFillers", "crystal-fillers",
        "connector render identities registered")) return;
    monovita_logf("crystal-fillers: connector render culling installed");
    SceUID fd = sceIoOpen(marker, SCE_O_RDONLY, 0777);
    if (fd < 0) return;
    sceIoRead(fd, mode, sizeof(mode) - 1);
    sceIoClose(fd);
    mode[strcspn(mode, "\r\n")] = 0;
    if (!strcmp(mode, "idle")) {
        install_renderer(domain, game, hook_path, marker,
            "Celeste", "CrystalStaticSpinner", "CreateSprites", 0, "CrystalBorders", "crystal-borders",
            "render-only children omit empty updates");
    }
}

void vita_starfield_pause_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/starfield-pause.txt",
        "Celeste", "Starfield", "Update", 1, "StarfieldPause", "starfield-pause",
        "hidden backdrop animation pause enabled");
}

void vita_collision_lists_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path);

void vita_collision_fast_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/collision-fast.txt",
        "Monocle", "Collide", "Check", 2, "CollisionPair", "collision-fast",
        "hitbox pair checks enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/collision-fast.txt",
        "Monocle", "Collide", "Check", 3, "CollisionAt", "collision-fast",
        "hitbox offset checks enabled");
    vita_collision_lists_install(domain, game, hook_path);
}

/* collision-fast + compiled hooks: the tracker-list scans (CollideCheck<T>,
 * CollideFirst<T>, CollideAll<T>) as compiled loops over the List. Only after
 * the compiled pair check is in place, since the loops call it directly. */
void vita_collision_lists_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/compiled-hooks.txt",
        "Monocle", "Collide", "Check", -1, "CollisionListCheck", "collision-lists",
        "compiled Collide.Check(Entity, list) enabled");
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/compiled-hooks.txt",
        "Monocle", "Collide", "First", -1, "CollisionListFirst", "collision-lists",
        "compiled Collide.First(Entity, list) enabled");
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/compiled-hooks.txt",
        "Monocle", "Collide", "All", -1, "CollisionListAll", "collision-lists",
        "compiled Collide.All(Entity, list, into) enabled");
}

void vita_camera_edges_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    static const char *edges[] = { "Left", "Right", "Top", "Bottom" };
    static const char *methods[] = { "get_Left", "get_Right", "get_Top", "get_Bottom" };
    static const char *factories[] = { "CameraLeft", "CameraRight", "CameraTop", "CameraBottom" };
    unsigned i;
    for (i = 0; i < 4; i++)
        install_renderer(domain, game, hook_path, "ux0:data/Celeste/camera-edges.txt",
            "Monocle", "Camera", methods[i], 0, factories[i], "camera-edges", edges[i]);
}

void vita_dialogue_voice_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/dialogue-voice.txt",
        "Celeste", "Textbox", "EaseOpen", 0, "DialogueVoiceWait", "dialogue-voice",
        "asynchronous first-line voice wait enabled");
}

void vita_lightning_edges_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/lightning-edges.txt",
        "Celeste", "LightningRenderer", "ToggleEdges", 1, "LightningEdges", "lightning-edges",
        "visibility scan deferral enabled");
}

void vita_sine_ease_install(MonoDomain *domain, const char *hook_path)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/sine-ease.txt", SCE_O_RDONLY, 0777);
    MonoObject *exception = NULL;
    if (fd < 0) return;
    sceIoClose(fd);

    /* This replaces an easing delegate after numeric verification, without
     * patching the compiler-generated closure's native entry point. */
    MonoAssembly *hook = mono_domain_assembly_open(domain, hook_path);
    MonoClass *factory = hook ? mono_class_from_name(mono_assembly_get_image(hook),
        "CelesteVita", "SineEase") : NULL;
    MonoMethod *install = factory ? mono_class_get_method_from_name(factory, "Install", 0) : NULL;
    MonoObject *result = install ? mono_runtime_invoke(install, NULL, NULL, &exception) : NULL;
    if (!exception && result && *(uint8_t *)mono_object_unbox(result))
        monovita_logf("sine-ease: endpoint cache enabled; exact numeric checks passed");
    else
        monovita_logf("sine-ease: installation failed; original delegate retained");
}

void vita_blackhole_colors_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/blackhole-colors.txt",
        "Celeste", "BlackholeBG", "Update", 1, "BlackholeColors", "blackhole-colors",
        "colour table cache enabled");
}

void vita_scene_intervals_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/scene-intervals.txt",
        "Monocle", "Scene", "OnInterval", 2, "SceneIntervals", "scene-intervals",
        "exact timer floor enabled");
}

void vita_pathfinder_grid_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/pathfinder-grid.txt",
        "Celeste", "Pathfinder", "Find", 5, "PathfinderGrid", "pathfinder-grid",
        "navigation grid and priority search fast paths enabled");
}

void vita_debris_pause_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/debris-pause.txt",
        "Celeste", "FloatingDebris", "Update", 0, "DebrisPause", "debris-pause",
        "stationary offscreen animation pause enabled");
}

void vita_platform_round_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/platform-round.txt",
        "Celeste", "Platform", "MoveH", 1, "PlatformRoundH", "platform-round",
        "horizontal pixel rounding enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/platform-round.txt",
        "Celeste", "Platform", "MoveV", 1, "PlatformRoundV", "platform-round",
        "vertical pixel rounding enabled");
}

void vita_rider_list_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/rider-list.txt",
        "Celeste", "Solid", "HasRider", 0, "SolidRiderList", "rider-list",
        "solid actor scan enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/rider-list.txt",
        "Celeste", "JumpThru", "HasRider", 0, "JumpRiderList", "rider-list",
        "jump-through actor scan enabled");
}

void vita_update_lists_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/update-lists.txt",
        "Monocle", "EntityList", "Update", 0, "EntityListUpdate", "update-lists",
        "entity iteration enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/update-lists.txt",
        "Monocle", "ComponentList", "Update", 0, "ComponentListUpdate", "update-lists",
        "component iteration enabled");
}

void vita_blackhole_mesh_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    /* Install the consumer first so a failed setup leaves complete geometry. */
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/blackhole-mesh.txt",
        "Celeste", "BlackholeBG", "BeforeRender", 1, "BlackholeMeshRender", "blackhole-mesh",
        "snapshot renderer enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/blackhole-mesh.txt",
        "Celeste", "BlackholeBG", "Update", 1, "BlackholeMeshUpdate", "blackhole-mesh",
        "geometry deferral enabled");
}

void vita_render_lists_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    if (!install_renderer(domain, game, hook_path, "ux0:data/Celeste/render-lists.txt",
        "Monocle", "EntityList", "RenderExcept", 1, "EntityListRender", "render-lists",
        "entity iteration enabled")) return;
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/render-lists.txt",
        "Monocle", "ComponentList", "Render", 0, "ComponentListRender", "render-lists",
        "component iteration enabled");
}

void vita_clutter_wave_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/clutter-math.txt", SCE_O_RDONLY, 0777);
    int approximate = fd >= 0;
    if (approximate) sceIoClose(fd);
    install_renderer(domain, game, hook_path,
        approximate ? "ux0:data/Celeste/clutter-math.txt" : "ux0:data/Celeste/clutter-wave.txt",
        "Celeste", "ClutterBlock", "get_WaveTarget", 0, "ClutterWave",
        approximate ? "clutter-math" : "clutter-wave",
        approximate ? "bounded sine approximation enabled" : "exact sine cache enabled");
}

void vita_clutter_cull_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    const char *cull_marker = "ux0:data/Celeste/clutter-cull.txt";
    const char *contact_marker = "ux0:data/Celeste/clutter-contact.txt";
    SceUID fd = sceIoOpen(cull_marker, SCE_O_RDONLY, 0777);
    int cull = fd >= 0;
    if (cull) sceIoClose(fd);
    fd = sceIoOpen(contact_marker, SCE_O_RDONLY, 0777);
    int contact = fd >= 0;
    if (contact) sceIoClose(fd);
    if (!cull && !contact) return;

    if (cull && !install_renderer(domain, game, hook_path, cull_marker,
        "Monocle", "Entity", "Render", 0, "ClutterCullRender", "clutter-cull",
        "offscreen image culling enabled")) return;
    /* Both options share one generated Update entry, so they compose without
     * patching the same method twice. */
    if (install_renderer(domain, game, hook_path, cull ? cull_marker : contact_marker,
        "Celeste", "ClutterBlock", "Update", 0, "ClutterCullUpdate",
        cull ? "clutter-cull" : "clutter-contact",
        cull ? "offscreen decorative pause enabled" : "enclosed contact checks skipped") && contact)
        monovita_logf("clutter-contact: enclosed contact checks skipped; update installed");
}

void vita_tracker_types_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    install_renderer(domain, game, hook_path, "ux0:data/Celeste/tracker-types.txt",
        "Monocle", "Tracker", ".ctor", 0, "TrackerTypes", "tracker-types",
        "reference type equality for tracked entity and component tables");
}

void vita_ignorecase_lookups_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    const char *m = "ux0:data/Celeste/ignorecase-lookups.txt";
    install_renderer(domain, game, hook_path, m, "Monocle", "Atlas", ".ctor", 0, "AtlasLookups",
        "ignorecase-lookups", "atlas texture names use the fast ignore-case comparer");
    install_renderer(domain, game, hook_path, m, "Monocle", "Sprite", ".ctor", 2, "SpriteCtorLookups",
        "ignorecase-lookups", "sprite animation names use the fast ignore-case comparer");
    install_renderer(domain, game, hook_path, m, "Monocle", "Sprite", "Reset", 2, "SpriteResetLookups",
        "ignorecase-lookups", "sprite reset uses the fast ignore-case comparer");
    install_renderer(domain, game, hook_path, m, "Monocle", "Sprite", "CloneInto", 1, "SpriteCloneLookups",
        "ignorecase-lookups", "sprite clones use the fast ignore-case comparer");
}

/* Compiled hooks (src/fasthook, LLVM AOT-compiled with the game images). Both
 * decline unless CelesteVitaFast.dll is installed and compiled-hooks.txt exists. */
void vita_compiled_render_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path)
{
    const char *m = "ux0:data/Celeste/compiled-hooks.txt";
    install_renderer(domain, game, hook_path, m, "Monocle", "Image", "Render", 0, "CompiledImageRender",
        "image-render", "compiled Image.Render enabled");
    install_renderer(domain, game, hook_path, m, "Celeste", "CrystalStaticSpinner+Border", "Render", 0,
        "CompiledCrystalBorder", "crystal-border-render", "compiled crystal outline enabled");
    install_renderer(domain, game, hook_path, m, "Celeste", "WindSnowFG", "Render", 1,
        "CompiledWindSnow", "wind-snow", "compiled WindSnowFG.Render enabled");
    install_renderer(domain, game, hook_path, m, "Monocle", "TileGrid", "Render", 0,
        "CompiledTileGrid", "tilegrid-clip", "grids with an empty camera clip skipped");
    install_renderer(domain, game, hook_path, m, "Celeste", "FloatySpaceBlock", "MoveToTarget", 0,
        "CompiledFloaty", "floaty-moves", "compiled FloatySpaceBlock.MoveToTarget enabled");
    install_renderer(domain, game, hook_path, m, "Celeste", "PlayerCollider", "Check", 1,
        "CompiledPlayerCollider", "player-collider", "compiled PlayerCollider.Check enabled");
    install_renderer(domain, game, hook_path, m, "Celeste", "AnimatedTiles", "Update", 0,
        "CompiledAnimatedTilesUpdate", "animated-tiles", "compiled AnimatedTiles.Update enabled");
    install_renderer(domain, game, hook_path, m, "Celeste", "AnimatedTiles", "RenderAt", 1,
        "CompiledAnimatedTilesRender", "animated-tiles-render", "compiled AnimatedTiles.RenderAt enabled");
    /* decal-cull.txt: off-view culling (decals, barrier particles). Separately
     * switchable because it changes which off-screen sprites are submitted. */
    SceUID fd = sceIoOpen("ux0:data/Celeste/decal-cull.txt", SCE_O_RDONLY, 0777);
    if (fd >= 0) {
        sceIoClose(fd);
        install_renderer(domain, game, hook_path, m, "Celeste", "Decal", "Render", 0,
            "CompiledDecalRender", "decal-cull", "off-screen decals skipped");
        install_renderer(domain, game, hook_path, m, "Celeste", "SeekerBarrier", "Render", 0,
            "CompiledBarrierRender", "barrier-render", "off-view barrier particles skipped");
    }
}

/* Detours for corlib methods (pairs from a factory's Build), compiled hooks only:
 * String.StartsWith(string) / EndsWith(string). */
void vita_string_hooks_install(MonoDomain *domain, const char *hook_path)
{
    SceUID fd = sceIoOpen("ux0:data/Celeste/compiled-hooks.txt", SCE_O_RDONLY, 0777);
    MonoAssembly *hook;
    MonoClass *factory;
    MonoMethod *build, *verify, *pairs[4];
    MonoArray *handles;
    MonoObject *exception = NULL;
    unsigned char *code[2], saved[2][8];
    uintptr_t targets[2];
    unsigned i;
    if (fd < 0) return;
    sceIoClose(fd);
    hook = mono_domain_assembly_open(domain, hook_path);
    factory = hook ? mono_class_from_name(mono_assembly_get_image(hook), "CelesteVita", "CompiledStrings") : NULL;
    build = factory ? mono_class_get_method_from_name(factory, "Build", 0) : NULL;
    verify = factory ? mono_class_get_method_from_name(factory, "VerifyPatched", 0) : NULL;
    if (!build || !verify) goto failed;
    handles = (MonoArray *) mono_runtime_invoke(build, NULL, NULL, &exception);
    if (exception || !handles || mono_array_length(handles) != 4) goto failed;
    for (i = 0; i < 4; i++) pairs[i] = (MonoMethod *) mono_array_get(handles, uintptr_t, i);
    for (i = 0; i < 2; i++) {
        if (mono_method_get_class(pairs[i * 2]) != mono_get_string_class()) goto failed;
        vita_jit_no_inline(pairs[i * 2]);
        code[i] = mono_compile_method(pairs[i * 2]);
        targets[i] = (uintptr_t) mono_compile_method(pairs[i * 2 + 1]);
        if (!code[i] || !targets[i]) goto failed;
        if (vita_codeman_is_aot_image(code[i])) {
            monovita_logf("string-prefix: target is precompiled AOT code; hook skipped");
            goto failed;
        }
    }
    vita_codeman_begin_write();
    for (i = 0; i < 2; i++) {
        unsigned char *at = (unsigned char *) ((uintptr_t) code[i] & ~(uintptr_t) 1);
        uint32_t jump[2] = { (uintptr_t) code[i] & 1 ? 0xf000f8dfu : 0xe51ff004u, (uint32_t) targets[i] };
        memcpy(saved[i], at, 8);
        memcpy(at, jump, 8);
        vita_codeman_flush_icache(at, 8);
    }
    vita_codeman_end_write();
    mono_runtime_invoke(verify, NULL, NULL, &exception);
    if (exception) {
        vita_codeman_begin_write();
        for (i = 0; i < 2; i++) {
            unsigned char *at = (unsigned char *) ((uintptr_t) code[i] & ~(uintptr_t) 1);
            memcpy(at, saved[i], 8);
            vita_codeman_flush_icache(at, 8);
        }
        vita_codeman_end_write();
        goto failed;
    }
    monovita_logf("string-prefix: StartsWith/EndsWith(string) compiled; reference and post-install checks passed");
    return;
failed:
    monovita_logf("string-prefix: installation failed; original methods retained");
}
