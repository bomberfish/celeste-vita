/* Exercise the driver's actual state setters with a recording GXM context. */
#include "FNA3D.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

enum {
    SCE_GXM_DEPTH_FUNC_ALWAYS = 100,
    SCE_GXM_DEPTH_WRITE_DISABLED = 0,
    SCE_GXM_DEPTH_WRITE_ENABLED = 1,
    SCE_GXM_STENCIL_FUNC_ALWAYS = 100,
    SCE_GXM_STENCIL_OP_KEEP = 100,
    SCE_GXM_TWO_SIDED_DISABLED = 0,
    SCE_GXM_TWO_SIDED_ENABLED = 1,
    SCE_GXM_REGION_CLIP_OUTSIDE = 1
};

typedef struct {
    int depthFunc[2];
    int depthWrite[2];
    int stencilWrite[2];
    int twoSided;
    int calls;
    float viewport[6];
    unsigned int scissor[4];
} RecordedContext;

typedef struct {
    RecordedContext *context;
    FNA3D_DepthStencilState depthStencilState;
    int currentDepthIsScratch;
    int sceneActive;
    int stencilRef;
    FNA3D_Viewport viewport;
    FNA3D_Rect scissorRect;
    FNA3D_RasterizerState rasterizerState;
    float targetScaleX, targetScaleY;
    int currentWidth, currentHeight;
} GXM_Renderer;
typedef GXM_Renderer FNA3D_Renderer;

static int enabled = 1;
static int GXM_INTERNAL_DepthNone(void) { return enabled; }
static float probe = 1.0f;
static float GXM_INTERNAL_ViewportProbe(void) { return probe; }
static int XNAToGXM_DepthFunc(int value) { return value; }
static int XNAToGXM_StencilFunc(int value) { return value; }
static int XNAToGXM_StencilOp(int value) { return value; }
#define FNA3D_LogInfo(message) ((void) (message))

#define SETTER(name, member) \
    static void name(RecordedContext *ctx, int value) \
    { ctx->member = value; ctx->calls++; }
SETTER(sceGxmSetFrontDepthFunc, depthFunc[0])
SETTER(sceGxmSetBackDepthFunc, depthFunc[1])
SETTER(sceGxmSetFrontDepthWriteEnable, depthWrite[0])
SETTER(sceGxmSetBackDepthWriteEnable, depthWrite[1])
SETTER(sceGxmSetTwoSidedEnable, twoSided)

static void sceGxmSetFrontStencilRef(RecordedContext *ctx, unsigned int value)
{
    (void) value;
    ctx->calls++;
}
static void sceGxmSetBackStencilRef(RecordedContext *ctx, unsigned int value)
{
    sceGxmSetFrontStencilRef(ctx, value);
}

#define STENCIL_SETTER(name, side) \
    static void name(RecordedContext *ctx, int func, int fail, int depthFail, \
                     int pass, unsigned char mask, unsigned char writeMask) \
    { \
        (void) func; (void) fail; (void) depthFail; (void) pass; (void) mask; \
        ctx->stencilWrite[side] = writeMask; \
        ctx->calls++; \
    }
STENCIL_SETTER(sceGxmSetFrontStencilFunc, 0)
STENCIL_SETTER(sceGxmSetBackStencilFunc, 1)

static void sceGxmSetViewport(RecordedContext *ctx, float x, float sx, float y, float sy,
                              float depth, float depthScale)
{
    float values[] = {x, sx, y, sy, depth, depthScale};
    memcpy(ctx->viewport, values, sizeof(values));
    ctx->calls++;
}

static void sceGxmSetRegionClip(RecordedContext *ctx, int mode, unsigned int x0,
                              unsigned int y0, unsigned int x1, unsigned int y1)
{
    unsigned int values[] = {x0, y0, x1, y1};
    assert(mode == SCE_GXM_REGION_CLIP_OUTSIDE);
    memcpy(ctx->scissor, values, sizeof(values));
    ctx->calls++;
}

