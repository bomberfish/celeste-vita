/* Opt-in coarse method timing. Mono's call instrumentation works even when
 * healthy JIT code never reaches the cooperative sampler's poll points.
 * No game assembly reference, method replacement, or background managed thread.
 * Inclusive times nest; exclusive times subtract other instrumented children,
 * not every callee. These are elapsed times and may include scheduling/waits. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#include <mono/metadata/class.h>
#include <mono/metadata/loader.h>
#include <mono/metadata/profiler.h>
#include <SDL2/SDL_atomic.h>

extern void monovita_logf(const char *fmt, ...);

typedef struct {
    const char *ns, *klass, *method;
    uint64_t inclusive, exclusive, longest;
    unsigned calls;
    int detail;
} Timer;
#define TIMER(ns, klass, method) { ns, klass, method, 0, 0, 0, 0, 0 }
#define DETAIL(ns, klass, method) { ns, klass, method, 0, 0, 0, 0, 1 }
static Timer timers[] = {
    TIMER("Monocle", "Engine", "Update"),
    TIMER("Monocle", "Engine", "Draw"),
    TIMER("Monocle", "EntityList", "Update"),
    TIMER("Monocle", "EntityList", "Render"),
    TIMER("Celeste", "Celeste", "Update"),
    TIMER("Celeste", "Celeste", "RenderCore"),
    TIMER("Celeste", "Level", "Update"),
    TIMER("Celeste", "Level", "BeforeRender"),
    TIMER("Celeste", "Level", "Render"),
    TIMER("Celeste", "Overworld", "Update"),
    TIMER("Celeste", "MountainModel", "Update"),
    TIMER("Celeste", "MountainModel", "BeforeRender"),
    TIMER("Celeste", "BloomRenderer", "Apply"),
    TIMER("Celeste", "LightingRenderer", "BeforeRender"),
    TIMER("Celeste", "LightingRenderer", "Render"),
    TIMER("Celeste", "DisplacementRenderer", "BeforeRender"),
    TIMER("Celeste", "GameplayRenderer", "Render"),
    TIMER("Celeste", "BackdropRenderer", "Render"),
    TIMER("Celeste", "Audio", "Update"),
    TIMER("Microsoft.Xna.Framework.Graphics", "SpriteBatch", "End"),
    TIMER("Microsoft.Xna.Framework.Graphics", "SpriteBatch", "FlushBatch"),
    TIMER("Microsoft.Xna.Framework.Graphics", "GraphicsDevice", "DrawIndexedPrimitives"),
    TIMER("Microsoft.Xna.Framework.Graphics", "GraphicsDevice", "DrawUserIndexedPrimitives"),
    TIMER("Microsoft.Xna.Framework.Graphics", "GraphicsDevice", "DrawPrimitives"),
    TIMER("Microsoft.Xna.Framework.Graphics", "VertexBuffer", "SetData"),
    TIMER("Monocle", "MInput", "Update"),
    TIMER("Monocle", "Scene", "BeforeRender"),
    TIMER("Celeste", "Distort", "Render"),
    TIMER("Celeste", "Glitch", "Apply"),
    TIMER("Celeste", "HudRenderer", "RenderContent"),
    TIMER("Celeste", "HiresSnow", "Render"),
    TIMER("Celeste", "Level", "AfterRender"),
    TIMER("Monocle", "EntityList", "UpdateLists"),
    TIMER("Celeste", "Level", "UpdateTime"),
    DETAIL("Celeste", "Player", "UnderwaterMusicCheck"),
    DETAIL("Celeste", "Audio", "set_MusicUnderwater"),
    DETAIL("Celeste", "Leader", "Update"),
    DETAIL("Celeste", "Level", "EnforceBounds"),
    DETAIL("Celeste", "SurfaceIndex", "GetPlatformByPriority"),
    DETAIL("Celeste", "Player", "SwimUnderwaterCheck"),
    DETAIL("Celeste", "Player", "DashCorrectCheck"),
    DETAIL("Celeste", "Player", "JumpThruBoostBlockedCheck"),
    DETAIL("Celeste", "Player", "get_InControl"),
    DETAIL("Monocle", "Entity", "CollideCheck"),
    DETAIL("Celeste", "Player", "NormalUpdate"),
    DETAIL("Celeste", "Player", "UpdateChaserStates"),
    DETAIL("Celeste", "Player", "UpdateHair"),
    DETAIL("Celeste", "Player", "UpdateSprite"),
    DETAIL("Celeste", "Player", "ClimbCheck"),
    DETAIL("Celeste", "Actor", "Update"),
    DETAIL("Monocle", "StateMachine", "Update"),
    DETAIL("Celeste", "PlayerHair", "Update"),
    DETAIL("Celeste", "PlayerSprite", "Update"),
    DETAIL("Celeste", "FloatySpaceBlock", "Update"),
    DETAIL("Celeste", "FloatySpaceBlock", "MoveToTarget"),
    DETAIL("Celeste", "Solid", "MoveVExact"),
    DETAIL("Celeste", "Solid", "MoveHExact"),
    DETAIL("Celeste", "Solid", "GetRiders"),
    DETAIL("Celeste", "Solid", "Update"),
    DETAIL("Celeste", "JumpThru", "MoveVExact"),
    DETAIL("Celeste", "Platform", "MoveToY"),
    DETAIL("Celeste", "Platform", "MoveToX"),
    DETAIL("Celeste", "Platform", "MoveStaticMovers"),
    DETAIL("Celeste", "Actor", "MoveVExact"),
    DETAIL("Celeste", "Actor", "MoveHExact"),
    DETAIL("Celeste", "Puffer", "Update"),
    DETAIL("Celeste", "Lightning", "Update"),
    DETAIL("Monocle", "VirtualButton", "Update"),
    DETAIL("Monocle", "VirtualJoystick", "Update"),
    DETAIL("Monocle", "VirtualIntegerAxis", "Update"),
    DETAIL("Celeste", "DreamBlock", "Render"),
    DETAIL("Celeste", "SolidTiles", "Render"),
    DETAIL("Celeste", "BackgroundTiles", "Render"),
    DETAIL("Celeste", "Decal", "Render"),
    DETAIL("Celeste", "Spikes", "Render"),
    DETAIL("Celeste", "FloatingDebris", "Render"),
    DETAIL("Celeste", "Player", "Render"),
    DETAIL("Celeste", "Player", "Update"),
    DETAIL("Celeste", "BadelineOldsite", "Render"),
    DETAIL("Celeste", "Parallax", "Render"),
    DETAIL("Celeste", "Starfield", "Render"),
    DETAIL("Celeste", "Snow", "Render"),
    DETAIL("Celeste", "WindSnowFG", "Render"),
    DETAIL("Celeste", "WindSnowFG", "Update"),
    DETAIL("Celeste", "CliffsideWindFlag", "Update"),
    DETAIL("Celeste", "CliffsideWindFlag", "Render"),
    DETAIL("Celeste", "StarsBG", "Render"),
    DETAIL("Celeste", "DreamStars", "Render"),
    DETAIL("Celeste", "StardustFG", "Render"),
    DETAIL("Celeste", "ForegroundDebris", "Render"),
    DETAIL("Celeste", "AnimatedTiles", "Render"),
    DETAIL("Celeste", "ReflectionTentacles", "Render"),
    DETAIL("Celeste", "ReflectionTentacles", "Update"),
    DETAIL("Celeste", "ReflectionTentacles", "UpdateVertices"),
    DETAIL("Celeste", "ReflectionTentacles", "MoveTentacles"),
    DETAIL("CelesteVita", "TentacleMesh", "Prepare"),
    DETAIL("CelesteVita", "TentacleMesh", "Request"),
    DETAIL("Celeste", "Border", "Render"),
    DETAIL("Celeste", "FinalBoss", "Update"),
    DETAIL("Celeste", "FinalBossStarfield", "Update"),
    DETAIL("Celeste", "FinalBossStarfield", "VitaUpdate"),
    DETAIL("Celeste", "FinalBossStarfield", "Render"),
    DETAIL("Celeste", "BlackholeBG", "Update"),
    DETAIL("Celeste", "BlackholeBG", "BeforeRender"),
    DETAIL("Celeste", "BlackholeBG", "Render"),
    DETAIL("Celeste", "CrystalStaticSpinner", "Update"),
    DETAIL("Celeste", "CrystalStaticSpinner", "CreateSprites"),
    DETAIL("Celeste", "CrystalStaticSpinner", "VitaCreateSprites"),
    DETAIL("CelesteVita", "CrystalFillers", "Outside"),
    DETAIL("CelesteVita", "CrystalFillers", "OutsideKnown"),
    DETAIL("Celeste", "CrystalStaticSpinner", "Destroy"),
    DETAIL("Celeste", "CrystalDebris", "Burst"),
    DETAIL("Celeste", "CrystalDebris", "Update"),
    DETAIL("Celeste", "CrystalDebris", "Render"),
    DETAIL("Celeste", "Player", "ReflectionFallUpdate"),
    DETAIL("Celeste", "Water", "Update"),
    DETAIL("Celeste", "Water", "Render"),
    DETAIL("Celeste", "Water", "RenderDisplacement"),
    DETAIL("Celeste", "Surface", "Update"),
    DETAIL("Celeste", "Surface", "VitaUpdate"),
    DETAIL("CelesteVita", "WaterMesh", "Request"),
    DETAIL("CelesteVita", "WaterMesh", "Prepare"),
    DETAIL("Celeste", "Surface", "Render"),
    DETAIL("Celeste", "WaterFall", "Update"),
    DETAIL("Celeste", "WaterFall", "Render"),
    DETAIL("Celeste", "WaterSurface", "Update"),
    DETAIL("Celeste", "WaterSurface", "Render"),
    /* Resort has both dense clutter and a separate dust mask pass. Keep these
     * in detailed mode: timing every hazard adds noticeable overhead. */
    DETAIL("Celeste", "ClutterBlock", "Update"),
    DETAIL("Celeste", "ClutterBlock", "WeightDown"),
    DETAIL("Celeste", "ClutterBlockBase", "Render"),
    DETAIL("Celeste", "ClutterSwitch", "Update"),
    DETAIL("Celeste", "DustStaticSpinner", "Update"),
    DETAIL("Celeste", "DustGraphic", "Update"),
    DETAIL("Celeste", "DustGraphic", "AddDustNodesIfInCamera"),
    DETAIL("Celeste", "DustGraphic", "Render"),
    DETAIL("Celeste", "DustEdges", "BeforeRender"),
    DETAIL("Celeste", "DustEdges", "Render"),
    DETAIL("Monocle", "ComponentList", "Render"),
    DETAIL("Monocle", "Image", "Render"),
    DETAIL("Celeste", "Lightning", "Update"),
    DETAIL("Celeste", "LightningRenderer", "Update"),
    DETAIL("Celeste", "LightningRenderer", "BeforeRender"),
    DETAIL("Celeste", "LightningRenderer", "Render"),
    DETAIL("Celeste", "FloatySpaceBlock", "Update"),
    DETAIL("Celeste", "FloatySpaceBlock", "MoveToTarget"),
    DETAIL("Celeste", "FloatingDebris", "Update"),
    DETAIL("Celeste", "Puffer", "Update"),
    /* Separate Seeker pursuit from its dash trail's offscreen rendering. */
    DETAIL("Celeste", "Seeker", "Update"),
    DETAIL("Celeste", "Seeker", "CanSeePlayer"),
    DETAIL("Celeste", "Seeker", "AttackBegin"),
    DETAIL("Celeste", "Seeker", "AttackUpdate"),
    DETAIL("Celeste", "Seeker", "CreateTrail"),
    DETAIL("Celeste", "SeekerEffectsController", "Update"),
    DETAIL("Celeste", "Pathfinder", "Find"),
    DETAIL("Celeste", "Pathfinder", "VitaFind"),
    DETAIL("Celeste", "Pathfinder", "VitaPathfinderGrid"),
    DETAIL("CelesteVita", "PathfinderNative", "Search"),
    DETAIL("Celeste", "TrailManager", "BeforeRender"),
    DETAIL("Celeste", "Distort", "Render"),
    DETAIL("Celeste", "Level", "LoadLevel"),
    DETAIL("Celeste", "PlayerDeadBody", "Update"),
    DETAIL("Celeste", "TempleEye", "Update"),
    DETAIL("Celeste", "TheoCrystal", "Update"),
    DETAIL("Celeste", "PlayerHair", "AfterUpdate"),
    DETAIL("Celeste", "SeekerBarrier", "Update"),
    DETAIL("Celeste", "SeekerBarrierRenderer", "Update"),
    DETAIL("Celeste", "StardustFG", "Update"),
    DETAIL("Celeste", "Starfield", "Update"),
    DETAIL("Celeste", "Glider", "Update"),
    DETAIL("Celeste", "Solid", "HasRider"),
    DETAIL("Celeste", "Solid", "GetRiders"),
    DETAIL("Celeste", "Solid", "MoveHExact"),
    DETAIL("Celeste", "Solid", "MoveVExact"),
    DETAIL("Celeste", "NorthernLights", "Render"),
    DETAIL("Monocle", "ParticleSystem", "Render"),
    DETAIL("Monocle", "TileGrid", "Render"),
    DETAIL("CelesteVita", "TileReplay", "Render"),
};
#define TIMER_COUNT (sizeof(timers) / sizeof(timers[0]))
/* Buffered per-frame attribution avoids log writes in the measured interval.
 * Each exported pair is elapsed microseconds and calls since the previous poll. */
