/* Run the actual target setters against surfaces that record deferred clears. */
#include "FNA3D.h"
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define GXM_DISPLAY_WIDTH 960
#define GXM_DISPLAY_HEIGHT 544

typedef struct {
    int color, depth, stencil, value;
} GXM_PendingClear;

typedef struct {
    void *renderTarget;
    int colorSurface, depthSurface;
    int width, height, physWidth, physHeight;
    GXM_PendingClear pendingClear;
    int pixel, cleared;
} GXM_Texture;

typedef struct {
    int isDepth, surface;
} GXM_Renderbuffer;

typedef struct {
    GXM_Texture *currentColorAttachment;
    GXM_Renderbuffer *currentDepthBuffer, *lastDepthRenderbuffer;
    void *backbufferTarget, *currentTarget, *currentFragmentSync;
    int *currentColorSurface, *currentDepthSurface;
    GXM_Renderbuffer backbufferDepth;
    int disabledDepthSurface;
    struct { int surface; void *sync; } displayBuffers[3];
    int backBufferIndex, blendStateDirty, currentDepthEnabled, currentDepthIsScratch;
    int currentHeight, currentWidth, frameIndex, lastDepthFrame, profRedundantBinds;
    int renderTargetBound, sceneActive, warnedDepthShare;
    float targetScaleX, targetScaleY;
    GXM_PendingClear backbufferPendingClear;
    int backbufferPixel, backbufferClears, begins, ends;
} GXM_Renderer;
typedef GXM_Renderer FNA3D_Renderer;

static int enabled;
static int GXM_INTERNAL_ResolveOrder(void) { return enabled; }
static int GXM_INTERNAL_Tracing(GXM_Renderer *renderer) { (void) renderer; return 0; }
static int GXM_INTERNAL_MergePasses(void) { return 0; }
static void FNA3D_LogInfo(const char *format, ...) { (void) format; }
static void FNA3D_LogWarn(const char *format, ...) { (void) format; }
static void FNA3D_LogError(const char *format, ...) { (void) format; }
static int GXM_INTERNAL_EnsureRenderbufferDepth(GXM_Renderer *renderer, GXM_Renderbuffer *depth)
{ (void) renderer; (void) depth; return 1; }
static int GXM_INTERNAL_EnsureTargetDepth(GXM_Renderer *renderer, GXM_Texture *target)
{ (void) renderer; (void) target; return 1; }

static GXM_PendingClear *GXM_INTERNAL_PendingClear(GXM_Renderer *renderer)
{
    return renderer->currentColorAttachment
        ? &renderer->currentColorAttachment->pendingClear : &renderer->backbufferPendingClear;
}

static void GXM_INTERNAL_BeginScene(GXM_Renderer *renderer)
{
    GXM_PendingClear *pending = GXM_INTERNAL_PendingClear(renderer);
    assert(!renderer->sceneActive);
    renderer->sceneActive = 1;
    renderer->begins++;
    if (renderer->currentColorAttachment) {
        GXM_Texture *target = renderer->currentColorAttachment;
        if (pending->color) target->pixel = pending->value;
        target->cleared |= pending->color | (pending->depth << 1) | (pending->stencil << 2);
    } else if (pending->color) {
        renderer->backbufferPixel = pending->value;
        renderer->backbufferClears++;
    }
    memset(pending, 0, sizeof(*pending));
}

static void GXM_INTERNAL_EndScene(GXM_Renderer *renderer)
{
    if (renderer->sceneActive) {
        renderer->sceneActive = 0;
        renderer->ends++;
    }
}

#include "resolve-order-functions.inc"

static GXM_Texture texture(void)
{
    GXM_Texture result = {0};
    result.renderTarget = (void *) 1;
    result.width = result.physWidth = 320;
    result.height = result.physHeight = 180;
    result.pixel = -1;
    return result;
}

static FNA3D_RenderTargetBinding binding(GXM_Texture *texture)
{
    FNA3D_RenderTargetBinding result = {0};
    result.texture = (FNA3D_Texture *) texture;
    result.levelCount = 1;
    return result;
}

static void bind(GXM_Renderer *renderer, FNA3D_RenderTargetBinding *target)
{
    GXM_UNLOCKED_SetRenderTargets(renderer, target, target ? 1 : 0,
                                  NULL, FNA3D_DEPTHFORMAT_NONE, 1);
}

static void clear_only_textures(void)
{
    for (int mask = 1; mask < 8; mask++) {
        GXM_Renderer renderer = {0};
        GXM_Texture a = texture(), b = texture();
        FNA3D_RenderTargetBinding ba = binding(&a), bb = binding(&b);
        bind(&renderer, &ba);
        a.pendingClear = (GXM_PendingClear) {mask & 1, (mask >> 1) & 1, (mask >> 2) & 1, 42};
        bind(&renderer, &bb);
        GXM_UNLOCKED_ResolveTarget(&renderer, &ba); // FNA resolves A after binding B.
        assert(renderer.currentColorAttachment == &b && !renderer.sceneActive);
        assert(b.cleared == 0 && b.pixel == -1);
        assert(a.cleared == (enabled ? mask : 0));
        assert(a.pixel == (enabled && (mask & 1) ? 42 : -1));
    }
}

static void backbuffer_clear(void)
{
    GXM_Renderer renderer = {0};
    GXM_Texture a = texture();
    FNA3D_RenderTargetBinding ba = binding(&a);
    renderer.backbufferPendingClear = (GXM_PendingClear) {1, 1, 1, 10};
    bind(&renderer, &ba);
    GXM_INTERNAL_BeginScene(&renderer);
    bind(&renderer, NULL);
    GXM_UNLOCKED_ResolveTarget(&renderer, &ba);
    assert(renderer.backbufferClears == (enabled ? 0 : 1));
    renderer.backbufferPendingClear = (GXM_PendingClear) {1, 1, 1, 20};
    GXM_INTERNAL_BeginScene(&renderer);
    GXM_INTERNAL_EndScene(&renderer);
    assert(renderer.backbufferPixel == 20);
    assert(renderer.backbufferClears == (enabled ? 1 : 2));
}

static void resolve_identity(void)
{
    GXM_Renderer renderer = {0};
    GXM_Texture a = texture(), b = texture();
    FNA3D_RenderTargetBinding ba = binding(&a), bb = binding(&b);
    bind(&renderer, &bb);
    b.pendingClear = (GXM_PendingClear) {1, 0, 0, 77};
    GXM_UNLOCKED_ResolveTarget(&renderer, &ba);
    assert(b.pixel == -1 && b.pendingClear.color);
    GXM_UNLOCKED_ResolveTarget(&renderer, &bb);
    assert(b.pixel == 77 && !renderer.sceneActive);
    GXM_INTERNAL_BeginScene(&renderer);
    int ends = renderer.ends;
    GXM_UNLOCKED_ResolveTarget(&renderer, &ba);
    GXM_UNLOCKED_ResolveTarget(&renderer, NULL);
    assert(renderer.sceneActive && renderer.ends == ends);
    GXM_UNLOCKED_ResolveTarget(&renderer, &bb);
    assert(!renderer.sceneActive && renderer.ends == ends + 1);
}

int main(void)
{
    for (enabled = 0; enabled <= 1; enabled++) {
        clear_only_textures();
        backbuffer_clear();
    }
    enabled = 1;
    resolve_identity();
    puts("Resolve identity, deferred colour/depth/stencil clears and original extra-pass regression passed.");
    return 0;
}