#include "depth-state-functions.inc"

int main(void)
{
    RecordedContext context = {0};
    GXM_Renderer renderer = {0};
    FNA3D_DepthStencilState state = {0};
    renderer.context = &context;
    renderer.sceneActive = 1;
    renderer.currentDepthIsScratch = 1;
    state.depthBufferEnable = 1;
    state.depthBufferWriteEnable = 1;
    state.depthBufferFunction = FNA3D_COMPAREFUNCTION_LESSEQUAL;
    state.stencilEnable = 1;
    state.twoSidedStencilMode = 1;
    state.stencilWriteMask = 0xff;

    GXM_UNLOCKED_SetDepthStencilState(&renderer, &state);
    assert(context.depthFunc[0] == SCE_GXM_DEPTH_FUNC_ALWAYS);
    assert(context.depthWrite[0] == 0);
    assert(context.stencilWrite[0] == 0);
    assert(context.twoSided == 0);
    assert(memcmp(&renderer.depthStencilState, &state, sizeof(state)) == 0);

    /* A real depth target must recover the requested front/back state. */
    renderer.currentDepthIsScratch = 0;
    state.referenceStencil++;
    GXM_UNLOCKED_SetDepthStencilState(&renderer, &state);
    assert(context.depthFunc[0] == FNA3D_COMPAREFUNCTION_LESSEQUAL);
    assert(context.depthFunc[1] == FNA3D_COMPAREFUNCTION_LESSEQUAL);
    assert(context.depthWrite[0] == 1 && context.depthWrite[1] == 1);
    assert(context.stencilWrite[0] == 0xff && context.stencilWrite[1] == 0xff);
    assert(context.twoSided == 1);

    renderer.currentDepthIsScratch = 1;
    state.referenceStencil++;
    GXM_UNLOCKED_SetDepthStencilState(&renderer, &state);
    assert(context.depthWrite[0] == 0);
    assert(context.stencilWrite[0] == 0 && context.twoSided == 0);

    /* The comparison arm reproduces the original erroneous writes. */
    enabled = 0;
    state.referenceStencil++;
    GXM_UNLOCKED_SetDepthStencilState(&renderer, &state);
    assert(context.depthWrite[0] == 1 && context.stencilWrite[0] == 0xff);

    /* Setters outside a scene only record intent. */
    renderer.sceneActive = 0;
    int calls = context.calls;
    state.referenceStencil++;
    GXM_UNLOCKED_SetDepthStencilState(&renderer, &state);
    assert(context.calls == calls);
    assert(renderer.stencilRef == state.referenceStencil);
    renderer.sceneActive = 1;
    renderer.targetScaleX = renderer.targetScaleY = 0.5f;
    renderer.currentWidth = 960;
    renderer.currentHeight = 544;
    renderer.rasterizerState.scissorTestEnable = 1;
    FNA3D_Viewport viewport = {20, 40, 1600, 1000, 0.0f, 1.0f};
    FNA3D_Rect scissor = {20, 40, 1600, 1000};
    GXM_UNLOCKED_SetViewport(&renderer, &viewport);
    GXM_UNLOCKED_SetScissorRect(&renderer, &scissor);
    assert(context.viewport[0] == 410.0f && context.viewport[1] == 400.0f);
    assert(context.viewport[2] == 270.0f && context.viewport[3] == -250.0f);
    assert(context.scissor[0] == 10 && context.scissor[1] == 20);
    assert(context.scissor[2] == 809 && context.scissor[3] == 519);
    calls = context.calls;
    GXM_UNLOCKED_SetViewport(&renderer, &viewport);
    assert(context.calls == calls);

    probe = 0.5f;
    viewport.x = 40;
    GXM_UNLOCKED_SetViewport(&renderer, &viewport);
    assert(context.viewport[0] == 210.0f && context.viewport[1] == 200.0f);
    puts("Depth transitions, comparison control, scaled viewport/scissor and probe passed");
    return 0;
}