static int frame_mode;
static int crystal_mode;
static uint64_t frame_us[TIMER_COUNT];
static uint32_t frame_calls[TIMER_COUNT];
static const char *frame_names[][2] = {
    { "Engine", "Update" }, { "Engine", "Draw" },
    { "Seeker", "Update" }, { "Seeker", "CanSeePlayer" },
    { "Seeker", "AttackUpdate" }, { "PathfinderNative", "Search" },
    { "Audio", "Update" }, { "Distort", "Render" },
    { "TrailManager", "BeforeRender" }, { "TempleEye", "Update" },
    { "Pathfinder", "VitaFind" }, { "Pathfinder", "VitaPathfinderGrid" }
};
#define FRAME_TIMERS (sizeof(frame_names) / sizeof(frame_names[0]))
static int frame_indices[FRAME_TIMERS];

static int frame_slot(const Timer *timer)
{
    unsigned i;
    for (i = 0; i < FRAME_TIMERS; i++)
        if (!strcmp(timer->klass, frame_names[i][0]) &&
            !strcmp(timer->method, frame_names[i][1]))
            return (int) i;
    return -1;
}

int vita_managed_prof_frame(uint32_t *values, int count)
{
    unsigned i;
    if (!values || count != FRAME_TIMERS * 2)
        return 0;
    memset(values, 0, count * sizeof(*values));
    if (!frame_mode)
        return 0;
    for (i = 0; i < FRAME_TIMERS; i++) {
        int timer = frame_indices[i];
        if (timer < 0) continue;
        values[i * 2] = (uint32_t) frame_us[timer];
        values[i * 2 + 1] = frame_calls[timer];
        frame_us[timer] = 0;
        frame_calls[timer] = 0;
    }
    return 1;
}

#define STACK_DEPTH 64
typedef struct {
    MonoMethod *method;
    int timer;
    uint64_t start, children;
} Frame;
static Frame stack[STACK_DEPTH];
static unsigned depth, overflow, mismatches;
static int enabled;
static int detail;
static SceUID main_thread;

/* Resolve names at JIT time. Repeating the string scan on every hazard update
 * charges the profiler's own work to EntityList, especially in large rooms. */
#define METHOD_CACHE_SIZE 512
typedef struct {
    MonoMethod *method;
    int timer;
} MethodTimer;
static MethodTimer method_cache[METHOD_CACHE_SIZE];
static SDL_SpinLock method_cache_lock;

static unsigned method_slot(MonoMethod *method)
{
    uintptr_t value = (uintptr_t) method;
    return (unsigned) ((value >> 3) ^ (value >> 12)) & (METHOD_CACHE_SIZE - 1);
}

static int cached_timer(MonoMethod *method)
{
    unsigned first = method_slot(method), slot = first;
    do {
        MonoMethod *key = __atomic_load_n(&method_cache[slot].method, __ATOMIC_ACQUIRE);
        if (key == method) return method_cache[slot].timer;
        if (key == NULL) return -1;
        slot = (slot + 1) & (METHOD_CACHE_SIZE - 1);
    } while (slot != first);
    return -1;
}

static int cache_timer(MonoMethod *method, int timer)
{
    unsigned first = method_slot(method), slot = first;
    int stored = 0;
    SDL_AtomicLock(&method_cache_lock);
    do {
        if (method_cache[slot].method == method) {
            stored = 1;
            break;
        }
        if (method_cache[slot].method == NULL) {
            method_cache[slot].timer = timer;
            __atomic_store_n(&method_cache[slot].method, method, __ATOMIC_RELEASE);
            stored = 1;
            break;
        }
        slot = (slot + 1) & (METHOD_CACHE_SIZE - 1);
    } while (slot != first);
    SDL_AtomicUnlock(&method_cache_lock);
    return stored;
}

static int timer_for(MonoMethod *method)
{
    MonoClass *klass = mono_method_get_class(method);
    const char *name = mono_method_get_name(method);
    const char *cn = mono_class_get_name(klass);
    const char *ns = mono_class_get_namespace(klass);
    unsigned i;
    /* Nested types such as Water.Surface may store their namespace only on
     * the enclosing type. Resolve it once when the method is compiled. */
    while (!*ns && (klass = mono_class_get_nesting_type(klass)) != NULL)
        ns = mono_class_get_namespace(klass);
    /* Narrow construction timing avoids instrumenting thousands of ordinary
     * hazard updates while the camera enters a new section. */
    if (crystal_mode && strcmp(cn, "Engine") &&
        (strcmp(cn, "CrystalStaticSpinner") ||
         (strcmp(name, "CreateSprites") && strcmp(name, "VitaCreateSprites"))))
        return -1;
    for (i = 0; i < TIMER_COUNT; i++)
        if ((!frame_mode || frame_slot(&timers[i]) >= 0) &&
            timers[i].detail <= detail && !strcmp(name, timers[i].method) && !strcmp(cn, timers[i].klass)
            && !strcmp(ns, timers[i].ns)) return (int) i;
    return -1;
}

static MonoProfilerCallInstrumentationFlags filter(MonoProfiler *prof, MonoMethod *method)
{
    int timer = timer_for(method);
    (void) prof;
    return timer < 0 || !cache_timer(method, timer) ? MONO_PROFILER_CALL_INSTRUMENTATION_NONE
        : MONO_PROFILER_CALL_INSTRUMENTATION_ENTER
        | MONO_PROFILER_CALL_INSTRUMENTATION_LEAVE
        | MONO_PROFILER_CALL_INSTRUMENTATION_TAIL_CALL
        | MONO_PROFILER_CALL_INSTRUMENTATION_EXCEPTION_LEAVE;
}

static void enter(MonoProfiler *prof, MonoMethod *method, MonoProfilerCallContext *ctx)
{
    int timer;
    (void) prof; (void) ctx;
    if (sceKernelGetThreadId() != main_thread) return;
    if (overflow || depth == STACK_DEPTH) { overflow++; return; }
    timer = cached_timer(method);
    if (timer < 0) return;
    stack[depth++] = (Frame) { method, timer, sceKernelGetProcessTimeWide(), 0 };
}

static void leave(MonoProfiler *prof, MonoMethod *method, MonoProfilerCallContext *ctx)
{
    Frame *frame;
    uint64_t elapsed;
    (void) prof; (void) ctx;
    if (sceKernelGetThreadId() != main_thread) return;
    if (overflow) { overflow--; return; }
    if (!depth || stack[depth - 1].method != method) {
        mismatches++; depth = 0; return;
    }
    frame = &stack[--depth];
    elapsed = sceKernelGetProcessTimeWide() - frame->start;
    timers[frame->timer].inclusive += elapsed;
    timers[frame->timer].exclusive += elapsed >= frame->children ? elapsed - frame->children : 0;
    timers[frame->timer].calls++;
    if (frame_mode) {
        frame_us[frame->timer] += elapsed;
        frame_calls[frame->timer]++;
    }
    if (elapsed > timers[frame->timer].longest)
        timers[frame->timer].longest = elapsed;
    if (depth) stack[depth - 1].children += elapsed;
}

static void exceptional_leave(MonoProfiler *prof, MonoMethod *method, MonoObject *exception)
{
    (void) exception;
    leave(prof, method, NULL);
}
static void tail_leave(MonoProfiler *prof, MonoMethod *method, MonoMethod *target)
{
    (void) target;
    leave(prof, method, NULL);
}

void vita_managed_prof_init(void)
{
    MonoProfilerHandle handle;
    char mode[16] = { 0 };
    SceUID fd = sceIoOpen("ux0:data/Celeste/managed-timing.txt", SCE_O_RDONLY, 0777);
    if (fd < 0) return;
    sceIoRead(fd, mode, sizeof(mode) - 1);
    sceIoClose(fd);
    frame_mode = !strncmp(mode, "frames", 6);
    crystal_mode = !strncmp(mode, "crystals", 8);
    detail = frame_mode || crystal_mode || !strncmp(mode, "detail", 6);
    if (frame_mode) {
        unsigned i;
        for (i = 0; i < FRAME_TIMERS; i++) frame_indices[i] = -1;
        for (i = 0; i < TIMER_COUNT; i++) {
            int slot = frame_slot(&timers[i]);
            if (slot >= 0) frame_indices[slot] = (int) i;
        }
    }
    main_thread = sceKernelGetThreadId();
    enabled = 1;
    handle = mono_profiler_create(NULL);
    mono_profiler_set_call_instrumentation_filter_callback(handle, filter);
    mono_profiler_set_method_enter_callback(handle, enter);
    mono_profiler_set_method_leave_callback(handle, leave);
    mono_profiler_set_method_exception_leave_callback(handle, exceptional_leave);
    mono_profiler_set_method_tail_call_callback(handle, tail_leave);
    monovita_logf("managed-timing: coarse call instrumentation enabled; elapsed times include waits");
    if (crystal_mode) monovita_logf("managed-timing: crystal construction timing enabled");
    if (detail && !crystal_mode) monovita_logf("managed-timing: entity/backdrop detail enabled");
}

/* Called on the game thread alongside the GXM profile window. Report all
 * matched timers, rather than dropping a parent's expensive children from a
 * top-N list. One bounded line per three timers limits memory-card log traffic. */
void vita_managed_prof_report(unsigned frames)
{
    unsigned i, count = 0;
    char line[640];
    size_t used = 0;
    if (!enabled || !frames || frame_mode) return;
    for (i = 0; i < TIMER_COUNT; i++) {
        Timer *t = &timers[i];
        if (!t->calls) continue;
        used += (size_t) snprintf(line + used, sizeof(line) - used,
            "%s%s.%s %uus inclusive %uus exclusive x%u/100f max=%uus",
            used ? " | " : "", t->klass, t->method,
            (unsigned) (t->inclusive / frames), (unsigned) (t->exclusive / frames),
            (unsigned) ((uint64_t) t->calls * 100 / frames),
            (unsigned) t->longest);
        t->inclusive = t->exclusive = t->longest = 0; t->calls = 0;
        if (++count % 3 == 0) {
            monovita_logf("managed-timing: %s", line); used = 0;
        }
    }
    if (used) monovita_logf("managed-timing: %s", line);
    if (mismatches) {
        monovita_logf("managed-timing: %u unbalanced exits; discard this window", mismatches);
        mismatches = 0;
    }
}
