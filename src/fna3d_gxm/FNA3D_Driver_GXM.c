/* FNA3D GXM driver — PS Vita backend for FNA3D.
 *
 * Written for celeste-vita against FNA3D 21.03 (the build Celeste's shipped
 * FNA.dll 21.03.05 pairs with).
 *
 * Notes on how GXM differs from the APIs FNA3D's other drivers target, since
 * these shape most of the code below:
 *
 *  - All drawing happens inside a scene (sceGxmBeginScene/EndScene). FNA3D's
 *    model is immediate, so scenes are opened lazily on the first draw or clear
 *    and closed when the render target changes or the frame is presented.
 *  - Blend state is baked into the fragment program, not set on the context.
 *    Every (fragment shader, blend state, output format) combination is a
 *    distinct SceGxmFragmentProgram, so they are cached.
 *  - The vertex attribute layout is likewise baked into the vertex program,
 *    so (vertex shader, vertex declaration) pairs are cached too.
 *  - Sampler state lives on the texture object rather than a sampler object.
 *  - There is no clear command: colour clears are a full-screen quad, and
 *    depth/stencil clears ride on the scene's background value when possible.
 *  - The GPU only reads memory that has been through sceGxmMapMemory, which is
 *    what gxm_mem.c exists for.
 */

#include "FNA3D_Driver.h"
#include "mojoshader_gxm.h"
#include <psp2/io/fcntl.h>
#include <stddef.h>
#include "gxm_swizzle.h"
extern uint64_t GXM_SwizzleFastBytes, GXM_SwizzleSlowBytes;
#include "gxm_mem.h"
#include "gxm_suballoc.h"

/* Live sampled-texture residency, so it can be compared against what the content
 * actually weighs. The staged startup set is 78.8 MiB; if this reads far above
 * that, textures are either being loaded beyond that set or not released, and
 * those are different problems. Counted here rather than inferred from pool
 * totals, which also hold render targets, atlases, buffers and rounding. */
static int    g_liveTextures;
static size_t g_liveTextureBytes;
static size_t g_bufferBytes, g_dynamicBufferBytes;
static int g_bufferSlots;

/* Where texture work actually spends its time.
 *
 * The driver's own per-frame accounting showed windows of 750 ms to 4.9 s inside
 * this driver with `finish 0us x0` -- pure CPU, not waiting on the GPU -- during
 * level construction, plus 80 ms spikes mid-play. The obvious candidate was the
 * linear-to-tiled swizzle, so that was optimised 10x and the windows did not
 * meaningfully move, which means the cost is elsewhere. These four counters name
 * the candidates instead of guessing at them again: the zero-fill every sampled
 * texture gets, the suballocator, sceGxmTextureInit, and the swizzle itself. */
static uint64_t g_texZeroUs, g_texCreateUs, g_texSwizzleUs;
static uint32_t g_texZeroCount, g_texCreateCount;
static size_t   g_texZeroBytes;

void GXM_TextureResidency(int *out_count, size_t *out_bytes)
{
	if (out_count) *out_count = g_liveTextures;
	if (out_bytes) *out_bytes = g_liveTextureBytes;
}

void GXM_BufferResidency(int *slots, size_t *bytes, size_t *dynamicBytes)
{
	if (slots) *slots = g_bufferSlots;
	if (bytes) *bytes = g_bufferBytes;
	if (dynamicBytes) *dynamicBytes = g_dynamicBufferBytes;
}

#include <psp2/gxm.h>
#include <psp2/display.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/processmgr.h>

#include <SDL.h>

#include <string.h>

/* gxm-thread.txt: FNA routes FNA3D's log functions to managed callbacks. The
 * GXM worker thread is not a Mono thread and must never call into managed code
 * (it hung the game on its first log line), so on that thread the driver's log
 * lines go straight to the port's native log instead. */
#include <stdarg.h>
#include <psp2/kernel/threadmgr.h>
extern void monovita_logf(const char *fmt, ...) __attribute__((weak));
static volatile SceUID g_gxmWorkerThread = -1;
/* Game-thread hooks the worker defers to GXMQ_SwapBuffers (they reach Mono). */
static volatile uint8_t g_gxmPendingLevelStarted;
static volatile unsigned int g_gxmPendingProfFrames;
static int GXM_INTERNAL_OnWorker(void)
{
	return g_gxmWorkerThread >= 0 && sceKernelGetThreadId() == g_gxmWorkerThread;
}

#define GXM_LOG_FORWARD(native, level) \
	do { \
		char line_[512]; \
		va_list ap_; \
		va_start(ap_, fmt); \
		vsnprintf(line_, sizeof(line_), fmt, ap_); \
		va_end(ap_); \
		if (g_gxmWorkerThread >= 0 && sceKernelGetThreadId() == g_gxmWorkerThread) \
		{ \
			if (monovita_logf != NULL) \
				monovita_logf("game: %s%s", level, line_); \
		} \
		else \
			native("%s", line_); \
	} while (0)
static void GXM_LogInfo(const char *fmt, ...) { GXM_LOG_FORWARD(FNA3D_LogInfo, ""); }
static void GXM_LogWarn(const char *fmt, ...) { GXM_LOG_FORWARD(FNA3D_LogWarn, "WARN: "); }

/* FNA turns FNA3D_LogError into a managed exception thrown from inside the
 * call. Raised while this driver holds its lock, that exception unwound past
 * GXM_UNLOCK and leaked the lock: when a texture allocation failed on Celeste's
 * end-of-chapter loader thread, the loader caught the exception and carried on,
 * and the game thread's next driver call waited for the lock forever -- a
 * frozen chapter end. So an error raised under the lock is held until the
 * outermost GXM_UNLOCK has released everything, and raised there. */
static int g_gxmLockDepth;
static SDL_threadID g_gxmLockOwner;
static char g_gxmPendingError[512];
static int g_gxmPendingSet;

static void GXM_LogError(const char *fmt, ...)
{
	char line[512];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (g_gxmWorkerThread >= 0 && sceKernelGetThreadId() == g_gxmWorkerThread)
	{
		if (monovita_logf != NULL)
			monovita_logf("game: ERROR: %s", line);
		return;
	}
	if (g_gxmLockDepth > 0 && SDL_ThreadID() == g_gxmLockOwner)
	{
		if (!g_gxmPendingSet)
		{
			SDL_strlcpy(g_gxmPendingError, line, sizeof(g_gxmPendingError));
			g_gxmPendingSet = 1;
		}
		return;
	}
	FNA3D_LogError("%s", line);
}
#undef GXM_LOG_FORWARD
#define FNA3D_LogInfo GXM_LogInfo
#define FNA3D_LogWarn GXM_LogWarn
#define FNA3D_LogError GXM_LogError

/* Reload may run on a loader thread. A thread-local scope prevents one target's
 * quality hint from affecting an unrelated allocation on another thread. */
static SDL_TLSID g_targetRoleKey;
static SDL_SpinLock g_targetRoleLock;

static int GXM_INTERNAL_TargetRole(void)
{
	SDL_TLSID key;
	SDL_AtomicLock(&g_targetRoleLock);
	key = g_targetRoleKey;
	SDL_AtomicUnlock(&g_targetRoleLock);
	if (key == 0)
	{
		return 0; /* Compatibility fallback before named scopes are installed. */
	}
	int role = (int) (intptr_t) SDL_TLSGet(key);
	return role ? role : 1; /* Unscoped targets must not advance the old counter. */
}

int GXM_SetTargetRole(int role)
{
	int previous;
	SDL_AtomicLock(&g_targetRoleLock);
	if (g_targetRoleKey == 0)
	{
		g_targetRoleKey = SDL_TLSCreate();
	}
	SDL_AtomicUnlock(&g_targetRoleLock);
	if (g_targetRoleKey == 0)
	{
		FNA3D_LogError("GXM: rt-names failed to create target scope");
		return 0;
	}
	previous = (int) (intptr_t) SDL_TLSGet(g_targetRoleKey);
	if (SDL_TLSSet(g_targetRoleKey, (void*) (intptr_t) role, NULL) < 0)
	{
		FNA3D_LogError("GXM: rt-names failed to set target scope");
	}
	return previous;
}

/* Half-size storage for one thread's textures (GXM_SetTextureHalfScale).
 *
 * Celeste's end-of-chapter screens load a whole directory of full-HD layered
 * art at once (the Summit's is 31 images) on their loader thread, on top of
 * everything a level has resident. Stored as block-compressed swizzled textures
 * these are padded to power-of-two extents -- ~2.3x their size -- and the
 * Summit's set did not fit: the allocation failed, the exception killed the
 * loader thread, and LevelExit waited for it forever (a frozen chapter end).
 * The art is displayed on a 960x544 screen, i.e. at about half scale anyway, so
 * textures created while this hint is set are stored at half size as linear
 * RGBA, each 2x2 block averaged at upload; the game still sees their full
 * logical size and samples them with normalised coordinates. About a quarter
 * of the memory. Per thread, so only the caller's own loads are affected. */
static SDL_TLSID g_halfScaleKey;
static SDL_SpinLock g_halfScaleLock;
static int g_halfScaleTextures;

int GXM_SetTextureHalfScale(int on)
{
	int previous;
	SDL_AtomicLock(&g_halfScaleLock);
	if (g_halfScaleKey == 0)
		g_halfScaleKey = SDL_TLSCreate();
	SDL_AtomicUnlock(&g_halfScaleLock);
	if (g_halfScaleKey == 0)
		return 0;
	previous = (int) (intptr_t) SDL_TLSGet(g_halfScaleKey);
	SDL_TLSSet(g_halfScaleKey, (void*) (intptr_t) (on != 0), NULL);
	return previous;
}

static int GXM_INTERNAL_HalfScaleWanted(void)
{
	SDL_TLSID key;
	SDL_AtomicLock(&g_halfScaleLock);
	key = g_halfScaleKey;
	SDL_AtomicUnlock(&g_halfScaleLock);
	return key != 0 && SDL_TLSGet(key) != NULL;
}

/* vitasdk documents this value in the SceGxmRenderTargetParams comments but
 * never defines it: passing it asks sceGxm to allocate the render target's
 * driver memory itself instead of taking a caller-provided memblock. */
#ifndef SCE_UID_INVALID_UID
#define SCE_UID_INVALID_UID ((SceUID) -1)
#endif

/* ------------------------------------------------------------------ limits */

#define GXM_MAX_TEXUNITS         16    /* GXM fragment/vertex texture slots */
#define GXM_DISPLAY_WIDTH        960
#define GXM_DISPLAY_HEIGHT       544
#define GXM_DISPLAY_STRIDE       960   /* already 64-pixel aligned */
#define GXM_DISPLAY_BUFFER_COUNT 3     /* triple buffered */
#define GXM_DISPLAY_MAX_PENDING  2

/* GXM sizes per-scene internal structures from scenesPerFrame, and exceeding it
 * corrupts GPU state -- which hangs the entire console, not just the app, and
 * needs a physical power cycle to recover. 1 is therefore badly wrong for any
 * renderer that switches render targets: FNA reaches SetRenderTargets several
 * times per frame (Celeste has gameplay, lighting, bloom and mirror passes), and
 * each switch closes one scene and opens another. 8 is the documented maximum. */
#define GXM_SCENES_PER_FRAME     8

#define GXM_MAX_VERTEX_STREAMS   4
#define GXM_MAX_VERTEX_ATTRIBS   16
#define GXM_MAX_TEXTURE_SLOTS    16
#define GXM_MAX_VERTEX_TEXTURES  4

/* Ring buffer sizes for the GXM context.
 *
 * HALVED from Sony's sample values (2/8/4 MiB), which is what these were: sample
 * defaults, never measured against this game. They come out of the uncached main-RAM
 * pool, which is the partition the port runs out of -- 14 MiB of rings against a
 * managed heap that fails to allocate 80 KiB during the Overworld transition. 7 MiB
 * back is meaningful there.
 *
 * Why this is a safe direction rather than a gamble: when a ring is short, sceGxm
 * blocks until the display queue frees space. The failure mode is a stall, which
 * shows up as frame time and is recoverable, not corruption. That is a much better
 * risk than an allocation refusal, which ends the process.
 *
 * Celeste is 2D at 960x544 and the port's own scene logging shows a handful of draws
 * per scene, so a frame's vertex and uniform traffic is nowhere near 8 MiB. If GXM
 * ever does start stalling on ring space, these are the numbers to raise -- and the
 * symptom will be frame time, not a crash, so it will be visible rather than
 * mysterious. */
#define GXM_VDM_RING_SIZE      (1 * 1024 * 1024)
#define GXM_VERTEX_RING_SIZE   (4 * 1024 * 1024)
#define GXM_FRAGMENT_RING_SIZE (2 * 1024 * 1024)
#define GXM_FRAGMENT_USSE_SIZE (64 * 1024)

#define GXM_PATCHER_BUFFER_SIZE   (2 * 1024 * 1024)
#define GXM_PATCHER_VERTEX_USSE   (256 * 1024)
#define GXM_PATCHER_FRAGMENT_USSE (256 * 1024)

/* ------------------------------------------------------------------- types */

/* A clear that has been requested but not yet performed.
 *
 * Clear must NOT open a scene of its own. GXM gives each colour surface one
 * fragment sync object, and that object is a single fence: if two scenes in the
 * same frame render to the same display buffer, the display queue's flip waits
 * on the first scene's signal rather than the last, and once the buffers wrap
 * around the next frame starts writing a surface the previous frame is still
 * reading. On hardware that faults the GPU and takes the console down. Every
 * working GXM application opens exactly one scene per display buffer per frame.
 *
 * So a clear is recorded against its target and applied when that target's
 * scene next opens: depth and stencil through the scene's background values
 * (free), colour as a full-screen quad drawn first. Deferring also removes a
 * whole wasted tile pass per clear, which matters on a tile-based GPU. */
typedef struct GXM_PendingClear
{
	uint8_t color;
	uint8_t depth;
	uint8_t stencil;
	FNA3D_Vec4 colorValue;
	float depthValue;
	uint8_t stencilValue;
} GXM_PendingClear;

typedef struct GXM_Texture
{
	SceGxmTexture texture;
	/* Texture pixels come from the suballocator, not a memblock of their own:
	 * a CDRAM memblock rounds up to 256 KiB, and Celeste's startup set is 868
	 * textures whose 78.8 MiB of pixels became 281.8 MiB of allocations. See
	 * gxm_suballoc.h. */
	GXM_SubHandle mem;
	void *data;
	size_t dataSize;

	int32_t width, height, levelCount;
	FNA3D_SurfaceFormat format;
	uint8_t isRenderTarget;
	uint8_t isCube;

	/* GXM keeps sampler state on the texture, so remember what was applied to
	 * avoid rewriting the control words on every draw. */
	FNA3D_SamplerState appliedSampler;
	uint8_t samplerApplied;

	/* The frame this texture was last bound for drawing in, or 0 if it never
	 * has been. An upload only has to wait for the GPU when the texture could
	 * still be in flight; see GXM_INTERNAL_SyncBeforeTextureWrite. */
	uint32_t lastUseFrame;

	/* Bytes per row as allocated. Equal to the format's natural pitch for a
	 * sampled texture, but a render target's rows are padded out to whole tiles
	 * -- see GXM_INTERNAL_CreateTexture. Zero for compressed textures, which
	 * are not stored in rows at all. */
	uint32_t rowPitch;

	/* Which GameplayBuffer this is, or "?" -- set once at creation. */
	const char *effectName;

	/* Scenes opened on this target during frameIndex == sceneFrame. Compared
	 * against GXM_SCENES_PER_FRAME so an overrun is reported instead of
	 * silently wedging the GPU. */
	uint32_t sceneFrame;
	uint16_t sceneCount;

	/* Render target plumbing, only valid when isRenderTarget. */
	SceGxmRenderTarget *renderTarget;
	SceGxmColorSurface colorSurface;
	/* GXM serialises access to a colour surface through the fragment sync
	 * object handed to sceGxmBeginScene. Passing NULL means no serialisation at
	 * all: the GPU is free to begin writing this target for frame N+1 while the
	 * pass that samples frame N's result is still reading it. That
	 * write-after-read hazard faults the GPU, and it cannot happen on the very
	 * first frame because there is no earlier read -- which is exactly the
	 * "frame 0 fine, later frames dead" signature this produced. */
	SceGxmSyncObject *syncObject;

	/* Carried across target switches: a clear requested here stays pending
	 * until this target is rendered to, so switching away and back does not
	 * cost an extra scene. */
	GXM_PendingClear pendingClear;

	/* Depth surface used when FNA binds this target without one of its own.
	 *
	 * A disabled depth surface (sceGxmDepthStencilSurfaceInitDisabled) seems
	 * like the right answer for "this pass does not use depth", and GXM accepts
	 * it, and Vita3K runs it happily -- but on hardware it faults the GPU a few
	 * frames in. vitaGL, which has shipped render-to-texture for years, never
	 * creates a disabled surface anywhere: every FBO gets a real, tile-aligned
	 * depth buffer. So do we. */
	SceGxmDepthStencilSurface depthSurface;
	/* What was actually allocated, which is the logical width and height unless
	 * this is a downscaled hires target -- see GXM_INTERNAL_HiresHalf. */
	int32_t physWidth, physHeight;
	/* Non-zero: stored at half size as RGBA (see GXM_SetTextureHalfScale); the
	 * value is the format the game uploads in, plus one. */
	uint8_t halfFrom;

	/* GXM's own per-target structures, when this driver supplies them rather than
	 * letting sceGxm allocate from its internal pool. SCE_UID_INVALID_UID when
	 * sceGxm was left to do it. */
	SceUID rtDriverBlock;

	/* What this target was created with, which is what it may not exceed. Lower
	 * than the maximum for large targets -- see GXM_INTERNAL_ScenesForTarget. */
	uint8_t scenesPerFrame;

	/* Which generation of the renderer's shared scratch planes this descriptor
	 * was built against; 0 means "not built yet". The memory belongs to the
	 * renderer, not to the texture -- see GXM_INTERNAL_EnsureScratchDepth. */
	uint32_t depthGen;
} GXM_Texture;

/* SetDataOptions.Discard means "I am done with the old contents, do not stall".
 * GXM has no buffer renaming, so the driver does it: each buffer owns a set of
 * independently allocated copies ("slots"), and a discard moves to a slot the
 * GPU has provably finished with.
 *
 * A fixed rotation is not enough. FNA's DrawUserPrimitives path discards on
 * every call, and Celeste's MountainModel.BeforeRender issues seven of them
 * inside a single render-target pass, so a 3-deep rotation would have the
 * later draws overwrite vertices the earlier ones in the same scene still
 * reference. Slots are therefore added on demand and reused only once
 * GXM_DISPLAY_MAX_PENDING frames have been presented past the frame that last
 * used them -- which the display queue's pending-count limit guarantees. */
typedef struct GXM_Buffer
{
	int32_t size;              /* size the caller asked for, per slot */

	void **slotData;
	/* Suballocation handles, not bare memblock uids: a static buffer used to cost
	 * a full 256 KiB CDRAM block per renamed slot. */
	GXM_SubHandle *slotMem;
	uint32_t *slotFrame;       /* frameIndex when this slot was last written/bound */
	int32_t slotCount;
	int32_t slotCapacity;
	int32_t slotIndex;         /* the live slot */

	uint8_t dynamic;
} GXM_Buffer;

typedef struct GXM_Renderbuffer
{
	uint8_t isDepth;

	/* colour renderbuffer (MSAA resolve source; unused without MSAA) */
	FNA3D_SurfaceFormat colorFormat;

	/* depth/stencil */
	SceGxmDepthStencilSurface surface;
	void *depthData;
	SceUID depthUid;
	void *stencilData;
	SceUID stencilUid;
	FNA3D_DepthFormat depthFormat;
	/* Which generation of the renderer's shared planes this surface was built
	 * against, and the stride it needs; 0 means "not built yet". A real-depth
	 * renderbuffer borrows the shared planes rather than owning memory -- see
	 * GXM_UNLOCKED_GenDepthStencilRenderbuffer. */
	uint32_t depthGen;
	uint32_t alignedWidth;
	size_t samples;

	int32_t width, height, multiSampleCount;
} GXM_Renderbuffer;

typedef struct GXM_Effect
{
	MOJOSHADER_effect *effect;
} GXM_Effect;

/* Cache entries. Linear search is fine: Celeste ends up with a few dozen of
 * each, and the lookup happens once per state change rather than per draw. */
typedef struct GXM_VertexProgramEntry
{
	SceGxmShaderPatcherId shaderId;
	uint32_t layoutHash;
	SceGxmVertexProgram *program;
	struct GXM_VertexProgramEntry *next;
} GXM_VertexProgramEntry;

typedef struct GXM_FragmentProgramEntry
{
	SceGxmShaderPatcherId shaderId;
	SceGxmShaderPatcherId vertexShaderId;
	uint32_t blendHash;
	SceGxmColorFormat outputFormat;
	SceGxmFragmentProgram *program;
	struct GXM_FragmentProgramEntry *next;
} GXM_FragmentProgramEntry;

typedef struct GXM_DisplayBuffer
{
	void *address;
	SceUID memUid;
	SceGxmColorSurface surface;
	SceGxmSyncObject *sync;
} GXM_DisplayBuffer;

typedef struct GXM_Renderer
{
	SceGxmContext *context;
	SceGxmShaderPatcher *patcher;
	MOJOSHADER_gxmContext *shaderContext;

	/* context memory */
	void *vdmRing, *vertexRing, *fragmentRing, *fragmentUsseRing;
	SceUID vdmRingUid, vertexRingUid, fragmentRingUid, fragmentUsseRingUid;
	unsigned int fragmentUsseOffset;
	void *contextHostMem;

	/* patcher memory */
	void *patcherBuffer, *patcherVertexUsse, *patcherFragmentUsse;
	SceUID patcherBufferUid, patcherVertexUsseUid, patcherFragmentUsseUid;

	/* backbuffer */
	GXM_DisplayBuffer displayBuffers[GXM_DISPLAY_BUFFER_COUNT];
	uint32_t backBufferIndex, frontBufferIndex;
	SceGxmRenderTarget *backbufferTarget;
	GXM_Renderbuffer backbufferDepth;
	/* Bound when a render target has no depth buffer, which is most of
	 * Celeste's passes. GXM still wants a valid surface pointer. */
	SceGxmDepthStencilSurface disabledDepthSurface;

	/* ONE depth/stencil plane shared by every render target that asked for
	 * none. Sized to the largest such target seen so far; every target smaller
	 * than that costs nothing. See GXM_INTERNAL_EnsureScratchDepth for why this
	 * is safe, which is the whole argument for the optimisation. */
	void *scratchDepthData;
	SceUID scratchDepthUid;
	void *scratchStencilData;
	SceUID scratchStencilUid;
	size_t scratchSamples;      /* capacity, in samples (not bytes) */
	uint32_t scratchGen;        /* bumped whenever the planes move */
	uint8_t warnedScratchDepthWrite;
	FNA3D_SurfaceFormat backbufferFormat;
	FNA3D_DepthFormat backbufferDepthFormat;
	uint8_t vsync;

	/* One sync object standing for "all off-screen rendering submitted so far".
	 *
	 * MEASURED REASON THIS EXISTS. ResolveTarget used to call sceGxmFinish so a
	 * freshly rendered target could safely be sampled. On hardware that cost
	 * 158ms of every 238ms frame at the title screen, spread over five calls of
	 * about 32ms each -- two vsync periods, which is exactly the display queue's
	 * depth, because sceGxmFinish waits for the GPU to go *completely* idle and
	 * that includes frames still queued for flip. The CPU therefore drained the
	 * whole pipeline five times a frame to express an ordering constraint the GPU
	 * can enforce by itself.
	 *
	 * GXM's mechanism: a producer scene passes this object as its fragment sync
	 * with SCE_GXM_SCENE_FRAGMENT_SET_DEPENDENCY, and a consumer passes it as its
	 * vertex sync with SCE_GXM_SCENE_VERTEX_WAIT_FOR_DEPENDENCY. The consumer's
	 * vertex stage then waits on the GPU for the producer's fragment stage, and
	 * the CPU never blocks at all.
	 *
	 * One object for every off-screen target, rather than one each, is deliberate
	 * and is what makes this work with a scene that samples several targets at
	 * once -- the backbuffer pass samples four. A scene may only wait on a single
	 * vertex sync object, so per-target objects could not express "wait for all
	 * of them". Waiting for the most recent producer covers every earlier one,
	 * because scenes are submitted in order. */
	/* Whether an off-screen scene's fragment work is still outstanding.
	 *
	 * The rule, established by two hardware runs and the error code:
	 * sceGxmBeginScene requires a scene's vertex and fragment sync objects to be
	 * the same object (or one of them NULL). Anything else is
	 * SCE_GXM_ERROR_INVALID_POINTER (0x805B0004). Both wrong shapes were tried:
	 * two different objects ping-ponged so a scene never set the slot it waited
	 * on (`flags=0x3 vertexSync=0 fragmentSync=offscreen`, rejected), and one
	 * object for off-screen work plus the display's own object on the composite
	 * pass (`flags=0x2 fragmentSync=display`, rejected).
	 *
	 * With a single object in both slots, each off-screen scene waits for the
	 * dependency the previous one set and then sets its own -- a serial chain
	 * through all off-screen rendering, which is exactly the ordering needed. */
	uint8_t offscreenProduced;   /* off-screen fragment work not yet waited on */
	uint8_t offscreenProducing;  /* the open scene is setting a dependency */

	/* Where a frame's wall-clock actually goes.
	 *
	 * The port reached playable-but-slow with no idea which of CPU, GPU or
	 * CPU-waiting-on-GPU dominated, and every unmeasured guess this project has
	 * made about performance has been wrong at least once. These counters are
	 * summed over a one-second window and reported once per second, which is
	 * cheap enough to leave on: a handful of timer reads per frame. */
	uint64_t profWindowStartUs;
	uint64_t profFrameStartUs;
	uint64_t profFinishUs;     /* CPU blocked inside sceGxmFinish */
	uint64_t profSwapUs;       /* CPU blocked presenting (queue + vsync) */
	uint64_t profUploadUs;     /* CPU copying vertex/index data */
	uint32_t profUploadBytes;
	uint32_t profUploadCalls;
	uint64_t profDriverUs;     /* CPU inside this driver's entry points */
	uint64_t profEntryUs;
	uint64_t profFirstDrawUs;  /* first draw of the current frame */
	uint64_t profUpdateUs;     /* present -> first draw (game Update) */
	uint64_t profDrawUs;       /* first draw -> present (game Draw) */
	const char *profEntryName;
	uint32_t profLockDepth;
	uint64_t profFrameUs;      /* total frame wall time */
	uint32_t profFinishCount;
	uint32_t profDraws;
	uint32_t profScenes;
	uint32_t passTimingFrame, passTimingIndex, passTimingDraws;
	uint64_t passTimingStartUs;
	/* Pixels covered by the frame's scenes, summed per BeginScene.
	 *
	 * WHY: with the frame measured at 53ms holding only 30ms of CPU, the balance
	 * is GPU, and the two candidate explanations -- per-scene fixed cost versus
	 * pixel/bandwidth cost -- call for opposite fixes. Scene count alone cannot
	 * separate them, because Celeste's fourteen passes differ by a factor of
	 * eighteen in area: Lightning is 160x160 while LightBuffer is 1024x1024,
	 * which is twice the whole screen. Summing area answers it directly, and
	 * naming the worst target says where to aim. */
	uint64_t profScenePixels;
	/* Same-target rebinds seen this window; see GXM_INTERNAL_MergePasses. */
	uint32_t profRedundantBinds;
	/* Did this window render inside a level?
	 *
	 * WHY THE DRIVER HAS TO ANSWER THIS. An unattended harness must tell gameplay
	 * from the title screen, and the obvious discriminator -- the shape of the
	 * frame -- is destroyed by the very thing being measured: the control renders
	 * 34 draws in 14 scenes, and cutting four effects makes gameplay 10 draws in
	 * 5 scenes, which is exactly the title screen's shape. A filter on shape
	 * therefore discards a treatment arm's data in proportion to how well the
	 * treatment worked, and scores the most successful arms as "no data".
	 *
	 * GameplayBuffers.Create allocates Gameplay, Level, TempA and TempB at
	 * 320x180 and only a Level does so, so a bind of a 320x180 target means the
	 * game is in a level. No cut can remove it: the game cannot draw a level
	 * without its gameplay buffer. Logical size is the right test -- hires-half
	 * changes the physical size, not what the game asked for. */
	uint8_t profSawLevelBuffer;
	/* The depth renderbuffer bound with the current target, so a rebind can be
	 * recognised as identical rather than merely same-colour. */
	GXM_Renderbuffer *currentDepthBuffer;

	/* Deferred texture bindings; see GXM_INTERNAL_DeferTexBind.
	 *
	 * Sticky on purpose: FNA's VerifySampler has no unbind path (it returns
	 * early when the texture is NULL), and it does not necessarily re-verify an
	 * unchanged texture before every draw. Today's behaviour is that a
	 * sceGxmSetFragmentTexture persists in GXM's context state; re-applying the
	 * last known binding at each draw reproduces that exactly, instead of
	 * depending on the caller to repeat itself. */
	GXM_Texture *pendingFragTex[GXM_MAX_TEXUNITS];
	GXM_Texture *pendingVertTex[GXM_MAX_TEXUNITS];
	/* Render targets created, per size class, so GameplayBuffers can be told apart.
	 *
	 * WHY THIS IS NEEDED AND WHY IT IS FRAGILE. Per-effect resolution scaling has to
	 * know WHICH buffer it is looking at, and the driver is handed only a size --
	 * FNA3D's texture creation carries no name. Celeste allocates seven different
	 * 320x180 targets (Gameplay, Level, ResortDust, Light, Displacement, TempA,
	 * TempB), so size alone cannot separate the two bloom blur buffers from the
	 * gameplay image itself, and scaling the wrong one would visibly halve the
	 * game's resolution.
	 *
	 * GameplayBuffers.Create allocates in a fixed order, so the Nth target of a
	 * given size is identifiable: among 320x180 targets, TempA and TempB are the
	 * 6th and 7th. Creation order is a weak key, which is exactly why every
	 * classification is logged -- the log is how a change in that order gets
	 * noticed instead of silently scaling the wrong surface. */
	uint32_t rtSeqSmall;      /* 320x180 */
	uint32_t rtSeqOther;      /* everything else, for the log only */
	uint32_t pendingFragMask;
	uint32_t pendingVertMask;
	uint32_t profBigScenePixels;   /* the single largest pass this frame */
	const char *profBigSceneName;
	uint32_t profSceneFails;
	uint32_t profFrames;

	/* the pass currently open */
	uint8_t sceneActive;
	SceGxmRenderTarget *currentTarget;
	SceGxmColorSurface *currentColorSurface;
	SceGxmDepthStencilSurface *currentDepthSurface;
	/* Whether currentDepthSurface has memory behind it. A surface created by
	 * sceGxmDepthStencilSurfaceInitDisabled is a perfectly valid pointer with
	 * depthData == NULL, so a NULL check on the pointer does NOT tell you
	 * whether depth is usable -- and configuring its load/store modes points the
	 * GPU's depth unit at address 0. */
	uint8_t currentDepthEnabled;
	/* Logical-to-surface scale of the bound target: 1.0 unless a hires target is
	 * being rendered at panel resolution. The game's viewport and scissor arrive
	 * in the target's logical pixels and have to be mapped into surface space. */
	float targetScaleX, targetScaleY;

	/* Whether currentDepthSurface is the shared scratch plane. When it is, the
	 * plane must stay exactly as it was primed: depth writes and depth/stencil
	 * clears are suppressed. Both are no-ops in XNA anyway, because a target
	 * created with DepthFormat.None has no depth buffer to write. */
	uint8_t currentDepthIsScratch;
	SceGxmSyncObject *currentFragmentSync;
	int32_t currentWidth, currentHeight;
	uint8_t renderTargetBound;
	GXM_Texture *currentColorAttachment;

	/* The backbuffer's pending clear; render targets carry their own. */
	GXM_PendingClear backbufferPendingClear;

	/* state */
	FNA3D_BlendState blendState;
	FNA3D_DepthStencilState depthStencilState;
	FNA3D_RasterizerState rasterizerState;
	FNA3D_Viewport viewport;
	FNA3D_Rect scissorRect;
	FNA3D_Color blendFactorColor;
	int32_t multiSampleMask;
	int32_t stencilRef;

	uint8_t blendStateDirty;
	uint8_t vertexLayoutDirty;

	/* bound vertex layout */
	SceGxmVertexAttribute vertexAttributes[GXM_MAX_VERTEX_ATTRIBS];
	SceGxmVertexStream vertexStreams[GXM_MAX_VERTEX_STREAMS];
	int32_t vertexAttributeCount, vertexStreamCount;
	const void *vertexStreamData[GXM_MAX_VERTEX_STREAMS];
	uint32_t vertexLayoutHash;

	/* program caches */
	GXM_VertexProgramEntry *vertexPrograms;
	GXM_FragmentProgramEntry *fragmentPrograms;
	SceGxmVertexProgram *boundVertexProgram;
	SceGxmFragmentProgram *boundFragmentProgram;

	/* MOJOSHADER_effectBeginPass asserts that no pass is open, and only
	 * effectEndPass clears that, so the driver has to close the previous pass
	 * before opening the next. FNA calls ApplyEffect once per draw batch. */
	MOJOSHADER_effect *currentEffect;
	const MOJOSHADER_effectTechnique *currentTechnique;
	uint32_t currentPass;

	/* clear machinery */
	SceGxmShaderPatcherId clearVertexId, clearFragmentId;
	SceGxmVertexProgram *clearVertexProgram;
	SceGxmFragmentProgram *clearFragmentProgram;
	const SceGxmProgramParameter *clearColorParam;
	const SceGxmProgramParameter *clearDepthParam;
	void *clearVertices;
	SceUID clearVerticesUid;
	uint16_t *clearIndices;
	SceUID clearIndicesUid;

	/* GXM has no non-indexed draw call. Rather than building an index list per
	 * DrawPrimitives -- which would have to live in GPU-mapped memory and stay
	 * alive until the scene is submitted -- one identity list is built at
	 * startup and the vertex streams are offset instead. */
	uint16_t *identityIndices;
	SceUID identityIndicesUid;
	int32_t identityIndexCount;

	/* Incremented once per present. Because the display queue allows at most
	 * GXM_DISPLAY_MAX_PENDING frames in flight, all GPU work for frame F is
	 * complete once frameIndex - F > GXM_DISPLAY_MAX_PENDING. */
	uint32_t frameIndex;

	uint32_t backbufferSceneFrame;
	uint16_t backbufferSceneCount;
	uint8_t notedInPlaceRename;
	uint8_t warnedEndScene;
	uint8_t warnedBeginScene;
	uint8_t warnedDepthShare;
	uint8_t warnedSceneRefused;
	void *lastDepthRenderbuffer;
	uint32_t lastDepthFrame;
	uint8_t warnedDraw;
	uint8_t warnedClearUniform;

	uint8_t supportsDXT;
	uint8_t warnedPartialClear;
	SDL_Window *window;

	/* Serialises every entry point that touches the context, the patcher or GPU
	 * memory; see the thread-safety section near GXM_CreateDevice. */
	SDL_mutex *contextLock;
	SDL_threadID deviceThread;
	uint8_t notedForeignThread;

	/* Whatever the fragment stage sampled most recently, for the frame trace
	 * below -- the driver does not otherwise need to remember it. */
	struct GXM_Texture *tracedTexture;

	/* gxm-thread.txt (see "Command queue" below). While the worker replays a
	 * queued call, the shaders (and, for draws, the uniforms) that were bound
	 * on the game thread when the call was queued. */
	uint8_t qActive;
	MOJOSHADER_gxmShader *qVert, *qFrag;
	const float *qUniforms;
	struct GXM_Queue *queue;
} GXM_Renderer;

/* The shaders a call sees as bound: MojoShader's, or the queued snapshot. */
static void GXM_INTERNAL_BoundShaders(
	GXM_Renderer *renderer,
	MOJOSHADER_gxmShader **v,
	MOJOSHADER_gxmShader **p
) {
	if (renderer->qActive)
	{
		*v = renderer->qVert;
		*p = renderer->qFrag;
		return;
	}
	MOJOSHADER_gxmGetBoundShaders(v, p);
}

/* ------------------------------------------------------------- translation */

static SceGxmBlendFactor XNAToGXM_BlendFactor(FNA3D_Blend blend)
{
	switch (blend)
	{
	case FNA3D_BLEND_ONE:                       return SCE_GXM_BLEND_FACTOR_ONE;
	case FNA3D_BLEND_ZERO:                      return SCE_GXM_BLEND_FACTOR_ZERO;
	case FNA3D_BLEND_SOURCECOLOR:               return SCE_GXM_BLEND_FACTOR_SRC_COLOR;
	case FNA3D_BLEND_INVERSESOURCECOLOR:        return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
	case FNA3D_BLEND_SOURCEALPHA:               return SCE_GXM_BLEND_FACTOR_SRC_ALPHA;
	case FNA3D_BLEND_INVERSESOURCEALPHA:        return SCE_GXM_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	case FNA3D_BLEND_DESTINATIONCOLOR:          return SCE_GXM_BLEND_FACTOR_DST_COLOR;
	case FNA3D_BLEND_INVERSEDESTINATIONCOLOR:   return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
	case FNA3D_BLEND_DESTINATIONALPHA:          return SCE_GXM_BLEND_FACTOR_DST_ALPHA;
	case FNA3D_BLEND_INVERSEDESTINATIONALPHA:   return SCE_GXM_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
	case FNA3D_BLEND_SOURCEALPHASATURATION:     return SCE_GXM_BLEND_FACTOR_SRC_ALPHA_SATURATE;
	/* GXM has no constant-colour blend factor. Celeste never selects one;
	 * fall back to ONE rather than silently producing a different image. */
	case FNA3D_BLEND_BLENDFACTOR:
	case FNA3D_BLEND_INVERSEBLENDFACTOR:
		FNA3D_LogWarn("GXM: BlendFactor blending is unsupported, using ONE");
		return SCE_GXM_BLEND_FACTOR_ONE;
	default:
		return SCE_GXM_BLEND_FACTOR_ONE;
	}
}

static SceGxmBlendFunc XNAToGXM_BlendFunc(FNA3D_BlendFunction func)
{
	switch (func)
	{
	case FNA3D_BLENDFUNCTION_ADD:             return SCE_GXM_BLEND_FUNC_ADD;
	case FNA3D_BLENDFUNCTION_SUBTRACT:        return SCE_GXM_BLEND_FUNC_SUBTRACT;
	case FNA3D_BLENDFUNCTION_REVERSESUBTRACT: return SCE_GXM_BLEND_FUNC_REVERSE_SUBTRACT;
	case FNA3D_BLENDFUNCTION_MAX:             return SCE_GXM_BLEND_FUNC_MAX;
	case FNA3D_BLENDFUNCTION_MIN:             return SCE_GXM_BLEND_FUNC_MIN;
	default:                                  return SCE_GXM_BLEND_FUNC_ADD;
	}
}

static uint8_t XNAToGXM_ColorMask(FNA3D_ColorWriteChannels channels)
{
	uint8_t mask = 0;
	if (channels & FNA3D_COLORWRITECHANNELS_RED)   mask |= SCE_GXM_COLOR_MASK_R;
	if (channels & FNA3D_COLORWRITECHANNELS_GREEN) mask |= SCE_GXM_COLOR_MASK_G;
	if (channels & FNA3D_COLORWRITECHANNELS_BLUE)  mask |= SCE_GXM_COLOR_MASK_B;
	if (channels & FNA3D_COLORWRITECHANNELS_ALPHA) mask |= SCE_GXM_COLOR_MASK_A;
	return mask;
}

static SceGxmDepthFunc XNAToGXM_DepthFunc(FNA3D_CompareFunction func)
{
	switch (func)
	{
	case FNA3D_COMPAREFUNCTION_ALWAYS:       return SCE_GXM_DEPTH_FUNC_ALWAYS;
	case FNA3D_COMPAREFUNCTION_NEVER:        return SCE_GXM_DEPTH_FUNC_NEVER;
	case FNA3D_COMPAREFUNCTION_LESS:         return SCE_GXM_DEPTH_FUNC_LESS;
	case FNA3D_COMPAREFUNCTION_LESSEQUAL:    return SCE_GXM_DEPTH_FUNC_LESS_EQUAL;
	case FNA3D_COMPAREFUNCTION_EQUAL:        return SCE_GXM_DEPTH_FUNC_EQUAL;
	case FNA3D_COMPAREFUNCTION_GREATEREQUAL: return SCE_GXM_DEPTH_FUNC_GREATER_EQUAL;
	case FNA3D_COMPAREFUNCTION_GREATER:      return SCE_GXM_DEPTH_FUNC_GREATER;
	case FNA3D_COMPAREFUNCTION_NOTEQUAL:     return SCE_GXM_DEPTH_FUNC_NOT_EQUAL;
	default:                                 return SCE_GXM_DEPTH_FUNC_LESS_EQUAL;
	}
}

static SceGxmStencilFunc XNAToGXM_StencilFunc(FNA3D_CompareFunction func)
{
	switch (func)
	{
	case FNA3D_COMPAREFUNCTION_ALWAYS:       return SCE_GXM_STENCIL_FUNC_ALWAYS;
	case FNA3D_COMPAREFUNCTION_NEVER:        return SCE_GXM_STENCIL_FUNC_NEVER;
	case FNA3D_COMPAREFUNCTION_LESS:         return SCE_GXM_STENCIL_FUNC_LESS;
	case FNA3D_COMPAREFUNCTION_LESSEQUAL:    return SCE_GXM_STENCIL_FUNC_LESS_EQUAL;
	case FNA3D_COMPAREFUNCTION_EQUAL:        return SCE_GXM_STENCIL_FUNC_EQUAL;
	case FNA3D_COMPAREFUNCTION_GREATEREQUAL: return SCE_GXM_STENCIL_FUNC_GREATER_EQUAL;
	case FNA3D_COMPAREFUNCTION_GREATER:      return SCE_GXM_STENCIL_FUNC_GREATER;
	case FNA3D_COMPAREFUNCTION_NOTEQUAL:     return SCE_GXM_STENCIL_FUNC_NOT_EQUAL;
	default:                                 return SCE_GXM_STENCIL_FUNC_ALWAYS;
	}
}

static SceGxmStencilOp XNAToGXM_StencilOp(FNA3D_StencilOperation op)
{
	switch (op)
	{
	case FNA3D_STENCILOPERATION_KEEP:                return SCE_GXM_STENCIL_OP_KEEP;
	case FNA3D_STENCILOPERATION_ZERO:                return SCE_GXM_STENCIL_OP_ZERO;
	case FNA3D_STENCILOPERATION_REPLACE:             return SCE_GXM_STENCIL_OP_REPLACE;
	case FNA3D_STENCILOPERATION_INVERT:              return SCE_GXM_STENCIL_OP_INVERT;
	case FNA3D_STENCILOPERATION_INCREMENT:           return SCE_GXM_STENCIL_OP_INCR_WRAP;
	case FNA3D_STENCILOPERATION_DECREMENT:           return SCE_GXM_STENCIL_OP_DECR_WRAP;
	case FNA3D_STENCILOPERATION_INCREMENTSATURATION: return SCE_GXM_STENCIL_OP_INCR;
	case FNA3D_STENCILOPERATION_DECREMENTSATURATION: return SCE_GXM_STENCIL_OP_DECR;
	default:                                         return SCE_GXM_STENCIL_OP_KEEP;
	}
}

/* XNA winds front faces clockwise; GXM culls by the same convention, so
 * CULLCLOCKWISEFACE maps to CW. */
static SceGxmCullMode XNAToGXM_CullMode(FNA3D_CullMode mode)
{
	switch (mode)
	{
	case FNA3D_CULLMODE_CULLCLOCKWISEFACE:        return SCE_GXM_CULL_CW;
	case FNA3D_CULLMODE_CULLCOUNTERCLOCKWISEFACE: return SCE_GXM_CULL_CCW;
	default:                                      return SCE_GXM_CULL_NONE;
	}
}

static SceGxmPrimitiveType XNAToGXM_PrimitiveType(FNA3D_PrimitiveType type)
{
	switch (type)
	{
	case FNA3D_PRIMITIVETYPE_TRIANGLELIST:   return SCE_GXM_PRIMITIVE_TRIANGLES;
	case FNA3D_PRIMITIVETYPE_TRIANGLESTRIP:  return SCE_GXM_PRIMITIVE_TRIANGLE_STRIP;
	case FNA3D_PRIMITIVETYPE_LINELIST:       return SCE_GXM_PRIMITIVE_LINES;
	/* GXM has no line strip. FNA only uses it for debug drawing. */
	case FNA3D_PRIMITIVETYPE_LINESTRIP:      return SCE_GXM_PRIMITIVE_LINES;
	case FNA3D_PRIMITIVETYPE_POINTLIST_EXT:  return SCE_GXM_PRIMITIVE_POINTS;
	default:                                 return SCE_GXM_PRIMITIVE_TRIANGLES;
	}
}

/* Returns 0 for formats GXM cannot represent. */
static SceGxmTextureFormat XNAToGXM_TextureFormat(FNA3D_SurfaceFormat format)
{
	switch (format)
	{
	/* XNA's Color is RGBA in memory order; GXM's _ABGR swizzle names the
	 * word from the most significant byte down, which is the same layout. */
	case FNA3D_SURFACEFORMAT_COLOR:          return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR;
	case FNA3D_SURFACEFORMAT_COLORBGRA_EXT:  return SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ARGB;
	case FNA3D_SURFACEFORMAT_BGR565:         return SCE_GXM_TEXTURE_FORMAT_U5U6U5_RGB;
	case FNA3D_SURFACEFORMAT_BGRA5551:       return SCE_GXM_TEXTURE_FORMAT_U1U5U5U5_ARGB;
	case FNA3D_SURFACEFORMAT_BGRA4444:       return SCE_GXM_TEXTURE_FORMAT_U4U4U4U4_ARGB;
	case FNA3D_SURFACEFORMAT_DXT1:           return SCE_GXM_TEXTURE_FORMAT_UBC1_ABGR;
	case FNA3D_SURFACEFORMAT_DXT3:           return SCE_GXM_TEXTURE_FORMAT_UBC2_ABGR;
	case FNA3D_SURFACEFORMAT_DXT5:           return SCE_GXM_TEXTURE_FORMAT_UBC3_ABGR;
	case FNA3D_SURFACEFORMAT_ALPHA8:         return SCE_GXM_TEXTURE_FORMAT_U8_000R;
	case FNA3D_SURFACEFORMAT_SINGLE:         return SCE_GXM_TEXTURE_FORMAT_F32_R;
	case FNA3D_SURFACEFORMAT_VECTOR2:        return SCE_GXM_TEXTURE_FORMAT_F32F32_GR;
	case FNA3D_SURFACEFORMAT_HALFSINGLE:     return SCE_GXM_TEXTURE_FORMAT_F16_R;
	case FNA3D_SURFACEFORMAT_HALFVECTOR2:    return SCE_GXM_TEXTURE_FORMAT_F16F16_GR;
	case FNA3D_SURFACEFORMAT_HDRBLENDABLE:
	case FNA3D_SURFACEFORMAT_HALFVECTOR4:    return SCE_GXM_TEXTURE_FORMAT_F16F16F16F16_ABGR;
	case FNA3D_SURFACEFORMAT_NORMALIZEDBYTE2:return SCE_GXM_TEXTURE_FORMAT_S8S8_GR;
	case FNA3D_SURFACEFORMAT_NORMALIZEDBYTE4:return SCE_GXM_TEXTURE_FORMAT_S8S8S8S8_ABGR;
	case FNA3D_SURFACEFORMAT_RGBA1010102:    return SCE_GXM_TEXTURE_FORMAT_U2U10U10U10_ABGR;
	case FNA3D_SURFACEFORMAT_RG32:           return SCE_GXM_TEXTURE_FORMAT_U16U16_GR;
	case FNA3D_SURFACEFORMAT_RGBA64:         return SCE_GXM_TEXTURE_FORMAT_U16U16U16U16_ABGR;
	/* 128-bit float colour has no GXM texture format. */
	case FNA3D_SURFACEFORMAT_VECTOR4:
	default:
		return (SceGxmTextureFormat) 0;
	}
}

static SceGxmColorFormat XNAToGXM_ColorFormat(FNA3D_SurfaceFormat format)
{
	switch (format)
	{
	case FNA3D_SURFACEFORMAT_COLOR:          return SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR;
	case FNA3D_SURFACEFORMAT_COLORBGRA_EXT:  return SCE_GXM_COLOR_FORMAT_U8U8U8U8_ARGB;
	case FNA3D_SURFACEFORMAT_BGR565:         return SCE_GXM_COLOR_FORMAT_U5U6U5_RGB;
	case FNA3D_SURFACEFORMAT_BGRA5551:       return SCE_GXM_COLOR_FORMAT_U1U5U5U5_ARGB;
	case FNA3D_SURFACEFORMAT_BGRA4444:       return SCE_GXM_COLOR_FORMAT_U4U4U4U4_ARGB;
	case FNA3D_SURFACEFORMAT_HDRBLENDABLE:
	case FNA3D_SURFACEFORMAT_HALFVECTOR4:    return SCE_GXM_COLOR_FORMAT_F16F16F16F16_ABGR;
	case FNA3D_SURFACEFORMAT_SINGLE:         return SCE_GXM_COLOR_FORMAT_F32_R;
	default:
		FNA3D_LogWarn("GXM: surface format %d is not renderable, using COLOR", format);
		return SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR;
	}
}

static int32_t FormatBytesPerBlock(FNA3D_SurfaceFormat format)
{
	switch (format)
	{
	case FNA3D_SURFACEFORMAT_DXT1:            return 8;   /* per 4x4 block */
	case FNA3D_SURFACEFORMAT_DXT3:
	case FNA3D_SURFACEFORMAT_DXT5:            return 16;  /* per 4x4 block */
	case FNA3D_SURFACEFORMAT_ALPHA8:          return 1;
	case FNA3D_SURFACEFORMAT_BGR565:
	case FNA3D_SURFACEFORMAT_BGRA5551:
	case FNA3D_SURFACEFORMAT_BGRA4444:
	case FNA3D_SURFACEFORMAT_NORMALIZEDBYTE2:
	case FNA3D_SURFACEFORMAT_HALFSINGLE:      return 2;
	case FNA3D_SURFACEFORMAT_COLOR:
	case FNA3D_SURFACEFORMAT_COLORBGRA_EXT:
	case FNA3D_SURFACEFORMAT_NORMALIZEDBYTE4:
	case FNA3D_SURFACEFORMAT_RGBA1010102:
	case FNA3D_SURFACEFORMAT_RG32:
	case FNA3D_SURFACEFORMAT_SINGLE:
	case FNA3D_SURFACEFORMAT_HALFVECTOR2:     return 4;
	case FNA3D_SURFACEFORMAT_RGBA64:
	case FNA3D_SURFACEFORMAT_VECTOR2:
	case FNA3D_SURFACEFORMAT_HALFVECTOR4:
	case FNA3D_SURFACEFORMAT_HDRBLENDABLE:    return 8;
	case FNA3D_SURFACEFORMAT_VECTOR4:         return 16;
	default:                                  return 4;
	}
}

static uint8_t FormatIsCompressed(FNA3D_SurfaceFormat format)
{
	return (format == FNA3D_SURFACEFORMAT_DXT1 ||
	        format == FNA3D_SURFACEFORMAT_DXT3 ||
	        format == FNA3D_SURFACEFORMAT_DXT5);
}

/* Row pitch of an uncompressed level, in bytes.
 *
 * GXM's linear textures require the row stride to be a multiple of 8 bytes. Real
 * content does not respect that -- Monocle's default font atlas includes a
 * 3-pixel-wide texture, which is 12 bytes a row -- so the stride is padded and
 * the texture is created with sceGxmTextureInitLinearStrided, which takes the
 * pitch explicitly. Refusing such textures (as this driver first did) means
 * refusing the game. */
static size_t TextureRowPitch(FNA3D_SurfaceFormat format, int32_t w)
{
	size_t natural = (size_t) w * (size_t) FormatBytesPerBlock(format);
	return (natural + 7u) & ~(size_t) 7u;
}

/* Block grid of a compressed level, in 4x4 blocks. */
static void BlockExtent(int32_t w, int32_t h, uint32_t *bw, uint32_t *bh)
{
	int32_t x = (w + 3) / 4;
	int32_t y = (h + 3) / 4;
	*bw = (uint32_t) (x < 1 ? 1 : x);
	*bh = (uint32_t) (y < 1 ? 1 : y);
}

/* Bytes one mip level occupies *as stored*, which for a compressed format is
 * not the linear size: GXM refuses to sample UBC data laid out linearly, so
 * compressed levels are stored swizzled, and the swizzled form is padded out to
 * whole square tiles. Sizing an allocation from the linear extent and then
 * swizzling into it would write past its end. See gxm_swizzle.h. */
static size_t TextureLevelSize(FNA3D_SurfaceFormat format, int32_t w, int32_t h)
{
	if (FormatIsCompressed(format))
	{
		uint32_t bw, bh;
		BlockExtent(w, h, &bw, &bh);
		return GXM_SwizzledElemCount(bw, bh)
		       * (size_t) FormatBytesPerBlock(format);
	}
	return TextureRowPitch(format, w) * (size_t) h;
}

/* Bytes a level occupies in the linear form FNA3D hands us, used to validate
 * the caller's buffer length rather than to size an allocation. */
static size_t TextureLevelLinearSize(FNA3D_SurfaceFormat format, int32_t w, int32_t h)
{
	if (FormatIsCompressed(format))
	{
		uint32_t bw, bh;
		BlockExtent(w, h, &bw, &bh);
		return (size_t) bw * bh * FormatBytesPerBlock(format);
	}
	return (size_t) w * h * FormatBytesPerBlock(format);
}

static SceGxmTextureFilter XNAToGXM_MinFilter(FNA3D_TextureFilter filter)
{
	switch (filter)
	{
	case FNA3D_TEXTUREFILTER_POINT:
	case FNA3D_TEXTUREFILTER_POINT_MIPLINEAR:
	case FNA3D_TEXTUREFILTER_MINPOINT_MAGLINEAR_MIPLINEAR:
	case FNA3D_TEXTUREFILTER_MINPOINT_MAGLINEAR_MIPPOINT:
		return SCE_GXM_TEXTURE_FILTER_POINT;
	default:
		return SCE_GXM_TEXTURE_FILTER_LINEAR;
	}
}

static SceGxmTextureFilter XNAToGXM_MagFilter(FNA3D_TextureFilter filter)
{
	switch (filter)
	{
	case FNA3D_TEXTUREFILTER_POINT:
	case FNA3D_TEXTUREFILTER_POINT_MIPLINEAR:
	case FNA3D_TEXTUREFILTER_MINLINEAR_MAGPOINT_MIPLINEAR:
	case FNA3D_TEXTUREFILTER_MINLINEAR_MAGPOINT_MIPPOINT:
		return SCE_GXM_TEXTURE_FILTER_POINT;
	default:
		return SCE_GXM_TEXTURE_FILTER_LINEAR;
	}
}

static SceGxmTextureAddrMode XNAToGXM_AddressMode(FNA3D_TextureAddressMode mode)
{
	switch (mode)
	{
	case FNA3D_TEXTUREADDRESSMODE_WRAP:   return SCE_GXM_TEXTURE_ADDR_REPEAT;
	case FNA3D_TEXTUREADDRESSMODE_MIRROR: return SCE_GXM_TEXTURE_ADDR_MIRROR;
	default:                              return SCE_GXM_TEXTURE_ADDR_CLAMP;
	}
}

static SceGxmAttributeFormat XNAToGXM_VertexAttribFormat(
	FNA3D_VertexElementFormat format,
	uint8_t *componentCount
) {
	switch (format)
	{
	case FNA3D_VERTEXELEMENTFORMAT_SINGLE:
		*componentCount = 1; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
	case FNA3D_VERTEXELEMENTFORMAT_VECTOR2:
		*componentCount = 2; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
	case FNA3D_VERTEXELEMENTFORMAT_VECTOR3:
		*componentCount = 3; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
	case FNA3D_VERTEXELEMENTFORMAT_VECTOR4:
		*componentCount = 4; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
	case FNA3D_VERTEXELEMENTFORMAT_COLOR:
		*componentCount = 4; return SCE_GXM_ATTRIBUTE_FORMAT_U8N;
	case FNA3D_VERTEXELEMENTFORMAT_BYTE4:
		*componentCount = 4; return SCE_GXM_ATTRIBUTE_FORMAT_U8;
	case FNA3D_VERTEXELEMENTFORMAT_SHORT2:
		*componentCount = 2; return SCE_GXM_ATTRIBUTE_FORMAT_S16;
	case FNA3D_VERTEXELEMENTFORMAT_SHORT4:
		*componentCount = 4; return SCE_GXM_ATTRIBUTE_FORMAT_S16;
	case FNA3D_VERTEXELEMENTFORMAT_NORMALIZEDSHORT2:
		*componentCount = 2; return SCE_GXM_ATTRIBUTE_FORMAT_S16N;
	case FNA3D_VERTEXELEMENTFORMAT_NORMALIZEDSHORT4:
		*componentCount = 4; return SCE_GXM_ATTRIBUTE_FORMAT_S16N;
	case FNA3D_VERTEXELEMENTFORMAT_HALFVECTOR2:
		*componentCount = 2; return SCE_GXM_ATTRIBUTE_FORMAT_F16;
	case FNA3D_VERTEXELEMENTFORMAT_HALFVECTOR4:
		*componentCount = 4; return SCE_GXM_ATTRIBUTE_FORMAT_F16;
	default:
		*componentCount = 4; return SCE_GXM_ATTRIBUTE_FORMAT_F32;
	}
}

/* ------------------------------------------------------------------- hashes */

static uint32_t hash_bytes(const void *data, size_t len, uint32_t seed)
{
	const uint8_t *p = (const uint8_t *) data;
	uint32_t h = seed;
	size_t i;
	for (i = 0; i < len; i += 1)
	{
		h ^= p[i];
		h *= 16777619u;
	}
	return h;
}

static uint32_t BlendStateHash(const FNA3D_BlendState *state)
{
	/* Only the fields that end up inside SceGxmBlendInfo matter. */
	struct
	{
		uint8_t cs, cd, cf, as, ad, af, mask;
	} packed;
	packed.cs = (uint8_t) state->colorSourceBlend;
	packed.cd = (uint8_t) state->colorDestinationBlend;
	packed.cf = (uint8_t) state->colorBlendFunction;
	packed.as = (uint8_t) state->alphaSourceBlend;
	packed.ad = (uint8_t) state->alphaDestinationBlend;
	packed.af = (uint8_t) state->alphaBlendFunction;
	packed.mask = (uint8_t) state->colorWriteEnable;
	return hash_bytes(&packed, sizeof(packed), 2166136261u);
}

static uint8_t BlendStateIsOpaque(const FNA3D_BlendState *state)
{
	return (state->colorSourceBlend == FNA3D_BLEND_ONE &&
	        state->colorDestinationBlend == FNA3D_BLEND_ZERO &&
	        state->alphaSourceBlend == FNA3D_BLEND_ONE &&
	        state->alphaDestinationBlend == FNA3D_BLEND_ZERO);
}

/* ------------------------------------------------------- internal shaders */

/* Full-screen quad used to emulate the clear that GXM does not provide.
 * On a tile-based deferred renderer this is close to free. */
static const char *CLEAR_VERTEX_CG =
	"uniform float4 uClearColor;\n"
	"uniform float uClearDepth;\n"
	"void main(\n"
	"\tfloat2 aPosition : POSITION,\n"
	"\tout float4 vPosition : POSITION,\n"
	"\tout float4 vColor : COLOR0\n"
	")\n"
	"{\n"
	"\tvPosition = float4(aPosition.x, aPosition.y, uClearDepth, 1.0);\n"
	"\tvColor = uClearColor;\n"
	"}\n";

/* The colour arrives as a varying rather than as a fragment uniform, because
 * SceShaccCg rejects a fragment entry point with an empty parameter list --
 * confirmed on hardware: "SceShaccCg rejected an internal fragment shader",
 * with the vertex shader accepted. Passing it through from the vertex stage
 * gives the fragment program an input and costs nothing. */
static const char *CLEAR_FRAGMENT_CG =
	"float4 main(float4 vColor : COLOR0) : COLOR\n"
	"{\n"
	"\treturn vColor;\n"
	"}\n";

/* --------------------------------------------------------------- forwards */

static void GXM_INTERNAL_EndScene(GXM_Renderer *renderer);
static void GXM_INTERNAL_BeginScene(GXM_Renderer *renderer);
static void GXM_INTERNAL_CheckDraw(GXM_Renderer *renderer, int result);

/* Diagnostic: how many draws actually reached the GPU in the current scene. A
 * scene that opens, accepts no draws and stores nothing looks identical from the
 * outside to one whose store failed. */
static uint32_t gxmDrawsThisScene = 0;
static void GXM_INTERNAL_ApplyStencilState(GXM_Renderer *renderer);
static void GXM_INTERNAL_DrawClearQuad(
	GXM_Renderer *renderer,
	FNA3D_ClearOptions options,
	FNA3D_Vec4 *color,
	float depth,
	int32_t stencil
);

/* One frame in every ten seconds, describe each draw as it is submitted.
 *
 * Draw counts alone cannot answer "is the thing I am looking for in this
 * frame?", and that question has come up twice now -- once for a render target
 * that stored nothing, once for a HUD pass that did not appear. A line per draw
 * with the target, the texture and the state that can reject a fragment answers
 * it directly, and one frame per ten seconds is small enough to leave in. */
#define GXM_TRACE_EVERY 600

/* Which pool a render target's colour surface comes from.
 *
 * Both work under the emulator, and they trade two scarce things against each
 * other. Measured with the memory trace, in a level with everything loaded:
 *
 *              main RAM (GPU-mapped)   CDRAM
 *   main RAM        220 MB              6 MB     <- default
 *   CDRAM           192 MB             35 MB
 *
 * CDRAM is 128 MB that nothing else here wants, so moving targets there returns
 * 27 MB to the pool that the atlases, Mono's heap, the BCL and the audio banks
 * all compete for -- against roughly 330 MB total. It is also the pool the GPU
 * writes fastest. Both runs reached gameplay and the frames are
 * indistinguishable.
 *
 * Main RAM is nonetheless the default, because CDRAM's allocation grain is 256KB
 * against the seventeen targets a level creates (several 160x160 or smaller), and
 * because *where* a surface lives is exactly the kind of choice that behaves
 * differently on a console than in an emulator -- an earlier note in this file
 * claimed CDRAM "worked in a narrow test" and could not be relied on, and that
 * claim came from an investigation whose actual bug turned out to be elsewhere.
 * Flip this and re-run on hardware when there is a device to answer it. */
/* CDRAM, on the strength of a hardware measurement rather than a preference.
 *
 * This was uncached main memory, which the emulator was perfectly happy with. On a
 * device the app's USER_RW partition holds about 113 MB in total, Mono has consumed
 * essentially all of it by the time the graphics device is created
 * (sceKernelGetFreeMemorySize reported -2048K free), and the backbuffer render
 * target could not be allocated at all -- while CDRAM sat at 112 MB free and
 * untouched. Render targets are GPU-written and GPU-read, so CDRAM is where they
 * belong; keeping them in the contended pool was costing 42 MB of the scarcest
 * resource for no benefit.
 *
 * Switch it back to GXM_MEM_LPDDR_RW_UNCACHED to compare. */
/* Render targets go to physically contiguous main RAM, not CDRAM.
 *
 * Measured: the three large render-target surfaces (2x 1922x1082 plus one
 * 960x540) are 18.5 MiB of CDRAM, and CDRAM is the pool that runs out -- it sat
 * at exactly 0 free while textures spilled into the contended main partition.
 * Moving them to UNCACHED main RAM would be no gain, because that draws from the
 * same partition the spill lands in. Phycont is the third budget: uncached,
 * separate from both, and every hardware sample this port has taken reported it
 * 26 MiB free and completely untouched.
 *
 * Uncached also satisfies the constraint the old comments here worried about --
 * these surfaces are GPU-written and CPU-read, so cached memory served them from
 * stale lines. Falls back to CDRAM if phycont is exhausted. */
#define GXM_RENDER_TARGET_POOL GXM_MEM_PHYCONT_NC_RW

/* Is the verbose frame trace wanted?
 *
 * MEASURED REASON THIS IS GATED. Each log line is an sceIoOpen + write + sceIoClose on
 * the memory card, and the launcher now measures that at **18-38 ms per line**. The trace
 * describes every scene and every draw of one frame, which for a gameplay frame is about
 * 40 lines -- so a traced frame stalls for roughly a second, and it fired every 120
 * frames (every 2 s at 60 fps) with no gate at all, in every build a player would run.
 *
 * A player reported "basically 60 with pretty bad stutters" on the splash screen at a
 * sub-second cadence. This is that. It is a debugging tool and is now opt-in, exactly
 * like the profile report, which had the same shape of bug for the same reason. */
static int GXM_INTERNAL_TraceWanted(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen("ux0:data/Celeste/gxm-trace.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
			FNA3D_LogInfo("GXM: gxm-trace.txt present -- per-scene and per-draw "
			              "tracing enabled; expect ~1s stalls on traced frames");
		}
	}
	return on;
}

static int GXM_INTERNAL_Tracing(GXM_Renderer *renderer)
{
	return GXM_INTERNAL_TraceWanted()
	       && (renderer->frameIndex % GXM_TRACE_EVERY) == 0;
}

/* GPU memory, once per traced frame.
 *
 * The port's whole content pipeline exists because of a memory ceiling -- the
 * atlases are block-compressed to fit ~340MB of usable RAM -- and until now
 * nothing measured how close to it the port actually runs. Allocation sizes are
 * decided by the same code on the emulator as on the device, so these numbers
 * are meaningful even without hardware: they say how much headroom a level has
 * before someone tries it on a console. */
/* sceGxmFinish, with the stall it causes recorded.
 *
 * This is the call that serialises the CPU behind the GPU. Counting the time
 * spent in it is the difference between "the port is slow" and "the port spends
 * N ms per frame waiting for a pipeline it just drained". */
/* How many scenes a render target of this size may open per frame.
 *
 * GXM sizes each target's internal structures from scenesPerFrame, and this driver
 * used the documented maximum of 8 for everything. That reservation scales with
 * size times scenes, so the two 1922x1082 targets dominated it, and on hardware
 * sceGxm's pool ran dry mid-level:
 *
 *     GXM: could not create a 384x244 render target
 *
 * The traces say what the big targets actually use: `frame N scene 1`, very
 * occasionally 2, never 8. They are single-pass composites -- the HUD and the wipe
 * are each drawn once and then sampled. Small targets are the ones that ping-pong
 * (Celeste's gameplay buffers), and they keep the maximum.
 *
 * 4 rather than 2 or 3 for the big ones, and the margin is not theoretical: a run
 * with the limit at 3 logged `scene 3` on a target, so something does reach three
 * passes in a frame. Nothing was refused, but that is zero headroom if the target in
 * question was one of the large ones -- the trace line does not say which. Since the
 * point of this was to stop sceGxm's pool running dry, and 4 still cuts the largest
 * targets' reservation in half, spending some of the saving on headroom is the right
 * trade.
 *
 * The cost of being wrong used to be corrupted GPU state and a console needing a
 * physical power cycle. It is not any more -- GXM_INTERNAL_BeginScene refuses a
 * scene that would exceed this rather than opening it -- but the guard is a
 * backstop, not a licence to run at the boundary. */
static uint8_t GXM_INTERNAL_ScenesForTarget(int32_t width, int32_t height)
{
	if (width > GXM_DISPLAY_WIDTH || height > GXM_DISPLAY_HEIGHT)
	{
		return 4;
	}
	return GXM_SCENES_PER_FRAME;
}

/* Render targets bigger than the panel at panel resolution instead.
 *
 * WHY THERE IS ANYTHING TO GAIN. Celeste draws its entire interface -- HUD,
 * dialogue, menus, the title logo -- into Celeste.HudTarget at 1922x1082, and the
 * journal into two 1610x1000 pages, then scales them down onto a 960x544 panel.
 * That is 2.08 megapixels of fragment work per hires pass to produce half a
 * megapixel of visible output.
 *
 * WHY IT IS COHERENT. The game draws into these targets with SpriteBatch's default
 * projection, which FNA builds from the *managed* viewport -- the logical
 * 1922x1082 -- so vertices arrive in clip space, which is resolution independent.
 * Rendering that same clip-space geometry into a smaller viewport produces the
 * same image at lower resolution. Sampling still works because GXM samplers take
 * normalised coordinates and FNA computes UVs from the managed Texture2D.Width,
 * which the driver never supplies. So the driver has exactly two jobs: allocate
 * smaller, and map the game's viewport and scissor into surface space.
 *
 * THE SIZE IS THE PANEL, NOT HALF. 960 and 544 are both multiples of the 32-pixel
 * tile and 1922 is not, which today forces a padded pitch, makes the surface a
 * linear *strided* texture, and makes GXM reject min/mip filters on it -- so the
 * HUD is point-sampled when composited (see the padding comment in
 * GXM_INTERNAL_CreateTexture). Landing exactly on the panel size removes that as
 * well, so this is not purely "less sharp for more speed": it trades render
 * resolution for a properly filtered downscale instead of an aliased one.
 *
 * OFF BY DEFAULT: it changes how the game looks, which is the player's call. */
#define GXM_HIRES_HALF_REQUEST "ux0:data/Celeste/hires-half.txt"
/* Is the per-frame profile report wanted?
 *
 * MEASURED REASON THIS IS GATED. The report is several FNA3D_LogInfo calls, and each
 * one is an sceIoOpen/sceIoWrite/sceIoClose against the memory card. Charging that
 * to its own bucket showed it costs **5-26 ms**, landing entirely in the single frame
 * that closes each one-second window -- a dropped frame every second, for every
 * player, in a block that had no gate at all.
 *
 * It also silently corrupted the thing it measures: the writes happen inside
 * SwapBuffers, so they were attributed to the driver, and produced a confident
 * "the driver is 27% of frame time at 480us per draw" that was mostly this
 * function. An instrument that pays for itself out of the number it reports is
 * worse than no instrument. */
/* Read a short marker file's contents. Returns 0 when absent or empty, so callers
 * treat "no file" and "unreadable" the same way. */
static int GXM_INTERNAL_ReadSmallFile(const char *path, char *out, size_t outSize)
{
	SceUID fd;
	int n;

	if (out == NULL || outSize == 0)
	{
		return 0;
	}
	out[0] = '\0';
	fd = sceIoOpen(path, SCE_O_RDONLY, 0777);
	if (fd < 0)
	{
		return 0;
	}
	n = sceIoRead(fd, out, (SceSize) (outSize - 1));
	sceIoClose(fd);
	if (n <= 0)
	{
		return 0;
	}
	out[n] = '\0';
	return 1;
}

/* Should presentation skip the vblank wait? See the use in the device-reset path. */
static int GXM_INTERNAL_NoVsync(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen("ux0:data/Celeste/no-vsync.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
		}
	}
	return on;
}

/* Which pool render-target surfaces come from, chosen at runtime.
 *
 * WHY THIS IS A MARKER AND NOT A #define. The frame has now been measured as
 * GPU-bound rather than CPU-bound: a gameplay frame is 52.5ms with the CPU busy
 * for only 33.4ms of it, and cutting 3ms of CPU work (BackdropRenderer.Render)
 * moved the frame rate by nothing at all. If the GPU is the limiter, where the
 * surfaces it writes and reads every frame actually live is a first-order
 * question -- CDRAM is the Vita's dedicated video memory, phycont is ordinary
 * LPDDR2 shared with the CPU.
 *
 * It is a marker rather than a rebuild because the answer is only obtainable on
 * hardware, and an A/B that needs two builds cannot be run by an unattended
 * harness: the two arms would differ in build as well as in pool, which is
 * exactly the mistake that invalidated an earlier bloom measurement in this
 * port. One build, two markers, same binary.
 *
 *   rt-cdram.txt   -> CDRAM (256KB grain; may exhaust, which is a real result)
 *   rt-lpddr.txt   -> cached main RAM
 *   neither        -> phycont uncached, the shipping default
 */
static GXM_MemPool GXM_INTERNAL_RenderTargetPool(void)
{
	static int loaded = 0;
	static GXM_MemPool pool = GXM_RENDER_TARGET_POOL;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen("ux0:data/Celeste/rt-cdram.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			pool = GXM_MEM_CDRAM_RW;
			FNA3D_LogInfo("GXM: rt-cdram.txt present; render targets -> CDRAM");
		}
		else
		{
			fd = sceIoOpen("ux0:data/Celeste/rt-lpddr.txt", SCE_O_RDONLY, 0777);
			if (fd >= 0)
			{
				sceIoClose(fd);
				pool = GXM_MEM_LPDDR_RW;
				FNA3D_LogInfo("GXM: rt-lpddr.txt present; render targets -> cached main RAM");
			}
		}
	}
	return pool;
}

static size_t GXM_INTERNAL_CdramReserve(void)
{
	static int loaded;
	static size_t reserve;
	if (!loaded)
	{
		char value[16];
		loaded = 1;
		if (GXM_INTERNAL_ReadSmallFile("ux0:data/Celeste/rt-reserve-mb.txt", value, sizeof(value)))
		{
			int mb = SDL_atoi(value);
			if (mb == 16 || mb == 32) reserve = (size_t) mb * 1024 * 1024;
		}
		if (reserve)
			FNA3D_LogInfo("GXM: rt-reserve-mb = %u; sampled textures leave CDRAM headroom",
				(unsigned) (reserve / 1024 / 1024));
	}
	return reserve;
}

static int GXM_INTERNAL_TextureFitsCdram(size_t size)
{
	size_t reserve = GXM_INTERNAL_CdramReserve();
	SceKernelFreeMemorySizeInfo available;
	size_t allocation;
	if (!reserve) return 1;
	/* A small texture can grow a 4 MiB slab. Reserve conservatively even
	 * when an existing slab could hold it. Large memblocks round to 256 KiB. */
	allocation = size < SUB_DIRECT_BYTES ? 4u * 1024u * 1024u
		: (size + 256u * 1024u - 1u) & ~(size_t) (256u * 1024u - 1u);
	SDL_memset(&available, 0, sizeof(available));
	available.size = sizeof(available);
	return sceKernelGetFreeMemorySize(&available) == 0 && available.size_cdram > 0
		&& (size_t) available.size_cdram >= reserve + allocation;
}

static int GXM_INTERNAL_TextureFitsPhycont(size_t size)
{
	const size_t mib = 1024u * 1024u;
	const size_t limit = 8u * mib;
	size_t held = GXM_MemAllocated(GXM_MEM_PHYCONT_NC_RW);
	size_t allocation = size < SUB_DIRECT_BYTES ? 4u * mib
		: (size + mib - 1u) & ~(mib - 1u);
	SceKernelFreeMemorySizeInfo available;

	/* With targets in CDRAM, this pool stayed entirely idle during the chapter
	 * route. Lend at most 8 MiB to cold textures and retain 16 MiB for other users. */
	if (held > limit || allocation > limit - held)
		return 0;
	SDL_memset(&available, 0, sizeof(available));
	available.size = sizeof(available);
	return sceKernelGetFreeMemorySize(&available) == 0 && available.size_phycont > 0
		&& (size_t) available.size_phycont >= 16u * mib + allocation;
}

/* May a same-target rebind keep the open pass instead of starting a new one?
 *
 * WHY THIS MIGHT MATTER. GXM_SetRenderTargets ends the open scene
 * unconditionally, so if the game binds the surface it is already rendering to,
 * the driver spends two GPU passes where one would do. Passes are the frame's
 * dominant cost here -- measured at roughly 2.3ms each, from an arm that removed
 * four of them and gained 23% -- so a redundant one is expensive.
 *
 * WHY IT IS SAFE WHEN IT APPLIES. Keeping the pass open preserves the target's
 * contents, which is the stronger of the two behaviours: a caller that wanted the
 * surface discarded issues a Clear, and FNA3D's Clear is honoured either way.
 * Nothing can sample the surface between the two binds because it is the bound
 * render target throughout. The bind must match in every respect that affects
 * scene setup -- colour surface, depth surface and depth-enable -- or the pass
 * really does have to be restarted.
 *
 * WHY IT IS A MARKER. It is a behavioural change to pass boundaries, which is
 * where this driver's hardware-only surprises have historically lived, and it is
 * worth nothing unless the redundancy actually occurs. merge-passes.txt lets the
 * unattended harness measure it against the same binary. */
static int GXM_INTERNAL_MergePasses(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen("ux0:data/Celeste/merge-passes.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
			FNA3D_LogInfo("GXM: merge-passes.txt present; a rebind of the "
			              "already-bound target will keep the open pass");
		}
	}
	return on;
}

/* Should render-target surfaces use a tiled memory layout?
 *
 * THE NUMBER THAT MOTIVATES THIS. A gameplay frame pushes 1.68-2.66 Mpix and the
 * GPU takes 34-52 ms over it, which is about 49 Mpix/s. This GPU should manage
 * something on the order of a gigapixel per second, so the frame is using a few
 * percent of its fill rate. Neither pass count nor pixel count explains a gap
 * that size; a memory layout might.
 *
 * WHY LAYOUT IS THE SUSPECT. The GPU renders into a tile buffer and stores whole
 * 32x32 tiles. Written into a LINEAR surface, one tile becomes 32 separate row
 * writes scattered a stride apart; written into a TILED surface it is one
 * contiguous burst. The same surface is then sampled by the composite passes,
 * where a tiled layout also gives far better locality for a 2D blit. Every pass
 * in the frame pays this, which is the right shape for an across-the-board
 * factor rather than a per-effect cost.
 *
 * THE ALLOCATION ALREADY SUITS IT: render-target memory is sized from tiledWidth
 * x tiledHeight (see the padding comment in GXM_INTERNAL_CreateTexture), so this
 * changes how the bytes are interpreted, not how many there are.
 *
 * THE BACKBUFFER MUST STAY LINEAR and is deliberately not covered here.
 * sceDisplaySetFrameBuf takes a linear framebuffer; handing it a tiled one would
 * display shredded output.
 *
 * MARKER-GATED because the failure mode is a visibly wrong frame rather than an
 * error, and because it must be A/B-able on one binary. */
static int GXM_INTERNAL_TiledTargets(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen("ux0:data/Celeste/rt-tiled.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
			FNA3D_LogInfo("GXM: rt-tiled.txt present; render-target colour "
			              "surfaces use a tiled layout (backbuffer stays linear)");
		}
	}
	return on;
}

/* Should a texture bind be deferred to the next draw?
 *
 * MEASURED REASON THIS EXISTS. A traced gameplay frame has five render passes and
 * TWO OF THEM DRAW NOTHING -- the HudTarget pass and a backbuffer pass -- yet each
 * still stores its whole 960x544 surface out of the tile buffer. Together they are
 * 1.02 of the frame's 1.68 Mpix: 61% of all fill, for no pixels anyone asked for.
 *
 * They open because sceGxmSetFragmentTexture requires an active scene, so
 * VerifySampler calls BeginScene purely to make the API call legal. The game then
 * sets a render target, clears it (which is already lazy and opens nothing), binds
 * a texture -- scene opens -- and switches target without ever drawing.
 *
 * Clear solved the same problem years ago by recording a pending clear and letting
 * the next draw apply it. This does the same for texture bindings, so a pass that
 * never draws never opens a scene.
 *
 * MARKER-GATED because it changes the texture-binding hot path, and a missed flush
 * shows up as a wrong or missing texture rather than as an error. Verify with
 * scripts/vita-capture-frame.sh, not with the frame rate. */
static int GXM_INTERNAL_DeferTexBind(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen("ux0:data/Celeste/defer-texbind.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
			FNA3D_LogInfo("GXM: defer-texbind.txt present; texture bindings are "
			              "applied at the next draw, so a pass that draws nothing "
			              "no longer opens a scene");
		}
	}
	return on;
}

/* Apply every recorded binding. Called with a scene already open. */
static void GXM_INTERNAL_FlushPendingTextures(GXM_Renderer *renderer)
{
	uint32_t i;

	for (i = 0; i < GXM_MAX_TEXUNITS; i += 1)
	{
		if ((renderer->pendingFragMask & (1u << i)) != 0 &&
		    renderer->pendingFragTex[i] != NULL)
		{
			sceGxmSetFragmentTexture(renderer->context, i,
			                         &renderer->pendingFragTex[i]->texture);
		}
		if ((renderer->pendingVertMask & (1u << i)) != 0 &&
		    renderer->pendingVertTex[i] != NULL)
		{
			sceGxmSetVertexTexture(renderer->context, i,
			                       &renderer->pendingVertTex[i]->texture);
		}
	}
}

/* Per-effect render resolution, as a percentage, from a marker file.
 *
 * WHY THIS WORKS AT ALL. hires-half already proved the mechanism: allocate a
 * render target smaller than the game asked for, scale the viewport and scissor
 * into the smaller surface, and let normalised UVs do the rest. Clip space is
 * resolution independent and FNA computes texture coordinates from the *managed*
 * Texture2D dimensions, which the driver never supplies, so the game cannot tell.
 *
 * WHY IT IS WORTH DOING PER EFFECT. Two of Celeste's buffers dominate the frame's
 * fill and neither needs full resolution:
 *
 *   LightBuffer   1024x1024, already clamped to 960x544 -- 522 Kpix, a third of
 *                 the frame's entire 1.68 Mpix. It is a soft light accumulation
 *                 buffer; halving it is close to invisible.
 *   TempA/TempB   320x180 each, the two bloom blur buffers. Bloom is a gaussian
 *                 blur, so it is the classic case for rendering small and
 *                 upsampling -- that is how every engine does it.
 *
 * Values: 25, 33, 50, 75, 100. Absent or unparseable means 100 (unchanged).
 * Anything below 25 is refused, because a 1-pixel surface is a crash waiting to
 * happen rather than a setting.
 *
 * TAKES EFFECT AT THE NEXT LEVEL LOAD, because GameplayBuffers are allocated
 * there. That is a deliberate limitation: making it live would mean reallocating
 * targets mid-frame, and a stale surface handed to the GPU faults the console. */
static int GXM_INTERNAL_EffectScale(const char *path)
{
	char buf[16];
	int pct;

	if (!GXM_INTERNAL_ReadSmallFile(path, buf, sizeof(buf)))
	{
		return 100;
	}
	pct = SDL_atoi(buf);
	if (pct < 25 || pct > 100)
	{
		return 100;
	}
	return pct;
}

/* The in-game menu's value, or 100 when the runtime is not linked in.
 *
 * WEAK, because this driver and monovita are separate libraries and the driver
 * must keep building without it -- the smoketest links the driver alone, and a
 * hard reference makes that fail to link with an undefined symbol (it did). The
 * port already uses weak references for the same reason in its P/Invoke table.
 * A null address simply means "no runtime", so the marker file or 100% applies. */
extern int vita_settings_light_scale(void) __attribute__((weak));
extern int vita_settings_bloom_scale(void) __attribute__((weak));

static int GXM_INTERNAL_LightScale(void)
{
	static int loaded = 0;
	static int pct = 100;

	if (!loaded)
	{
		loaded = 1;
		/* MARKER WINS OVER MENU, deliberately. The measurement harness drives
		 * arms by writing marker files, and an arm has to mean what it says --
		 * a saved menu preference silently overriding it would make every A/B
		 * suspect. The menu is what a player uses; the marker is what a test
		 * uses. */
		pct = GXM_INTERNAL_EffectScale("ux0:data/Celeste/light-scale.txt");
		if (pct == 100 && vita_settings_light_scale != NULL)
		{
			pct = vita_settings_light_scale();
		}
		if (pct != 100)
		{
			FNA3D_LogInfo("GXM: light-scale.txt = %d%%; the lighting buffer will "
			              "render at %d%% of its requested size", pct, pct);
		}
	}
	return pct;
}

static int GXM_INTERNAL_BloomScale(void)
{
	static int loaded = 0;
	static int pct = 100;

	if (!loaded)
	{
		loaded = 1;
		pct = GXM_INTERNAL_EffectScale("ux0:data/Celeste/bloom-scale.txt");
		if (pct == 100 && vita_settings_bloom_scale != NULL)
		{
			pct = vita_settings_bloom_scale();
		}
		if (pct != 100)
		{
			FNA3D_LogInfo("GXM: bloom-scale.txt = %d%%; the bloom blur buffers "
			              "will render at %d%% of their requested size", pct, pct);
		}
	}
	return pct;
}

static int GXM_INTERNAL_ProfileWanted(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen("ux0:data/Celeste/profile.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
		}
	}
	return on;
}

/* Keep DepthFormat.None effective after mid-scene state changes too. */
static int GXM_INTERNAL_DepthNone(void)
{
	static int loaded;
	static int enabled;
	if (!loaded)
	{
		SceUID fd = sceIoOpen("ux0:data/Celeste/depth-none.txt", SCE_O_RDONLY, 0777);
		loaded = 1;
		if (fd >= 0)
		{
			sceIoClose(fd);
			enabled = 1;
			FNA3D_LogInfo("GXM: depth-none.txt present; depthless targets suppress all depth/stencil state");
		}
	}
	return enabled;
}

static int GXM_INTERNAL_DepthIsAbsent(GXM_Renderer *renderer)
{
	return renderer->currentDepthIsScratch && GXM_INTERNAL_DepthNone();
}

static int GXM_INTERNAL_HiresHalf(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen(GXM_HIRES_HALF_REQUEST, SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
			FNA3D_LogInfo(
				"GXM: hires-half.txt present; render targets larger than the "
				"panel will render at %dx%d and be scaled up on composite",
				GXM_DISPLAY_WIDTH, GXM_DISPLAY_HEIGHT
			);
		}
	}
	return on;
}

/* A probe, not a setting: shrink every viewport by this factor.
 *
 * WHAT IT IS FOR. The frame pushes 1.68-2.66 Mpix and the GPU takes 34-52 ms over
 * it -- roughly 49 Mpix/s, a few percent of this GPU's fill rate -- and every
 * structural explanation tried has come back negative: MSAA is off, no explicit
 * flushes, offscreen passes are not sync-serialised, depth load and store are
 * both disabled, and a tiled colour layout bought +0.5 fps (noise). If the GPU is
 * slow and the pixel count is small, it is slow *per pixel*, and per-pixel cost is
 * the fragment shader.
 *
 * WHY A VIEWPORT AND NOT A SHADER SWAP. Scaling the viewport by 1/2 in each axis
 * rasterises the same geometry into a quarter of the area, so fragment work drops
 * about 4x while everything else -- pass count, draw count, state changes, and
 * crucially the tile stores, which cover the whole surface regardless -- is
 * untouched. That makes it a clean discriminator:
 *
 *   frame time falls towards 1/4      -> fragment/shader bound; the shaders are
 *                                        the remaining budget for 60 fps
 *   frame time barely moves           -> NOT fragment bound; look at
 *                                        sceGxmEndScene and per-pass fixed cost
 *
 * THE IMAGE WILL BE WRONG, on purpose: everything renders into a corner. This is
 * a measurement, never a configuration, which is why it is named probe-*.
 *
 * probe-viewport.txt contains the divisor ("2" or "4"); absent means 1. */
static float GXM_INTERNAL_ViewportProbe(void)
{
	static int loaded = 0;
	static float scale = 1.0f;

	if (!loaded)
	{
		char buf[16];
		loaded = 1;
		if (GXM_INTERNAL_ReadSmallFile("ux0:data/Celeste/probe-viewport.txt",
		                               buf, sizeof(buf)))
		{
			int d = SDL_atoi(buf);
			if (d >= 2 && d <= 8)
			{
				scale = 1.0f / (float) d;
				FNA3D_LogInfo("GXM: probe-viewport.txt = %d; every viewport is "
				              "scaled by 1/%d. THE IMAGE IS DELIBERATELY WRONG -- "
				              "this measures whether the frame is fragment bound.",
				              d, d);
			}
		}
	}
	return scale;
}

/* Apply the game's viewport, mapped into the bound surface's pixels.
 *
 * The scale is 1.0 for the backbuffer and for every target rendered at its
 * logical size, so this is the plain viewport in all but the downscaled-hires
 * case. Clip space is resolution independent, so scaling the viewport is the
 * whole of what downscaling a target requires on the geometry side. */
static void GXM_INTERNAL_ApplyViewport(GXM_Renderer *renderer)
{
	float probe = GXM_INTERNAL_ViewportProbe();
	float x = (float) renderer->viewport.x * renderer->targetScaleX * probe;
	float y = (float) renderer->viewport.y * renderer->targetScaleY * probe;
	float w = (float) renderer->viewport.w * renderer->targetScaleX * probe;
	float h = (float) renderer->viewport.h * renderer->targetScaleY * probe;

	sceGxmSetViewport(
		renderer->context,
		x + (w * 0.5f),
		w * 0.5f,
		y + (h * 0.5f),
		h * -0.5f,
		renderer->viewport.minDepth,
		renderer->viewport.maxDepth - renderer->viewport.minDepth
	);
}

/* The game's scissor rectangle, likewise mapped into surface pixels. */
static void GXM_INTERNAL_ApplyScissor(GXM_Renderer *renderer)
{
	float sx = renderer->targetScaleX, sy = renderer->targetScaleY;
	int32_t x0, y0, x1, y1;

	/* Unscaled is the overwhelmingly common case, and it emits exactly what this
	 * driver emitted before scaling existed -- including the unsigned wrap when
	 * the rectangle has zero size, which GXM treats as "clip nothing". Rewriting
	 * that with clamps would silently turn an empty scissor into a one-pixel one,
	 * which is a behaviour change nobody asked for. */
	if (sx == 1.0f && sy == 1.0f)
	{
		sceGxmSetRegionClip(
			renderer->context,
			SCE_GXM_REGION_CLIP_OUTSIDE,
			(unsigned int) renderer->scissorRect.x,
			(unsigned int) renderer->scissorRect.y,
			(unsigned int) (renderer->scissorRect.x + renderer->scissorRect.w - 1),
			(unsigned int) (renderer->scissorRect.y + renderer->scissorRect.h - 1)
		);
		return;
	}

	x0 = (int32_t) ((float) renderer->scissorRect.x * sx);
	y0 = (int32_t) ((float) renderer->scissorRect.y * sy);
	x1 = (int32_t) (((float) (renderer->scissorRect.x
	                          + renderer->scissorRect.w) * sx) + 0.5f) - 1;
	y1 = (int32_t) (((float) (renderer->scissorRect.y
	                          + renderer->scissorRect.h) * sy) + 0.5f) - 1;

	/* Scaling can collapse a thin rectangle to nothing, so keep at least one
	 * pixel, and stay inside the surface. */
	if (x1 < x0) x1 = x0;
	if (y1 < y0) y1 = y0;
	if (x1 > renderer->currentWidth - 1) x1 = renderer->currentWidth - 1;
	if (y1 > renderer->currentHeight - 1) y1 = renderer->currentHeight - 1;

	sceGxmSetRegionClip(
		renderer->context,
		SCE_GXM_REGION_CLIP_OUTSIDE,
		(unsigned int) x0, (unsigned int) y0,
		(unsigned int) x1, (unsigned int) y1
	);
}

/* Should the composite pass wait on the CPU for off-screen work? Off by default;
 * see the call site for the argument and for how to turn it back on. */
#define GXM_SAFE_COMPOSITE_REQUEST "ux0:data/Celeste/safe-composite.txt"
static int GXM_INTERNAL_SafeComposite(void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen(GXM_SAFE_COMPOSITE_REQUEST, SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			sceIoClose(fd);
			on = 1;
			FNA3D_LogInfo(
				"GXM: safe-composite.txt present; the composite pass will wait "
				"on the CPU for off-screen work"
			);
		}
	}
	return on;
}

static void GXM_INTERNAL_Finish(GXM_Renderer *renderer)
{
	int profile = GXM_INTERNAL_ProfileWanted();
	uint64_t t0 = profile ? (uint64_t) sceKernelGetProcessTimeWide() : 0;
	sceGxmFinish(renderer->context);
	if (profile)
	{
		renderer->profFinishUs += (uint64_t) sceKernelGetProcessTimeWide() - t0;
		renderer->profFinishCount += 1;
	}
}

/* Diagnostic only: drain between passes in one frame out of 120. This exposes
 * each pass's remaining GPU latency without charging earlier queued frames to
 * it. Serialization changes throughput, so these runs cannot establish FPS. */
static int GXM_INTERNAL_PassTimingWanted(void)
{
	static int loaded, enabled;
	if (!loaded)
	{
		SceUID fd = sceIoOpen("ux0:data/Celeste/pass-timing.txt", SCE_O_RDONLY, 0777);
		loaded = 1;
		if (fd >= 0)
		{
			sceIoClose(fd);
			enabled = 1;
			FNA3D_LogInfo("GXM: pass-timing enabled; sampled frames serialize GPU work");
		}
	}
	return enabled;
}

static void GXM_INTERNAL_TraceMemory(GXM_Renderer *renderer)
{
	if (!GXM_INTERNAL_Tracing(renderer))
	{
		return;
	}
	FNA3D_LogInfo(
		"GXM: memory f%u  LPDDR %uK (peak %uK)  LPDDR-uncached %uK (peak %uK)"
		"  CDRAM %uK (peak %uK)",
		(unsigned int) renderer->frameIndex,
		(unsigned int) (GXM_MemAllocated(GXM_MEM_LPDDR_RW) / 1024),
		(unsigned int) (GXM_MemPeakAllocated(GXM_MEM_LPDDR_RW) / 1024),
		(unsigned int) (GXM_MemAllocated(GXM_MEM_LPDDR_RW_UNCACHED) / 1024),
		(unsigned int) (GXM_MemPeakAllocated(GXM_MEM_LPDDR_RW_UNCACHED) / 1024),
		(unsigned int) (GXM_MemAllocated(GXM_MEM_CDRAM_RW) / 1024),
		(unsigned int) (GXM_MemPeakAllocated(GXM_MEM_CDRAM_RW) / 1024)
	);
}

static void GXM_INTERNAL_TraceDraw(
	GXM_Renderer *renderer,
	FNA3D_PrimitiveType primitiveType,
	int32_t primitiveCount
) {
	const GXM_Texture *tex;

	if (!GXM_INTERNAL_Tracing(renderer))
	{
		return;
	}
	tex = (const GXM_Texture*) renderer->tracedTexture;

	FNA3D_LogInfo(
		"GXM: trace f%u %s %dx%d prim=%d count=%d tex=%dx%d%s"
		" blend(mask=0x%X src=%d dst=%d) depth(on=%d func=%d write=%d)"
		" stencil(on=%d ref=%d) vp=%d,%d %dx%d%s",
		(unsigned int) renderer->frameIndex,
		renderer->currentColorAttachment != NULL ? "target" : "backbuffer",
		(int) renderer->currentWidth, (int) renderer->currentHeight,
		(int) primitiveType, (int) primitiveCount,
		tex != NULL ? (int) tex->width : 0,
		tex != NULL ? (int) tex->height : 0,
		tex != NULL && tex->isRenderTarget ? " (rt)" : "",
		(unsigned int) renderer->blendState.colorWriteEnable,
		(int) renderer->blendState.colorSourceBlend,
		(int) renderer->blendState.colorDestinationBlend,
		(int) renderer->depthStencilState.depthBufferEnable,
		(int) renderer->depthStencilState.depthBufferFunction,
		(int) renderer->depthStencilState.depthBufferWriteEnable,
		(int) renderer->depthStencilState.stencilEnable,
		(int) renderer->depthStencilState.referenceStencil,
		(int) renderer->viewport.x, (int) renderer->viewport.y,
		(int) renderer->viewport.w, (int) renderer->viewport.h,
		renderer->rasterizerState.scissorTestEnable ? " scissored" : ""
	);
}
static uint8_t* GXM_INTERNAL_BufferData(GXM_Renderer *renderer, GXM_Buffer *buffer);
static void GXM_UNLOCKED_SetRenderTargets(
	FNA3D_Renderer *driverData,
	FNA3D_RenderTargetBinding *renderTargets,
	int32_t numRenderTargets,
	FNA3D_Renderbuffer *depthStencilBuffer,
	FNA3D_DepthFormat depthFormat,
	uint8_t preserveTargetContents
);

/* -------------------------------------------------------- display plumbing */

typedef struct GXM_DisplayCallbackData
{
	void *address;
	uint8_t vsync;
} GXM_DisplayCallbackData;

static void GXM_INTERNAL_DisplayCallback(const void *callbackData)
{
	const GXM_DisplayCallbackData *data = (const GXM_DisplayCallbackData *) callbackData;
	SceDisplayFrameBuf framebuf;

	memset(&framebuf, 0, sizeof(framebuf));
	framebuf.size = sizeof(framebuf);
	framebuf.base = data->address;
	framebuf.pitch = GXM_DISPLAY_STRIDE;
	framebuf.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
	framebuf.width = GXM_DISPLAY_WIDTH;
	framebuf.height = GXM_DISPLAY_HEIGHT;
	sceDisplaySetFrameBuf(&framebuf, SCE_DISPLAY_SETBUF_NEXTFRAME);

	if (data->vsync)
	{
		sceDisplayWaitVblankStart();
	}
}

/* ---------------------------------------------------------- program caches */

static SceGxmVertexProgram* GXM_INTERNAL_FetchVertexProgram(
	GXM_Renderer *renderer,
	MOJOSHADER_gxmShader *shader
) {
	GXM_VertexProgramEntry *entry;
	SceGxmShaderPatcherId id = MOJOSHADER_gxmGetPatcherId(shader);

	for (entry = renderer->vertexPrograms; entry != NULL; entry = entry->next)
	{
		if (entry->shaderId == id && entry->layoutHash == renderer->vertexLayoutHash)
		{
			return entry->program;
		}
	}

	entry = (GXM_VertexProgramEntry*) SDL_malloc(sizeof(GXM_VertexProgramEntry));
	entry->shaderId = id;
	entry->layoutHash = renderer->vertexLayoutHash;
	entry->program = NULL;

	if (sceGxmShaderPatcherCreateVertexProgram(
		renderer->patcher,
		id,
		renderer->vertexAttributes,
		(unsigned int) renderer->vertexAttributeCount,
		renderer->vertexStreams,
		(unsigned int) renderer->vertexStreamCount,
		&entry->program
	) < 0) {
		FNA3D_LogError("GXM: sceGxmShaderPatcherCreateVertexProgram failed");
		SDL_free(entry);
		return NULL;
	}

	entry->next = renderer->vertexPrograms;
	renderer->vertexPrograms = entry;
	return entry->program;
}

static SceGxmFragmentProgram* GXM_INTERNAL_FetchFragmentProgram(
	GXM_Renderer *renderer,
	MOJOSHADER_gxmShader *shader,
	MOJOSHADER_gxmShader *vertexShader
) {
	GXM_FragmentProgramEntry *entry;
	SceGxmBlendInfo blendInfo;
	SceGxmBlendInfo *blendInfoPtr;
	SceGxmShaderPatcherId id = MOJOSHADER_gxmGetPatcherId(shader);
	uint32_t blendHash = BlendStateHash(&renderer->blendState);
	SceGxmShaderPatcherId vertexId = MOJOSHADER_gxmGetPatcherId(vertexShader);
	SceGxmColorFormat outputFormat = renderer->currentColorAttachment
		? XNAToGXM_ColorFormat(renderer->currentColorAttachment->format)
		: XNAToGXM_ColorFormat(renderer->backbufferFormat);

	for (entry = renderer->fragmentPrograms; entry != NULL; entry = entry->next)
	{
		if (entry->shaderId == id &&
		    entry->vertexShaderId == vertexId &&
		    entry->blendHash == blendHash &&
		    entry->outputFormat == outputFormat)
		{
			return entry->program;
		}
	}

	memset(&blendInfo, 0, sizeof(blendInfo));
	blendInfo.colorMask = XNAToGXM_ColorMask(renderer->blendState.colorWriteEnable);
	if (BlendStateIsOpaque(&renderer->blendState))
	{
		blendInfo.colorFunc = SCE_GXM_BLEND_FUNC_NONE;
		blendInfo.alphaFunc = SCE_GXM_BLEND_FUNC_NONE;
	}
	else
	{
		blendInfo.colorFunc = XNAToGXM_BlendFunc(renderer->blendState.colorBlendFunction);
		blendInfo.alphaFunc = XNAToGXM_BlendFunc(renderer->blendState.alphaBlendFunction);
		blendInfo.colorSrc = XNAToGXM_BlendFactor(renderer->blendState.colorSourceBlend);
		blendInfo.colorDst = XNAToGXM_BlendFactor(renderer->blendState.colorDestinationBlend);
		blendInfo.alphaSrc = XNAToGXM_BlendFactor(renderer->blendState.alphaSourceBlend);
		blendInfo.alphaDst = XNAToGXM_BlendFactor(renderer->blendState.alphaDestinationBlend);
	}
	blendInfoPtr = &blendInfo;

	entry = (GXM_FragmentProgramEntry*) SDL_malloc(sizeof(GXM_FragmentProgramEntry));
	entry->shaderId = id;
	/* The patcher links interpolants against this vertex shader too. */
	entry->vertexShaderId = vertexId;
	entry->blendHash = blendHash;
	entry->outputFormat = outputFormat;
	entry->program = NULL;

	if (sceGxmShaderPatcherCreateFragmentProgram(
		renderer->patcher,
		id,
		SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
		SCE_GXM_MULTISAMPLE_NONE,
		blendInfoPtr,
		MOJOSHADER_gxmGetProgram(vertexShader),
		&entry->program
	) < 0) {
		FNA3D_LogError("GXM: sceGxmShaderPatcherCreateFragmentProgram failed");
		SDL_free(entry);
		return NULL;
	}

	entry->next = renderer->fragmentPrograms;
	renderer->fragmentPrograms = entry;
	return entry->program;
}

/* ----------------------------------------------------------- scene control */

/* Lazily gives a render-target texture its own depth surface. Returns 0 if it
 * could not be allocated. Tile-aligned, because the depth unit works in whole
 * 32x32 tiles and the stride is measured in samples, not bytes. */
/* Depth/stencil bytes, from whichever pool has room.
 *
 * MEASURED REASON THIS EXISTS. This was the one allocator in the driver with no
 * fallback: it asked GXM_MEM_LPDDR_RW and gave up on refusal, while the texture
 * path tries CDRAM then main RAM and render targets try phycont then CDRAM. On
 * hardware that ended a run at the moment a level was being built --
 *
 *     GXM: out of memory allocating a stencil buffer
 *       at Monocle.VirtualContent.CreateRenderTarget -> VirtualRenderTarget.Reload
 *       -> RenderTarget2D..ctor
 *
 * -- with CDRAM reporting 0K free and main RAM tight, while phycont, a pool this
 * path never asked, was not even consulted.
 *
 * Order matters. Main RAM first because it is where these have always lived and is
 * the largest; then phycont, which is uncached and separate from both other
 * budgets; then CDRAM. Every one of them is GPU-visible, which is all a depth
 * surface needs -- nothing but this driver's own priming ever touches it from the
 * CPU. */
static void* GXM_INTERNAL_AllocDepthBytes(size_t bytes, SceUID *outUid,
                                          const char *what)
{
	static const GXM_MemPool order[] = {
		GXM_MEM_LPDDR_RW,
		GXM_MEM_PHYCONT_NC_RW,
		GXM_MEM_CDRAM_RW
	};
	size_t i;

	for (i = 0; i < sizeof(order) / sizeof(order[0]); i += 1)
	{
		void *p = GXM_MemAlloc(
			order[i], bytes,
			(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ
			                           | SCE_GXM_MEMORY_ATTRIB_WRITE),
			outUid
		);
		if (p != NULL)
		{
			if (i != 0)
			{
				FNA3D_LogInfo(
					"GXM: %s (%u KiB) came from pool %d after main RAM refused it",
					what, (unsigned int) (bytes / 1024), (int) order[i]
				);
			}
			return p;
		}
	}
	return NULL;
}

/* Grow the shared scratch depth/stencil planes to hold `samples` samples.
 *
 * WHY ONE PLANE FOR EVERY DEPTH-LESS TARGET, AND WHY THAT IS SAFE.
 *
 * Celeste creates a lot of render targets and asks for depth on exactly two of
 * them (MountainModel's "mountain-a" and WaveDashPresentation's buffer), which
 * FNA gives real renderbuffers. Every other target -- the gameplay buffers, the
 * 1922x1082 "hud-target" and "wipe-target", the 1610x1000 journal pages, the
 * 1024x1024 light buffer -- is DepthFormat.None. GXM still needs a valid
 * depth/stencil surface bound (a disabled one faults the GPU; see
 * GXM_Texture.depthSurface), so the driver has to supply memory the game never
 * asked for and never reads.
 *
 * Giving each of those targets its own plane costs about 50 MiB of main RAM at
 * 5 bytes per pixel over the 32-aligned area -- 10.6 MiB for each of the two
 * 1922x1082 targets alone. That is what made the Overworld transition fail: the
 * partition was already exhausted, and binding "wipe-target" asked for another
 * 10.6 MiB.
 *
 * They can all share one plane, because:
 *
 *   1. Only one scene is ever open, and scenes on a single context execute in
 *      submission order, so two targets never use the plane at once.
 *   2. Nothing ever reads these planes. No pass samples depth; the memory exists
 *      only because the hardware insists on a destination.
 *   3. Nothing ever *writes* them either, which is what keeps the priming below
 *      valid for the life of the process. The two targets that do write depth
 *      have their own buffers, and this driver additionally suppresses depth
 *      writes and depth/stencil clears while the shared plane is bound -- both
 *      no-ops in XNA for a target with no depth buffer. So the plane holds its
 *      primed pattern forever.
 *
 * The plane is sized to the largest depth-less target seen, so a smaller target
 * is free and a larger one grows it once. A surface descriptor is per-texture
 * (the stride differs), but the memory behind every descriptor is this one
 * allocation.
 */
static uint8_t GXM_INTERNAL_EnsureScratchDepth(
	GXM_Renderer *renderer,
	size_t samples
) {
	void *depthData, *stencilData;
	SceUID depthUid, stencilUid;

	if (renderer->scratchSamples >= samples)
	{
		return 1;
	}

	/* The GPU may still be reading the planes this replaces. Growth happens a
	 * handful of times per process, so a full flush is the cheap and obviously
	 * correct way to know it is done. */
	if (renderer->scratchDepthUid > 0)
	{
		GXM_INTERNAL_Finish(renderer);
	}

	/* Release the old planes BEFORE allocating the new ones. Holding both would
	 * need old+new bytes free at once, and this runs precisely when the
	 * partition is tight -- the case the whole change exists to fix. If the new
	 * allocation then fails, scratchSamples is left at 0 and the next bind
	 * retries, which is the same recovery path as before. */
	if (renderer->scratchDepthUid > 0)
	{
		GXM_MemFree(renderer->scratchDepthUid);
		renderer->scratchDepthUid = 0;
		renderer->scratchDepthData = NULL;
	}
	if (renderer->scratchStencilUid > 0)
	{
		GXM_MemFree(renderer->scratchStencilUid);
		renderer->scratchStencilUid = 0;
		renderer->scratchStencilData = NULL;
	}
	renderer->scratchSamples = 0;
	/* Any descriptor built against the old planes is now stale. */
	renderer->scratchGen++;

	depthData = GXM_INTERNAL_AllocDepthBytes(
		samples * 4, &depthUid, "the shared depth plane"
	);
	if (depthData == NULL)
	{
		return 0;
	}

	/* A real stencil plane, and DF32M_S8 to match the backbuffer.
	 *
	 * Every scene force-stores its depth/stencil surface, and store -- like
	 * load -- has no per-aspect control: it writes both planes or neither. A
	 * DF32M surface with a NULL stencil pointer therefore has the GPU store
	 * stencil to address 0. That does not fault the way a fully disabled
	 * surface did; it silently abandons the whole tile store, so the scene
	 * accepts its draws, reports no error, and leaves the target's memory
	 * exactly as the CPU last left it. */
	stencilData = GXM_INTERNAL_AllocDepthBytes(
		samples, &stencilUid, "the shared stencil plane"
	);
	if (stencilData == NULL)
	{
		GXM_MemFree(depthUid);
		return 0;
	}

	/* Prime both planes with these exact patterns. Do not "clean this up" to
	 * far-depth/zero-stencil without re-testing render-to-texture on hardware.
	 *
	 * This is load-bearing and not yet explained. With 0xAA depth and 0x55
	 * stencil, rendering into a target works. Writing 1.0f (far) depth and 0x00
	 * stencil instead -- same byte range, same call site, nothing else changed
	 * -- makes every scene on the target store nothing at all: no colour, no
	 * depth, no stencil, and every GXM call still returns success. Verified by
	 * flipping just these two lines back and forth on hardware, three runs each
	 * way, fully deterministic.
	 *
	 * The best guess is GXM's per-tile store elision: a colour-only clear
	 * leaves depth/stencil force-load ENABLED, and with in-range depth that
	 * nothing subsequently writes, the tile may be judged unchanged and its
	 * store skipped -- taking the colour store with it. Out-of-range values
	 * (0xAA as a float is about -3e-13) would defeat that. That is a theory,
	 * not a finding; what is certain is the dependency.
	 *
	 * Sharing the plane does not weaken this: the pattern is written once here
	 * and nothing in the process ever overwrites it (see the header comment), so
	 * every target that binds the plane sees exactly the state that was tested.
	 * A scene does force-store its tiles back, but it stores the same values it
	 * force-loaded, because depth writes are suppressed while this is bound. */
	SDL_memset(depthData, 0xAA, samples * 4);
	SDL_memset(stencilData, 0x55, samples);

	renderer->scratchDepthData = depthData;
	renderer->scratchDepthUid = depthUid;
	renderer->scratchStencilData = stencilData;
	renderer->scratchStencilUid = stencilUid;
	renderer->scratchSamples = samples;

	FNA3D_LogInfo(
		"GXM: shared depth/stencil plane is now %u samples (%u KiB), "
		"serving every render target that asked for no depth",
		(unsigned int) samples,
		(unsigned int) ((samples * 5) / 1024)
	);
	return 1;
}

/* Point `target`'s depth surface descriptor at the shared scratch planes. */
static uint8_t GXM_INTERNAL_EnsureTargetDepth(
	GXM_Renderer *renderer,
	GXM_Texture *target
) {
	uint32_t alignedWidth, alignedHeight;
	size_t samples;

	if (target == NULL)
	{
		return 0;
	}

	/* The surface size, not the logical one: the GPU stores depth over the tiles
	 * it actually rasterises. A downscaled hires target needs a smaller plane. */
	alignedWidth = ((uint32_t) target->physWidth + (SCE_GXM_TILE_SIZEX - 1))
	               & ~(SCE_GXM_TILE_SIZEX - 1);
	alignedHeight = ((uint32_t) target->physHeight + (SCE_GXM_TILE_SIZEY - 1))
	                & ~(SCE_GXM_TILE_SIZEY - 1);
	samples = (size_t) alignedWidth * alignedHeight;

	if (!GXM_INTERNAL_EnsureScratchDepth(renderer, samples))
	{
		return 0;
	}

	/* Rebuild the descriptor when it has never been built, or when the planes
	 * moved underneath it. The descriptor is per-texture because the stride is:
	 * it is measured in samples and must match this target's aligned width. */
	if (target->depthGen != renderer->scratchGen)
	{
		if (sceGxmDepthStencilSurfaceInit(
			&target->depthSurface,
			SCE_GXM_DEPTH_STENCIL_FORMAT_DF32M_S8,
			SCE_GXM_DEPTH_STENCIL_SURFACE_TILED,
			(unsigned int) alignedWidth,
			renderer->scratchDepthData,
			renderer->scratchStencilData
		) < 0) {
			return 0;
		}
		target->depthGen = renderer->scratchGen;
	}
	return 1;
}

/* The pending clear belonging to whichever target is currently bound. */
static GXM_PendingClear* GXM_INTERNAL_PendingClear(GXM_Renderer *renderer)
{
	if (renderer->currentColorAttachment != NULL)
	{
		return &renderer->currentColorAttachment->pendingClear;
	}
	return &renderer->backbufferPendingClear;
}

/* Report a failing draw once per renderer.
 *
 * A draw that GXM rejects leaves nothing in the scene, and a scene with nothing
 * in it is never executed -- no colour store, no depth store, no error. That is
 * indistinguishable from a scene that rendered black unless the return code is
 * actually looked at. */
static void GXM_INTERNAL_CheckDraw(GXM_Renderer *renderer, int result)
{
	renderer->profDraws += 1;
	/* SPLITTING THE MANAGED TIME WITHOUT TOUCHING THE GAME.
	 *
	 * `other` (everything outside this driver) is the biggest slice of a gameplay
	 * frame at 24-60ms, but it is one undifferentiated number, and Mono's sampling
	 * profiler reports "no samples" during gameplay -- safepoint polls only happen
	 * when a suspend is pending, and steady-state play has none.
	 *
	 * No managed instrumentation is needed to split it, though: every draw call
	 * arrives during the game's Draw, so the gap between presenting a frame and the
	 * first draw of the next one IS the game's Update, and the rest is Draw. Two
	 * timestamps in the driver answer "is the cost logic or rendering", which is
	 * what decides whether patching game code is worth attempting at all. */
	if (GXM_INTERNAL_ProfileWanted() && renderer->profFirstDrawUs == 0)
	{
		renderer->profFirstDrawUs = (uint64_t) sceKernelGetProcessTimeWide();
	}
	if (result < 0 && !renderer->warnedDraw)
	{
		renderer->warnedDraw = 1;
		/* Warn, not error. FNA hooks FNA3D's error callback to a managed
		 * function that *throws*, and that exception unwinds out through this
		 * driver's own frames -- which for a call made under the device lock
		 * means the unlock is skipped and every other thread wedges on it.
		 * Anything reported from inside a frame is therefore a warning; the
		 * fatal ones all happen at device or resource creation, outside the
		 * lock, where FNA failing loudly is the right outcome. */
		FNA3D_LogWarn(
			"GXM: sceGxmDraw failed (0x%08X) on the %s (reported once)",
			(unsigned int) result,
			(renderer->currentColorAttachment != NULL) ? "render target"
			                                           : "backbuffer"
		);
	}
}

static void GXM_INTERNAL_BeginScene(GXM_Renderer *renderer)
{
	SceGxmDepthStencilSurface *depth;
	GXM_PendingClear *pending;

	if (renderer->sceneActive)
	{
		return;
	}
	renderer->passTimingStartUs = 0;
	if (GXM_INTERNAL_PassTimingWanted() && renderer->frameIndex > 0 &&
	    (renderer->frameIndex % 120) == 0)
	{
		if (renderer->passTimingFrame != renderer->frameIndex)
		{
			/* Separate the preceding frame's backlog from this frame's passes. */
			GXM_INTERNAL_Finish(renderer);
			renderer->passTimingFrame = renderer->frameIndex;
			renderer->passTimingIndex = 0;
		}
		renderer->passTimingDraws = renderer->profDraws;
		renderer->passTimingStartUs = (uint64_t) sceKernelGetProcessTimeWide();
	}

	depth = renderer->currentDepthSurface;
	pending = GXM_INTERNAL_PendingClear(renderer);

	/* Only touch the depth/stencil surface when it actually has memory. Forcing
	 * load or store on a disabled surface tells the GPU to read and write depth
	 * from a NULL pointer, which faults the GPU and takes the whole console down
	 * -- no error, no log, the system stops answering the network. That is what
	 * happened the first time a render target with no depth buffer was used. */
	if (depth != NULL && renderer->currentDepthEnabled &&
	    renderer->currentDepthIsScratch)
	{
		/* The shared scratch plane is never read and never written, so there is
		 * no reason for the GPU to load it or store it either -- and loading and
		 * storing it is expensive: 10.1 MiB each way for a 1922x1082 target, and
		 * about 40 MiB per frame across the frame's scenes, for depth values no
		 * pass consults. That is pure bandwidth on a device whose GPU this port
		 * has now measured to be the frame's limiting factor.
		 *
		 * THE PRIMED PATTERN IS PRESERVED EXACTLY, which is the only reason this
		 * is safe to try. With force-load disabled, a tile starts at the surface's
		 * *background* values instead of at whatever is in memory, so those are
		 * set to the same bit patterns the memory was primed with: 0xAAAAAAAA
		 * reinterpreted as a float (-3.0316488e-13) for depth, 0x55 for stencil.
		 * The tile therefore begins each scene holding precisely the values that
		 * were verified to work on hardware, and the unexplained dependency
		 * documented in GXM_INTERNAL_EnsureScratchDepth is not disturbed -- only
		 * the round trip to memory is removed. */
		union { uint32_t u; float f; } primedDepth;
		primedDepth.u = 0xAAAAAAAAu;

		sceGxmDepthStencilSurfaceSetBackgroundDepth(depth, primedDepth.f);
		sceGxmDepthStencilSurfaceSetBackgroundStencil(depth, 0x55);
		sceGxmDepthStencilSurfaceSetForceLoadMode(
			depth, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED
		);
		sceGxmDepthStencilSurfaceSetForceStoreMode(
			depth, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_DISABLED
		);
	}
	else if (depth != NULL && renderer->currentDepthEnabled)
	{
		/* Force-load off is what makes the background values take effect, and
		 * it covers depth and stencil together -- there is no per-aspect load
		 * control. So a clear of either aspect has to disable it, and the
		 * aspect that was NOT being cleared must have its background set to the
		 * value already in the buffer... which is not knowable. The honest
		 * approximation: clearing either aspect alone still disables load, and
		 * the uncleared aspect is reset to its identity (far depth / zero
		 * stencil). Celeste always clears depth and stencil together, so this
		 * path is not exercised by the game itself. */
		/* ...unless the shared scratch plane is bound. Disabling force-load and
		 * setting a background value makes the store write that value across
		 * every tile, which is exactly how the plane's primed pattern would be
		 * destroyed for every other target sharing it. XNA discards a
		 * depth/stencil clear aimed at a target with no depth buffer, so
		 * ignoring it here is both safe and faithful. */
		if ((pending->depth || pending->stencil) &&
		    !renderer->currentDepthIsScratch)
		{
			sceGxmDepthStencilSurfaceSetBackgroundDepth(
				depth, pending->depth ? pending->depthValue : 1.0f
			);
			sceGxmDepthStencilSurfaceSetBackgroundStencil(
				depth, pending->stencil ? pending->stencilValue : 0
			);
			sceGxmDepthStencilSurfaceSetForceLoadMode(
				depth, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_DISABLED
			);
			if (pending->depth != pending->stencil &&
			    !renderer->warnedPartialClear)
			{
				renderer->warnedPartialClear = 1;
				FNA3D_LogWarn(
					"GXM: a depth-only or stencil-only clear also resets the "
					"other aspect; GXM has no per-aspect load control "
					"(reported once)"
				);
			}
		}
		else
		{
			sceGxmDepthStencilSurfaceSetForceLoadMode(
				depth, SCE_GXM_DEPTH_STENCIL_FORCE_LOAD_ENABLED
			);
		}
		sceGxmDepthStencilSurfaceSetForceStoreMode(
			depth, SCE_GXM_DEPTH_STENCIL_FORCE_STORE_ENABLED
		);
	}


	/* Account for this scene before opening it. */
	{
		uint32_t *frameStamp;
		uint16_t *sceneCount;

		if (renderer->currentColorAttachment != NULL)
		{
			frameStamp = &renderer->currentColorAttachment->sceneFrame;
			sceneCount = &renderer->currentColorAttachment->sceneCount;
		}
		else
		{
			frameStamp = &renderer->backbufferSceneFrame;
			sceneCount = &renderer->backbufferSceneCount;
		}
		/* Lazy reset keyed on the frame counter, so no per-target list is
		 * needed to clear these at present time. */
		if (*frameStamp != renderer->frameIndex)
		{
			*frameStamp = renderer->frameIndex;
			*sceneCount = 0;
		}
		*sceneCount += 1;

		{
			/* A backbuffer scene covers the display; a render-target scene covers
			 * that target. Area is the allocated size rather than any smaller
			 * region actually drawn, which is the honest figure for a tiler: the
			 * store writes whole tiles regardless of what was drawn in them. */
			uint32_t w, h;
			const char *name;
			if (renderer->currentColorAttachment != NULL)
			{
				if (renderer->currentColorAttachment->width == 320 &&
				    renderer->currentColorAttachment->height == 180)
				{
					renderer->profSawLevelBuffer = 1;
					{
						extern void vita_autoinput_level_started(void) __attribute__((weak));
						(void) vita_autoinput_level_started;
						g_gxmPendingLevelStarted = 1;   /* run after the swap, unlocked */
					}
				}
				/* PHYSICAL, not logical. hires-half renders an oversized target
				 * into a smaller surface, and it is the surface the GPU rasterises
				 * and stores -- so the logical size would overstate the cost of
				 * exactly the targets this is meant to indict. */
				w = (uint32_t) renderer->currentColorAttachment->physWidth;
				h = (uint32_t) renderer->currentColorAttachment->physHeight;
				name = "target";
			}
			else
			{
				w = GXM_DISPLAY_WIDTH;
				h = GXM_DISPLAY_HEIGHT;
				name = "backbuffer";
			}
			renderer->profScenePixels += (uint64_t) w * h;
			if ((w * h) > renderer->profBigScenePixels)
			{
				renderer->profBigScenePixels = w * h;
				renderer->profBigSceneName = name;
			}
		}

		/* The first frames, and then one frame every two seconds: enough to see
		 * what a steady-state frame is made of without filling the log. */
		if (renderer->frameIndex <= (GXM_DISPLAY_MAX_PENDING + 4) ||
		    (GXM_INTERNAL_TraceWanted() && (renderer->frameIndex % 120) == 0))
		{
			FNA3D_LogInfo(
				"GXM: frame %u scene %u on %s",
				(unsigned int) renderer->frameIndex,
				(unsigned int) *sceneCount,
				(renderer->currentColorAttachment != NULL) ? "render target"
				                                           : "backbuffer"
			);
		}

		{
			/* REFUSE rather than corrupt.
			 *
			 * Exceeding the scenesPerFrame a target was created with makes GXM
			 * write past its own internal structures, which corrupts GPU state and
			 * hangs the whole console until it is physically power-cycled. This
			 * used to warn and then open the scene anyway, i.e. detect the problem
			 * and cause it. Dropping the pass instead costs a visual glitch on one
			 * frame, which is a strictly better failure and is what makes it safe
			 * to give large targets a lower limit at all. */
			uint32_t limit = (renderer->currentColorAttachment != NULL)
				? renderer->currentColorAttachment->scenesPerFrame
				: GXM_SCENES_PER_FRAME;

			if (*sceneCount > limit)
			{
				if (!renderer->warnedSceneRefused)
				{
					renderer->warnedSceneRefused = 1;
					FNA3D_LogWarn(
						"GXM: refusing scene %u this frame on a %dx%d target "
						"created for %u; opening it would corrupt GPU state. The "
						"pass is dropped (reported once).",
						(unsigned int) *sceneCount,
						(renderer->currentColorAttachment != NULL)
							? (int) renderer->currentColorAttachment->width
							: GXM_DISPLAY_WIDTH,
						(renderer->currentColorAttachment != NULL)
							? (int) renderer->currentColorAttachment->height
							: GXM_DISPLAY_HEIGHT,
						(unsigned int) limit
					);
				}
				*sceneCount -= 1;      /* it never opened */
				return;
			}
		}

	}

	{
		/* Express render-target ordering to the GPU instead of to the CPU. See
		 * GXM_Renderer.offscreenProduced for the measurement that motivated this. */
		/* NO DEPENDENCY FLAGS. They cannot express what this driver needs, and
		 * two hardware runs establishing that are recorded in docs/mono-port.md.
		 * In short: sceGxmBeginScene returns SCE_GXM_ERROR_INVALID_POINTER
		 * (0x805B0004) for every shape of "wait for a dependency set by a scene
		 * that rendered into a DIFFERENT surface" -- with one shared object, with
		 * two ping-ponged, and with the same object in both slots. The consistent
		 * reading is that a scene's sync object must belong to a surface that
		 * scene itself renders into, so the flags order writes to one surface and
		 * cannot order one surface against another.
		 *
		 * Cross-target ordering therefore rests on submission order, which is
		 * what the hardware evidence supports: a captured title-screen frame
		 * composed correctly while three scenes a frame were being rejected and
		 * silently retried without any wait at all. If artefacts ever do appear,
		 * ux0:data/Celeste/safe-composite.txt restores a CPU wait before the
		 * composite pass without a rebuild. */
		unsigned int sceneFlags = 0;
		SceGxmSyncObject *vertexSync = NULL;
		SceGxmSyncObject *fragmentSync = renderer->currentFragmentSync;
		uint8_t outstanding = renderer->offscreenProduced;
		int beginResult;

		renderer->offscreenProducing = 0;
		if (renderer->currentColorAttachment != NULL)
		{
			renderer->offscreenProducing = 1;
		}
		else if (outstanding && GXM_INTERNAL_SafeComposite())
		{
			/* Opt-in belt and braces before the composite pass. Costs about 80ms
			 * a frame, because by then nearly all of the frame's GPU work is
			 * outstanding. */
			GXM_INTERNAL_Finish(renderer);
			renderer->offscreenProduced = 0;
		}

		beginResult = sceGxmBeginScene(
			renderer->context,
			sceneFlags,
			renderer->currentTarget,
			NULL,
			vertexSync,
			fragmentSync,
			renderer->currentColorSurface,
			renderer->currentDepthSurface
		);
		if (beginResult < 0)
		{
			/* Say which combination was rejected. "failed" alone cost a run:
			 * the flags and sync slots are the only interesting variables here. */
			renderer->profSceneFails += 1;
			if (!renderer->warnedBeginScene)
			{
				renderer->warnedBeginScene = 1;
				FNA3D_LogWarn(
					"GXM: sceGxmBeginScene failed (0x%08X) on the %s, "
					"flags=0x%X vertexSync=%d fragmentSync=%s (reported once)",
					(unsigned int) beginResult,
					(renderer->currentColorAttachment != NULL) ? "render target"
					                                          : "backbuffer",
					(unsigned int) sceneFlags,
					(int) outstanding,
					(renderer->currentColorAttachment != NULL) ? "offscreen"
					                                          : "display"
				);
			}
			renderer->offscreenProducing = 0;
			return;
		}
	}

	renderer->sceneActive = 1;
	renderer->profScenes += 1;

	/* Scene state does not persist across scenes, so re-apply everything the
	 * context tracks rather than what is baked into programs. */
	GXM_INTERNAL_ApplyViewport(renderer);

	if (renderer->rasterizerState.scissorTestEnable)
	{
		GXM_INTERNAL_ApplyScissor(renderer);
	}
	else
	{
		sceGxmSetRegionClip(
			renderer->context, SCE_GXM_REGION_CLIP_NONE,
			0, 0,
			(unsigned int) renderer->currentWidth - 1,
			(unsigned int) renderer->currentHeight - 1
		);
	}

	sceGxmSetCullMode(renderer->context, XNAToGXM_CullMode(renderer->rasterizerState.cullMode));
	sceGxmSetFrontDepthFunc(
		renderer->context,
		(renderer->depthStencilState.depthBufferEnable &&
		 !GXM_INTERNAL_DepthIsAbsent(renderer))
			? XNAToGXM_DepthFunc(renderer->depthStencilState.depthBufferFunction)
			: SCE_GXM_DEPTH_FUNC_ALWAYS
	);
	/* A target that asked for DepthFormat.None has no depth buffer in XNA, so a
	 * depth write to it is a no-op there. Here it would land in the plane shared
	 * with every other depth-less target, whose primed contents are load-bearing
	 * (see GXM_INTERNAL_EnsureScratchDepth). Suppressing it matches XNA and keeps
	 * the plane pristine. */
	sceGxmSetFrontDepthWriteEnable(
		renderer->context,
		(renderer->depthStencilState.depthBufferWriteEnable &&
		 !renderer->currentDepthIsScratch)
			? SCE_GXM_DEPTH_WRITE_ENABLED
			: SCE_GXM_DEPTH_WRITE_DISABLED
	);
	/* Say so if the game ever actually wanted a depth write on a target that has
	 * no depth buffer. XNA drops it too, so this is not a behaviour change -- but
	 * it would mean some pass expects depth testing to work here, and the shared
	 * plane's whole safety argument rests on that never happening. */
	if (renderer->depthStencilState.depthBufferWriteEnable &&
	    renderer->currentDepthIsScratch &&
	    !renderer->warnedScratchDepthWrite)
	{
		renderer->warnedScratchDepthWrite = 1;
		FNA3D_LogWarn(
			"GXM: a pass enabled depth writes while bound to a %dx%d render "
			"target created with DepthFormat.None; dropped, as XNA does "
			"(reported once)",
			(int) renderer->currentWidth,
			(int) renderer->currentHeight
		);
	}

	/* None of the context state survives across scenes, so everything the
	 * driver tracks has to be replayed -- not just depth and culling. A setter
	 * that early-returned because the value was unchanged, while the scene that
	 * would have applied it has since ended, would otherwise lose it silently. */
	sceGxmSetFrontPolygonMode(
		renderer->context,
		(renderer->rasterizerState.fillMode == FNA3D_FILLMODE_WIREFRAME)
			? SCE_GXM_POLYGON_MODE_TRIANGLE_LINE
			: SCE_GXM_POLYGON_MODE_TRIANGLE_FILL
	);
	sceGxmSetFrontDepthBias(
		renderer->context,
		(int) renderer->rasterizerState.slopeScaleDepthBias,
		(int) (renderer->rasterizerState.depthBias * 65535.0f)
	);
	GXM_INTERNAL_ApplyStencilState(renderer);

	/* Depth and stencil were handled by the background values above; colour
	 * needs the quad, drawn before anything else in the scene. */
	if (pending->color)
	{
		GXM_INTERNAL_DrawClearQuad(
			renderer, FNA3D_CLEAROPTIONS_TARGET,
			&pending->colorValue, pending->depthValue,
			(int32_t) pending->stencilValue
		);
	}
	pending->color = 0;
	pending->depth = 0;
	pending->stencil = 0;
}

static void GXM_INTERNAL_EndScene(GXM_Renderer *renderer)
{
	if (!renderer->sceneActive)
	{
		return;
	}
	if (renderer->frameIndex <= (GXM_DISPLAY_MAX_PENDING + 4) ||
	    (GXM_INTERNAL_TraceWanted() && (renderer->frameIndex % 120) == 0))
	{
		FNA3D_LogInfo(
			"GXM: ending %s scene with %u draws",
			(renderer->currentColorAttachment != NULL) ? "render target"
			                                           : "backbuffer",
			(unsigned int) gxmDrawsThisScene
		);
	}
	gxmDrawsThisScene = 0;
	{
		/* A failed EndScene stores nothing, which looks exactly like a scene
		 * that rendered black. Two bugs in this driver have already hidden
		 * behind a discarded GXM return code. */
		uint64_t endStartUs = renderer->passTimingStartUs
			? (uint64_t) sceKernelGetProcessTimeWide() : 0;
		int endResult = sceGxmEndScene(renderer->context, NULL, NULL);
		if (endResult < 0 && !renderer->warnedEndScene)
		{
			renderer->warnedEndScene = 1;
			FNA3D_LogWarn(
				"GXM: sceGxmEndScene failed (0x%08X) on the %s (reported once)",
				(unsigned int) endResult,
				(renderer->currentColorAttachment != NULL) ? "render target"
				                                           : "backbuffer"
			);
		}
		if (endStartUs != 0 && endResult >= 0)
		{
			GXM_Texture *target = renderer->currentColorAttachment;
			GXM_INTERNAL_Finish(renderer);
			uint64_t finishedUs = (uint64_t) sceKernelGetProcessTimeWide();
			FNA3D_LogInfo(
				"GXM: pass-timing f%u pass%u %s %dx%d draws=%u submit=%uus end+wait=%uus",
				(unsigned int) renderer->frameIndex,
				(unsigned int) ++renderer->passTimingIndex,
				target ? (target->effectName ? target->effectName : "?") : "backbuffer",
				(int) renderer->currentWidth, (int) renderer->currentHeight,
				(unsigned int) (renderer->profDraws - renderer->passTimingDraws),
				(unsigned int) (endStartUs - renderer->passTimingStartUs),
				(unsigned int) (finishedUs - endStartUs)
			);
		}
		renderer->passTimingStartUs = 0;
	}
	if (renderer->offscreenProducing)
	{
		/* This scene's fragment work is queued, not done. Anything that samples
		 * the target must wait for it -- on the GPU, via the dependency set in
		 * BeginScene. */
		renderer->offscreenProduced = 1;
		renderer->offscreenProducing = 0;
	}
	renderer->sceneActive = 0;
	renderer->boundVertexProgram = NULL;
	renderer->boundFragmentProgram = NULL;
}

/* ------------------------------------------------------------------ clears */

static void GXM_INTERNAL_DrawClearQuad(
	GXM_Renderer *renderer,
	FNA3D_ClearOptions options,
	FNA3D_Vec4 *color,
	float depth,
	int32_t stencil
) {
	void *uniformBuffer;
	float clearColor[4];

	if (GXM_INTERNAL_DepthIsAbsent(renderer))
	{
		options &= ~(FNA3D_CLEAROPTIONS_DEPTHBUFFER | FNA3D_CLEAROPTIONS_STENCIL);
		if (options == 0)
		{
			return;
		}
	}

	if (renderer->clearVertexProgram == NULL || renderer->clearFragmentProgram == NULL)
	{
		/* Reported once at device creation; drawing without them would just
		 * scribble whatever program was last bound. */
		return;
	}

	sceGxmSetVertexProgram(renderer->context, renderer->clearVertexProgram);
	sceGxmSetFragmentProgram(renderer->context, renderer->clearFragmentProgram);
	renderer->boundVertexProgram = NULL;
	renderer->boundFragmentProgram = NULL;

	clearColor[0] = (options & FNA3D_CLEAROPTIONS_TARGET) && color ? color->x : 0.0f;
	clearColor[1] = (options & FNA3D_CLEAROPTIONS_TARGET) && color ? color->y : 0.0f;
	clearColor[2] = (options & FNA3D_CLEAROPTIONS_TARGET) && color ? color->z : 0.0f;
	clearColor[3] = (options & FNA3D_CLEAROPTIONS_TARGET) && color ? color->w : 0.0f;

	/* Both uniforms are in the vertex program, so one reservation covers them. */
	{
		int reserveResult = sceGxmReserveVertexDefaultUniformBuffer(
			renderer->context, &uniformBuffer
		);
		if (reserveResult == 0)
		{
			sceGxmSetUniformDataF(uniformBuffer, renderer->clearColorParam, 0, 4, clearColor);
			sceGxmSetUniformDataF(uniformBuffer, renderer->clearDepthParam, 0, 1, &depth);
		}
		if (reserveResult != 0 && !renderer->warnedClearUniform)
		{
			renderer->warnedClearUniform = 1;
			FNA3D_LogWarn(
				"GXM: could not reserve the clear quad's uniform buffer"
				" (0x%08X); the quad's depth would be garbage (reported once)",
				(unsigned int) reserveResult
			);
		}
	}

	/* The quad must cover everything regardless of the game's current state. */
	sceGxmSetRegionClip(
		renderer->context, SCE_GXM_REGION_CLIP_NONE,
		0, 0,
		(unsigned int) renderer->currentWidth - 1,
		(unsigned int) renderer->currentHeight - 1
	);
	/* The quad's vertices are already in clip space, but the viewport
	 * transform still has to run: disabling it makes GXM consume the
	 * post-divide position as screen coordinates, so a [-1,1] quad would cover
	 * a sub-pixel sliver at the origin and the clear would paint nothing.
	 * Override the viewport to cover the whole surface instead, with z passed
	 * through unscaled so the clear depth reaches the depth buffer verbatim. */
	sceGxmSetViewport(
		renderer->context,
		(float) renderer->currentWidth * 0.5f,
		(float) renderer->currentWidth * 0.5f,
		(float) renderer->currentHeight * 0.5f,
		(float) renderer->currentHeight * -0.5f,
		0.0f,
		1.0f
	);
	sceGxmSetCullMode(renderer->context, SCE_GXM_CULL_NONE);

	sceGxmSetFrontDepthFunc(renderer->context, SCE_GXM_DEPTH_FUNC_ALWAYS);
	sceGxmSetFrontDepthWriteEnable(
		renderer->context,
		((options & FNA3D_CLEAROPTIONS_DEPTHBUFFER) &&
		 !renderer->currentDepthIsScratch)
			? SCE_GXM_DEPTH_WRITE_ENABLED
			: SCE_GXM_DEPTH_WRITE_DISABLED
	);

	if (options & FNA3D_CLEAROPTIONS_STENCIL)
	{
		sceGxmSetFrontStencilRef(renderer->context, (unsigned int) stencil);
		sceGxmSetFrontStencilFunc(
			renderer->context,
			SCE_GXM_STENCIL_FUNC_ALWAYS,
			SCE_GXM_STENCIL_OP_REPLACE,
			SCE_GXM_STENCIL_OP_REPLACE,
			SCE_GXM_STENCIL_OP_REPLACE,
			0xFF,
			0xFF
		);
	}

	sceGxmSetVertexStream(renderer->context, 0, renderer->clearVertices);
	gxmDrawsThisScene += 1;
	GXM_INTERNAL_CheckDraw(renderer, sceGxmDraw(
		renderer->context,
		SCE_GXM_PRIMITIVE_TRIANGLE_STRIP,
		SCE_GXM_INDEX_FORMAT_U16,
		renderer->clearIndices,
		4
	));

	/* Put back what the game asked for. The viewport must be re-issued in
	 * full, not just re-enabled, because the clear overwrote offset and scale. */
	GXM_INTERNAL_ApplyViewport(renderer);
	sceGxmSetCullMode(renderer->context, XNAToGXM_CullMode(renderer->rasterizerState.cullMode));
	sceGxmSetFrontDepthFunc(
		renderer->context,
		(renderer->depthStencilState.depthBufferEnable &&
		 !GXM_INTERNAL_DepthIsAbsent(renderer))
			? XNAToGXM_DepthFunc(renderer->depthStencilState.depthBufferFunction)
			: SCE_GXM_DEPTH_FUNC_ALWAYS
	);
	/* A target that asked for DepthFormat.None has no depth buffer in XNA, so a
	 * depth write to it is a no-op there. Here it would land in the plane shared
	 * with every other depth-less target, whose primed contents are load-bearing
	 * (see GXM_INTERNAL_EnsureScratchDepth). Suppressing it matches XNA and keeps
	 * the plane pristine. */
	sceGxmSetFrontDepthWriteEnable(
		renderer->context,
		(renderer->depthStencilState.depthBufferWriteEnable &&
		 !renderer->currentDepthIsScratch)
			? SCE_GXM_DEPTH_WRITE_ENABLED
			: SCE_GXM_DEPTH_WRITE_DISABLED
	);
	if (renderer->rasterizerState.scissorTestEnable)
	{
		GXM_INTERNAL_ApplyScissor(renderer);
	}
	/* The stencil clear above replaced the compare/op state with
	 * ALWAYS/REPLACE and a write mask of 0xFF; leaving that behind would apply
	 * it to every subsequent draw in the scene. */
	if (options & FNA3D_CLEAROPTIONS_STENCIL)
	{
		GXM_INTERNAL_ApplyStencilState(renderer);
	}
}

static void GXM_UNLOCKED_Clear(
	FNA3D_Renderer *driverData,
	FNA3D_ClearOptions options,
	FNA3D_Vec4 *color,
	float depth,
	int32_t stencil
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_PendingClear *pending = GXM_INTERNAL_PendingClear(renderer);

	if (GXM_INTERNAL_Tracing(renderer))
	{
		FNA3D_LogInfo(
			"GXM: trace f%u clear opts=0x%X rgba=%d,%d,%d,%d depth=%d%%"
			" on %s %dx%d%s",
			(unsigned int) renderer->frameIndex, (unsigned int) options,
			color ? (int) (color->x * 255.0f) : -1,
			color ? (int) (color->y * 255.0f) : -1,
			color ? (int) (color->z * 255.0f) : -1,
			color ? (int) (color->w * 255.0f) : -1,
			(int) (depth * 100.0f),
			renderer->currentColorAttachment != NULL ? "target" : "backbuffer",
			(int) renderer->currentWidth, (int) renderer->currentHeight,
			renderer->sceneActive ? " (mid-scene)" : ""
		);
	}

	if (!renderer->sceneActive)
	{
		/* Record and return. The scene that the next draw (or the present)
		 * opens will apply this -- see GXM_PendingClear for why opening a
		 * scene here is what faulted the GPU. */
		if (options & FNA3D_CLEAROPTIONS_TARGET)
		{
			pending->color = 1;
			pending->colorValue = color ? *color
			                            : (FNA3D_Vec4) { 0.0f, 0.0f, 0.0f, 0.0f };
		}
		if (options & FNA3D_CLEAROPTIONS_DEPTHBUFFER)
		{
			pending->depth = 1;
			pending->depthValue = depth;
		}
		if (options & FNA3D_CLEAROPTIONS_STENCIL)
		{
			pending->stencil = 1;
			pending->stencilValue = (uint8_t) stencil;
		}
		return;
	}

	/* Mid-scene: the surface already has content this scene produced, so the
	 * only way to clear it is to draw over it. */
	GXM_INTERNAL_DrawClearQuad(renderer, options, color, depth, stencil);
}

/* ------------------------------------------------------- frame capture ---- */

/* Write the presented frame to a BMP, once, when asked.
 *
 * Verifying that the port *renders correctly* needs pixels, not log lines, and
 * the emulator's own surface dumping produced nothing here. Doing it in the
 * driver works on both the emulator and the hardware, sees the real game's
 * frames rather than a test's, and costs nothing when the trigger file is absent.
 *
 * Triggered by the presence of ux0:data/Celeste/capture.txt containing a frame
 * number, so a capture can be requested between runs without a rebuild -- the
 * same idea as the smoketest's test-mode file.
 */
#define GXM_CAPTURE_REQUEST "ux0:data/Celeste/capture.txt"
#define GXM_CAPTURE_OUTPUT  "ux0:data/Celeste/frame.bmp"

static void GXM_INTERNAL_WriteBmp(const char *path, const uint8_t *rgba, int w, int h)
{
	SceUID fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
	uint8_t header[54];
	uint32_t rowBytes = (uint32_t) (w * 3);
	uint32_t pad = (4 - (rowBytes % 4)) % 4;
	uint32_t imageBytes = (rowBytes + pad) * (uint32_t) h;
	uint32_t fileBytes = 54 + imageBytes;
	uint8_t *row;
	int x, y;

	if (fd < 0) return;

	SDL_memset(header, 0, sizeof(header));
	header[0] = 'B'; header[1] = 'M';
	SDL_memcpy(header + 2, &fileBytes, 4);
	header[10] = 54;
	header[14] = 40;
	SDL_memcpy(header + 18, &w, 4);
	SDL_memcpy(header + 22, &h, 4);
	header[26] = 1;                 /* planes */
	header[28] = 24;                /* bits per pixel */
	SDL_memcpy(header + 34, &imageBytes, 4);
	sceIoWrite(fd, header, sizeof(header));

	row = (uint8_t *) SDL_malloc(rowBytes + pad);
	if (row == NULL) { sceIoClose(fd); return; }
	SDL_memset(row, 0, rowBytes + pad);

	for (y = h - 1; y >= 0; y -= 1)     /* BMP rows run bottom-up */
	{
		const uint8_t *src = rgba + ((size_t) y * w * 4);
		for (x = 0; x < w; x += 1)
		{
			row[(x * 3) + 0] = src[(x * 4) + 2];   /* B */
			row[(x * 3) + 1] = src[(x * 4) + 1];   /* G */
			row[(x * 3) + 2] = src[(x * 4) + 0];   /* R */
		}
		sceIoWrite(fd, row, rowBytes + pad);
	}
	SDL_free(row);
	sceIoClose(fd);
}

/* The frame to capture, or 0 for none. Read once. */
/* The frame index the driver is on, for the on-demand capture trigger. */
static GXM_Renderer *g_captureRenderer;

uint32_t GXM_INTERNAL_CurrentFrameIndex(void)
{
	return g_captureRenderer ? (uint32_t) g_captureRenderer->frameIndex : 0u;
}

static uint32_t GXM_INTERNAL_CaptureFrame(void)
{
	static int loaded = 0;
	static uint32_t frame = 0;
	static uint32_t lastPoll = 0;
	static uint32_t pollTick = 0;

#ifdef CV_GXM_CAPTURE_REPEAT
	/* The isolated audio route captures several chapters in one process. */
	if (frame != 0 && (int32_t) (GXM_INTERNAL_CurrentFrameIndex() - frame) > 0)
	{
		frame = 0;
	}
#endif

	/* A frame NUMBER, read once, is only usable when the interesting frame index is
	 * known in advance -- fine for "frame 300 of startup", useless for "whatever is on
	 * screen when a textbox is open".
	 *
	 * So the marker is also polled, about twice a second, and the word `now` means
	 * capture the next frame. Celeste's textboxes wait for a button press, so an
	 * on-screen dialogue stays put long enough to ask for it and get it -- which is
	 * how a rendering bug that only appears in dialogue can be looked at directly
	 * rather than described over a wire.
	 *
	 * Polling costs one sceIoOpen every ~30 frames and only while the file exists;
	 * the open fails cheaply when it does not. */
	if (!loaded)
	{
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen(GXM_CAPTURE_REQUEST, SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			char buf[16];
			int n = sceIoRead(fd, buf, sizeof(buf) - 1);
			sceIoClose(fd);
			if (n > 0)
			{
				buf[n] = '\0';
				frame = (uint32_t) SDL_atoi(buf);
			}
		}
	}

	if (frame == 0 && (++pollTick % 30) == 0)
	{
		SceUID fd = sceIoOpen(GXM_CAPTURE_REQUEST, SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			char buf[16];
			int n = sceIoRead(fd, buf, sizeof(buf) - 1);
			sceIoClose(fd);
			if (n > 0)
			{
				buf[n] = '\0';
				if (buf[0] == 'n' && buf[1] == 'o' && buf[2] == 'w')
				{
					/* Capture whatever is on screen next frame, once. */
					extern uint32_t GXM_INTERNAL_CurrentFrameIndex(void);
					lastPoll = GXM_INTERNAL_CurrentFrameIndex() + 1;
					frame = lastPoll;
					sceIoRemove(GXM_CAPTURE_REQUEST);
				}
			}
		}
	}
	return frame;
}

/* ----------------------------------------------------------------- present */

#define GXM_PROF_SLOTS 48
static const char *g_profNames[GXM_PROF_SLOTS];
static uint64_t    g_profUs[GXM_PROF_SLOTS];
static uint32_t    g_profCalls[GXM_PROF_SLOTS];

static void GXM_INTERNAL_ProfCharge(const char *name, uint64_t us)
{
	int i;
	if (!GXM_INTERNAL_ProfileWanted())
	{
		return;
	}
	for (i = 0; i < GXM_PROF_SLOTS; i += 1)
	{
		if (g_profNames[i] == name)
		{
			break;
		}
		if (g_profNames[i] == NULL)
		{
			g_profNames[i] = name;
			break;
		}
	}
	if (i < GXM_PROF_SLOTS)
	{
		g_profUs[i] += us;
		g_profCalls[i] += 1;
	}
}

static void GXM_UNLOCKED_SwapBuffers(
	FNA3D_Renderer *driverData,
	FNA3D_Rect *sourceRectangle,
	FNA3D_Rect *destinationRectangle,
	void *overrideWindowHandle
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_DisplayCallbackData callbackData;

	/* FNA uses these to letterbox on desktop. The Vita panel is fixed at
	 * 960x544 and FNA has already scaled into the backbuffer, so they are
	 * intentionally ignored here. */
	(void) sourceRectangle;
	(void) destinationRectangle;
	(void) overrideWindowHandle;

	/* Anything still rendering to a target has to be flushed before present. */
	if (renderer->renderTargetBound)
	{
		GXM_UNLOCKED_SetRenderTargets(driverData, NULL, 0, NULL, FNA3D_DEPTHFORMAT_NONE, 0);
	}

	GXM_INTERNAL_TraceMemory(renderer);

	/* A frame that only cleared and drew nothing still has to produce that
	 * clear, and the display queue needs a scene to have rendered into this
	 * buffer before it will flip to it. */
	if (!renderer->sceneActive && renderer->backbufferPendingClear.color)
	{
		GXM_INTERNAL_BeginScene(renderer);
	}
	{
		int profile = GXM_INTERNAL_ProfileWanted();
		uint64_t t0_ = profile ? (uint64_t) sceKernelGetProcessTimeWide() : 0;
		GXM_INTERNAL_EndScene(renderer);
		if (profile)
		{
			GXM_INTERNAL_ProfCharge("~EndScene",
			                        (uint64_t) sceKernelGetProcessTimeWide() - t0_);
		}
	}

	{
		uint32_t want = GXM_INTERNAL_CaptureFrame();
		if (want != 0 && renderer->frameIndex == want)
		{
			/* The GPU must have finished writing this buffer before it is read
			 * from the CPU; the scene above is only queued. */
			GXM_INTERNAL_Finish(renderer);
			GXM_INTERNAL_WriteBmp(
				GXM_CAPTURE_OUTPUT,
				(const uint8_t*) renderer->displayBuffers[renderer->backBufferIndex].address,
				GXM_DISPLAY_WIDTH, GXM_DISPLAY_HEIGHT
			);
			/* Report all three display buffers: if the captured one is black
			 * but another is not, the capture is reading the wrong buffer
			 * rather than the game failing to draw. */
			{
				int b;
				for (b = 0; b < GXM_DISPLAY_BUFFER_COUNT; b += 1)
				{
					const uint32_t *px =
						(const uint32_t*) renderer->displayBuffers[b].address;
					FNA3D_LogInfo(
						"GXM: display buffer %d%s: first px 0x%08X, centre 0x%08X",
						b, b == renderer->backBufferIndex ? " (captured)" : "",
						(unsigned int) px[0],
						(unsigned int) px[(GXM_DISPLAY_HEIGHT / 2) *
						                  GXM_DISPLAY_STRIDE + GXM_DISPLAY_WIDTH / 2]
					);
				}
			}
			FNA3D_LogInfo("GXM: captured frame %u to " GXM_CAPTURE_OUTPUT,
			              (unsigned int) want);
		}
	}

	/* The runtime's per-frame game-thread callbacks (the settings tick, which
	 * also installs and self-checks the port's hooks; autoinput; the timing
	 * report) run from GXM_INTERNAL_RunGameThreadHooks, after the swap has
	 * released the device lock -- see there. */

	callbackData.address = renderer->displayBuffers[renderer->backBufferIndex].address;
	callbackData.vsync = renderer->vsync;

	{
		int profile = GXM_INTERNAL_ProfileWanted();
		uint64_t swapT0 = profile ? (uint64_t) sceKernelGetProcessTimeWide() : 0;
		sceGxmPadHeartbeat(
			&renderer->displayBuffers[renderer->backBufferIndex].surface,
			renderer->displayBuffers[renderer->backBufferIndex].sync
		);
		sceGxmDisplayQueueAddEntry(
			renderer->displayBuffers[renderer->frontBufferIndex].sync,
			renderer->displayBuffers[renderer->backBufferIndex].sync,
			&callbackData
		);
		if (profile)
		{
			renderer->profSwapUs +=
				(uint64_t) sceKernelGetProcessTimeWide() - swapT0;
		}
	}

	/* sceGxmDisplayQueueAddEntry blocks until at most GXM_DISPLAY_MAX_PENDING
	 * frames are outstanding, so incrementing here is what makes the
	 * "frameIndex - slotFrame > MAX_PENDING means the GPU is done" test sound. */
	renderer->frameIndex += 1;

	renderer->frontBufferIndex = renderer->backBufferIndex;
	renderer->backBufferIndex =
		(renderer->backBufferIndex + 1) % GXM_DISPLAY_BUFFER_COUNT;

	/* Point the next frame at the new back buffer. */
	renderer->currentColorSurface =
		&renderer->displayBuffers[renderer->backBufferIndex].surface;
	renderer->currentFragmentSync =
		renderer->displayBuffers[renderer->backBufferIndex].sync;

	/* Close out the frame and, once a second, say where its time went.
	 *
	 * "finish" is the CPU blocked in sceGxmFinish -- the driver waiting for a
	 * pipeline it has just drained. "swap" is the CPU blocked presenting, which
	 * is the honest cost of vsync and is not a problem. Whatever is left over is
	 * the CPU doing its own work: the game, Mono, and this driver. */
	{
		uint64_t now = (uint64_t) sceKernelGetProcessTimeWide();
		if (renderer->profFrameStartUs != 0)
		{
			renderer->profFrameUs += now - renderer->profFrameStartUs;
			renderer->profFrames += 1;
			if (renderer->profFirstDrawUs != 0)
			{
				renderer->profUpdateUs +=
					renderer->profFirstDrawUs - renderer->profFrameStartUs;
				renderer->profDrawUs += now - renderer->profFirstDrawUs;
			}
		}
		renderer->profFrameStartUs = now;
		renderer->profFirstDrawUs = 0;
		if (renderer->profWindowStartUs == 0)
		{
			renderer->profWindowStartUs = now;
		}
		else if (now - renderer->profWindowStartUs >= 2000000
		         && renderer->profFrames > 0
		         && !GXM_INTERNAL_ProfileWanted())
		{
			/* Profiling off: close the window without writing anything, so the
			 * accumulators do not drift and no log I/O is paid. */
			int slot;
			renderer->profWindowStartUs = now;
			renderer->profFinishUs = 0;
			renderer->profSwapUs = 0;
			renderer->profUploadUs = 0;
			renderer->profUploadBytes = 0;
			renderer->profUploadCalls = 0;
			renderer->profUpdateUs = 0;
			renderer->profDrawUs = 0;
			renderer->profDriverUs = 0;
			renderer->profFrameUs = 0;
			renderer->profFinishCount = 0;
			renderer->profDraws = 0;
			renderer->profScenes = 0;
			renderer->profScenePixels = 0;
			renderer->profRedundantBinds = 0;
			renderer->profSawLevelBuffer = 0;
			renderer->profBigScenePixels = 0;
			renderer->profBigSceneName = NULL;
			renderer->profFrames = 0;
			for (slot = 0; slot < GXM_PROF_SLOTS; slot += 1)
			{
				g_profUs[slot] = 0;
				g_profCalls[slot] = 0;
			}
		}
		else if (now - renderer->profWindowStartUs >= 2000000
		         && renderer->profFrames > 0)
		{
			uint64_t reportT0 = (uint64_t) sceKernelGetProcessTimeWide();
			uint64_t win = now - renderer->profWindowStartUs;
			uint32_t f = renderer->profFrames;
			uint64_t other = renderer->profFrameUs;
			uint64_t blocked = renderer->profFinishUs + renderer->profSwapUs;
			/* The blocking waits happen INSIDE driver entry points -- SwapBuffers
			 * is one -- so subtract them to leave actual driver CPU work.
			 * "other" is then everything outside the driver: the game and the
			 * runtime. */
			uint64_t driver = renderer->profDriverUs;
			driver = (driver > blocked) ? (driver - blocked) : 0;
			other = (other > blocked) ? (other - blocked) : 0;
			other = (other > driver) ? (other - driver) : 0;
			/* WORK, AND THE STAIRCASE. Presentation waits for vblank, so the
			 * achievable frame rate is quantised to 60/N: 60, 30, 20, 15, 12.
			 * A frame costing 34ms of CPU does not run at 29fps, it runs at 20,
			 * because it missed the 33.3ms boundary by 0.7ms and has to wait a
			 * third vblank. That makes raw fps a misleading optimisation target:
			 * shaving 5ms off a 48ms frame buys nothing at all, while shaving
			 * 1ms off a 34ms frame buys a 50% gain.
			 *
			 * So report the number that actually decides the step -- CPU work
			 * per frame, which is everything that is not waiting -- along with
			 * the step it lands on and how far it is from the next one up. This
			 * exists because several rounds of this port's own optimisation were
			 * judged on fps and could not tell a real win from a rounding step. */
			uint64_t workUs = (driver + other) / f;
			unsigned int stepN = (unsigned int) ((workUs + 16666) / 16667);
			if (stepN == 0) { stepN = 1; }
			unsigned int budgetUs = stepN * 16667;
			unsigned int headroomUs = (unsigned int)
				((budgetUs > workUs) ? (budgetUs - workUs) : 0);
			unsigned int needUs = (stepN > 1) ? (unsigned int)
				(workUs - (stepN - 1) * 16667) : 0;
			(void) stepN; (void) headroomUs; (void) needUs;
			FNA3D_LogInfo(
				"GXM: profile %u frames in %ums (%u.%u fps) -- per frame: "
				"%uus total, finish %uus x%u, swap %uus, driver %uus, "
				"other %uus; "
				"%u draws, %u scenes, %u rejected",
				(unsigned int) f,
				(unsigned int) (win / 1000),
				(unsigned int) (f * 1000000ULL / win),
				(unsigned int) ((f * 10000000ULL / win) % 10),
				(unsigned int) (renderer->profFrameUs / f),
				(unsigned int) (renderer->profFinishUs / f),
				(unsigned int) (renderer->profFinishCount / f),
				(unsigned int) (renderer->profSwapUs / f),
				(unsigned int) (driver / f),
				(unsigned int) (other / f),
				(unsigned int) (renderer->profDraws / f),
				(unsigned int) (renderer->profScenes / f),
				(unsigned int) renderer->profSceneFails
			);
			/* One line, not four. Each FNA3D_LogInfo is an open/write/close on
			 * the memory card, and this report was costing 5-26 ms of the very
			 * frame it describes. */
			{
				char rep[480];
				size_t ra = 0;
				ra += (size_t) SDL_snprintf(rep + ra, sizeof(rep) - ra,
					/* WAS: "-> 60/N = Nfps step", and it was wrong in a way that
					 * produced a confident, repeated, false explanation of this port's
					 * frame rate -- that a stock frame sat "63 microseconds the wrong
					 * side of the 33.33ms step" and therefore played at 20 instead of
					 * 30.
					 *
					 * MEASURED REFUTATION: with vsync on, 19 of 21 in-level windows
					 * reported 39.4-40.4 fps. Those are not 60/N values (60, 30, 20,
					 * 15, 12), so the frame rate is not quantised at all -- while this
					 * very line was printing "60/2 = 30fps step" about them.
					 *
					 * WHY THERE IS NO STAIRCASE HERE: sceDisplayWaitVblankStart is
					 * called from the display-queue callback, not the main thread, and
					 * the queue is three buffers deep with two frames allowed in
					 * flight. The app therefore runs ahead and the vblank wait acts as
					 * a 60 fps ceiling plus latency, not as a quantiser. A staircase
					 * needs the producer itself to block on vblank.
					 *
					 * So report the budget and let the measured fps speak for itself. */
					"work %uus/frame (%uus of the 16667us a 60fps frame allows)",
					(unsigned int) workUs, (unsigned int) workUs);
				if (renderer->profUpdateUs != 0 || renderer->profDrawUs != 0)
				{
					ra += (size_t) SDL_snprintf(rep + ra, sizeof(rep) - ra,
						" | update(+wait) %uus draw %uus",
						(unsigned int) (renderer->profUpdateUs / f),
						(unsigned int) (renderer->profDrawUs / f));
				}
				if (renderer->profUploadCalls != 0)
				{
					ra += (size_t) SDL_snprintf(rep + ra, sizeof(rep) - ra,
						" | upload %uus x%u %uKiB",
						(unsigned int) (renderer->profUploadUs / f),
						(unsigned int) (renderer->profUploadCalls / f),
						(unsigned int) (renderer->profUploadBytes / f / 1024));
				}
				if (renderer->profScenePixels != 0)
				{
					/* Mpix/frame is the figure that separates per-scene fixed cost
					 * from bandwidth cost. For scale: the display is 0.52 Mpix, so
					 * anything far above that is the frame painting the same screen
					 * several times over into off-screen buffers. */
					uint64_t pix = renderer->profScenePixels / f;
					ra += (size_t) SDL_snprintf(rep + ra, sizeof(rep) - ra,
						" | %u.%02u Mpix/frame (%ux screen), biggest pass %uKpix on the %s",
						(unsigned int) (pix / 1000000u),
						(unsigned int) ((pix / 10000u) % 100u),
						(unsigned int) (pix / (GXM_DISPLAY_WIDTH * GXM_DISPLAY_HEIGHT)),
						(unsigned int) (renderer->profBigScenePixels / 1024u),
						renderer->profBigSceneName ? renderer->profBigSceneName : "?");
				}
				if (renderer->profRedundantBinds != 0)
				{
					/* "merged" when the early-out is armed, "redundant" when it is
					 * only being counted -- the same number means opposite things,
					 * and a log that does not distinguish them invites reading a
					 * measurement arm as a control. */
					ra += (size_t) SDL_snprintf(rep + ra, sizeof(rep) - ra,
						" | %u same-target rebinds/frame (%s)",
						(unsigned int) (renderer->profRedundantBinds / f),
						GXM_INTERNAL_MergePasses() ? "merged" : "each cost a pass");
				}
				ra += (size_t) SDL_snprintf(rep + ra, sizeof(rep) - ra,
					" | %s", renderer->profSawLevelBuffer ? "LEVEL" : "not-in-level");
				FNA3D_LogInfo("GXM: %s", rep);
			}
			{
				/* Top driver entry points this window, worst first. */
				int slot, rank;
				char line[256];
				size_t at = 0;
				uint64_t used[6];
				int chosen[6];
				int nchosen = 0;
				for (rank = 0; rank < 6; rank += 1)
				{
					int best = -1;
					for (slot = 0; slot < GXM_PROF_SLOTS
					     && g_profNames[slot] != NULL; slot += 1)
					{
						int seen = 0, q;
						for (q = 0; q < nchosen; q += 1)
						{
							if (chosen[q] == slot) { seen = 1; break; }
						}
						if (seen) { continue; }
						if (best < 0 || g_profUs[slot] > g_profUs[best])
						{
							best = slot;
						}
					}
					if (best < 0 || g_profUs[best] == 0) { break; }
					chosen[nchosen] = best;
					used[nchosen] = g_profUs[best];
					nchosen += 1;
				}
				for (rank = 0; rank < nchosen; rank += 1)
				{
					int sl = chosen[rank];
					const char *nm = g_profNames[sl];
					/* Trim the GXM_/GXM_UNLOCKED_ prefix for legibility. */
					if (SDL_strncmp(nm, "GXM_UNLOCKED_", 13) == 0) { nm += 13; }
					else if (SDL_strncmp(nm, "GXM_", 4) == 0) { nm += 4; }
					at += (size_t) SDL_snprintf(line + at, sizeof(line) - at,
						"%s%s %uus/f x%u", (at > 0) ? ", " : "", nm,
						(unsigned int) (used[rank] / f),
						(unsigned int) (g_profCalls[sl] / f));
					if (at >= sizeof(line) - 24) { break; }
				}
				if (nchosen > 0)
				{
					FNA3D_LogInfo("GXM: driver by entry -- %s", line);
				}
				/* SwapBuffers' bucket is RAW: the vsync and display-queue wait happens
				 * inside it, so most of it is legitimate blocking rather than CPU work.
				 * Splitting it here because reading a raw bucket as work is exactly how
				 * this port produced "the driver is 27% of frame time, 480us per draw"
				 * -- a figure that turned out to be mostly the profile report billing
				 * itself, and which nearly sent the optimisation effort at the GPU. */
				{
					unsigned int swapPer = (unsigned int) (renderer->profSwapUs / f);
					int sl;
					for (sl = 0; sl < GXM_PROF_SLOTS
					     && g_profNames[sl] != NULL; sl += 1)
					{
						if (SDL_strcmp(g_profNames[sl], "GXM_SwapBuffers") == 0)
						{
							unsigned int raw = (unsigned int) (g_profUs[sl] / f);
							FNA3D_LogInfo(
								"GXM: SwapBuffers %uus/frame, of which %uus is the "
								"present wait -> %uus is actual CPU",
								raw, swapPer,
								(raw > swapPer) ? raw - swapPer : 0);
							break;
						}
					}
				}
				for (slot = 0; slot < GXM_PROF_SLOTS; slot += 1)
				{
					g_profUs[slot] = 0;
					g_profCalls[slot] = 0;
				}
			}
			renderer->profWindowStartUs = now;
			renderer->profFinishUs = 0;
			renderer->profSwapUs = 0;
			renderer->profUploadUs = 0;
			renderer->profUpdateUs = 0;
			renderer->profDrawUs = 0;
			renderer->profUploadBytes = 0;
			renderer->profUploadCalls = 0;
			renderer->profDriverUs = 0;
			renderer->profFrameUs = 0;
			renderer->profFinishCount = 0;
			renderer->profDraws = 0;
			/* Charged after the reset so it lands in the NEXT window: this is the
			 * observer effect of the profile's own log writes, which are sceIo
			 * calls on the memory card made from inside the timed region. A
			 * profiler that silently pays for itself out of the number it is
			 * reporting is worse than none. */
			{
				extern void vita_managed_prof_report(unsigned int frames) __attribute__((weak));
				(void) vita_managed_prof_report;
				g_gxmPendingProfFrames += (unsigned int) f;   /* run after the swap, unlocked */
			}
			GXM_INTERNAL_ProfCharge("~profreport",
				(uint64_t) sceKernelGetProcessTimeWide() - reportT0);
			/* Texture work, reported only when there was any, because this is
			 * what the driver's unexplained CPU windows have to be made of. */
			if (g_texCreateUs != 0 || g_texSwizzleUs != 0)
			{
				FNA3D_LogInfo(
					"GXM: texwork this second -- create %ums (%u textures), of "
					"which zero-fill %ums (%u KiB); swizzle %ums "
					"(fast %u KiB, generic %u KiB)",
					(unsigned int) (g_texCreateUs / 1000),
					(unsigned int) g_texCreateCount,
					(unsigned int) (g_texZeroUs / 1000),
					(unsigned int) (g_texZeroBytes / 1024),
					(unsigned int) (g_texSwizzleUs / 1000),
					(unsigned int) (GXM_SwizzleFastBytes / 1024),
					(unsigned int) (GXM_SwizzleSlowBytes / 1024)
				);
				GXM_SwizzleFastBytes = 0;
				GXM_SwizzleSlowBytes = 0;
				g_texCreateUs = 0;
				g_texZeroUs = 0;
				g_texSwizzleUs = 0;
				g_texCreateCount = 0;
				g_texZeroCount = 0;
				g_texZeroBytes = 0;
			}
			/* Which allocation path the hitches are in. The gameplay tail is
			 * 200-260 ms frames whose cost sits in texture create, and the
			 * zero-fill reported above is measured separately and is not it.
			 * Two paths remain that enter the kernel -- a direct memblock for a
			 * large request, and a fresh slab -- and guessing between two
			 * plausible mechanisms is what produced this port's wrong
			 * attributions, so both are counted. */
			{
				uint64_t dUs = 0, sUs = 0, fUs = 0;
				uint32_t dN = 0, sN = 0, fN = 0;
				unsigned int cHit = 0, cMiss = 0;

				GXM_SubAllocTakeStats(&dUs, &dN, &sUs, &sN, &fUs, &fN);
				GXM_SubCacheStats(&cHit, &cMiss);
				if (dN != 0 || sN != 0 || fN != 0)
				{
					FNA3D_LogInfo(
						"GXM: texalloc -- direct memblock %uus x%u, "
						"new slab %uus x%u, FAILED attempts %uus x%u, "
						"recycled %u (missed %u)",
						(unsigned int) dUs, (unsigned int) dN,
						(unsigned int) sUs, (unsigned int) sN,
						(unsigned int) fUs, (unsigned int) fN,
						cHit, cMiss
					);
				}
			}
			renderer->profScenes = 0;
			renderer->profSceneFails = 0;
			/* Reset with profScenes, not with the other block: there are two
			 * reset paths -- one for when the report is off, one for when it is
			 * on -- and adding a counter to only the off path lets it accumulate
			 * across every window while profiling. That produced "133.93
			 * Mpix/frame (256x screen)" from fourteen passes that cannot exceed
			 * about 14, with the figure climbing run-on-run: an accumulator, not
			 * a measurement. Caught only because the magnitude was impossible. */
			renderer->profScenePixels = 0;
			renderer->profBigScenePixels = 0;
			renderer->profBigSceneName = NULL;
			renderer->profRedundantBinds = 0;
			renderer->profSawLevelBuffer = 0;
			renderer->profFrames = 0;
		}
	}
}

/* ------------------------------------------------------------------- state */

static void GXM_UNLOCKED_SetViewport(FNA3D_Renderer *driverData, FNA3D_Viewport *viewport)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	if (memcmp(&renderer->viewport, viewport, sizeof(FNA3D_Viewport)) == 0)
	{
		return;
	}
	renderer->viewport = *viewport;

	if (renderer->sceneActive)
	{
		/* Mid-scene changes need the same target scaling as scene setup. */
		GXM_INTERNAL_ApplyViewport(renderer);
	}
}

static void GXM_UNLOCKED_SetScissorRect(FNA3D_Renderer *driverData, FNA3D_Rect *scissor)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	if (memcmp(&renderer->scissorRect, scissor, sizeof(FNA3D_Rect)) == 0)
	{
		return;
	}
	renderer->scissorRect = *scissor;

	if (renderer->sceneActive && renderer->rasterizerState.scissorTestEnable)
	{
		GXM_INTERNAL_ApplyScissor(renderer);
	}
}

static void GXM_GetBlendFactor(FNA3D_Renderer *driverData, FNA3D_Color *blendFactor)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	*blendFactor = renderer->blendFactorColor;
}

static void GXM_SetBlendFactor(FNA3D_Renderer *driverData, FNA3D_Color *blendFactor)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	/* Stored for round-tripping only: GXM has no constant blend colour, which
	 * XNAToGXM_BlendFactor already warns about. */
	renderer->blendFactorColor = *blendFactor;
}

static int32_t GXM_GetMultiSampleMask(FNA3D_Renderer *driverData)
{
	return ((GXM_Renderer*) driverData)->multiSampleMask;
}

static void GXM_SetMultiSampleMask(FNA3D_Renderer *driverData, int32_t mask)
{
	/* MSAA is not enabled by this driver, so the mask has no effect. */
	((GXM_Renderer*) driverData)->multiSampleMask = mask;
}

static int32_t GXM_GetReferenceStencil(FNA3D_Renderer *driverData)
{
	return ((GXM_Renderer*) driverData)->stencilRef;
}

static void GXM_UNLOCKED_SetReferenceStencil(FNA3D_Renderer *driverData, int32_t ref)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	if (renderer->stencilRef == ref)
	{
		return;
	}
	renderer->stencilRef = ref;
	if (renderer->sceneActive)
	{
		sceGxmSetFrontStencilRef(renderer->context, (unsigned int) ref);
		sceGxmSetBackStencilRef(renderer->context, (unsigned int) ref);
	}
}

static void GXM_SetBlendState(FNA3D_Renderer *driverData, FNA3D_BlendState *blendState)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	if (memcmp(&renderer->blendState, blendState, sizeof(FNA3D_BlendState)) == 0)
	{
		return;
	}
	{
		/* Report the first few blend states FNA sends.
		 *
		 * This struct is filled in managed code and read here, so it is the
		 * clearest test of whether the enum-width ABI actually lines up: an
		 * off-by-one field would show as nonsense values, and a colorWriteEnable
		 * that decodes to NONE would mask every write and produce exactly the
		 * black frame being investigated. */
		static int reported = 0;
		if (reported < 3)
		{
			reported += 1;
			FNA3D_LogInfo(
				"GXM: blend state %d: colorWriteEnable=%d (mask 0x%X) "
				"colorSrc=%d colorDst=%d colorFunc=%d alphaSrc=%d alphaDst=%d "
				"opaque=%d sizeof=%u",
				reported, (int) blendState->colorWriteEnable,
				(unsigned) XNAToGXM_ColorMask(blendState->colorWriteEnable),
				(int) blendState->colorSourceBlend,
				(int) blendState->colorDestinationBlend,
				(int) blendState->colorBlendFunction,
				(int) blendState->alphaSourceBlend,
				(int) blendState->alphaDestinationBlend,
				(int) BlendStateIsOpaque(blendState),
				(unsigned) sizeof(FNA3D_BlendState)
			);
		}
	}

	renderer->blendState = *blendState;
	renderer->blendFactorColor = blendState->blendFactor;
	renderer->multiSampleMask = blendState->multiSampleMask;
	/* Blend state is compiled into the fragment program, so the next draw has
	 * to look up (or build) a different program variant. */
	renderer->blendStateDirty = 1;
}

static void GXM_INTERNAL_ApplyStencilState(GXM_Renderer *renderer)
{
	FNA3D_DepthStencilState *state = &renderer->depthStencilState;

	if (!renderer->sceneActive)
	{
		return;
	}

	if (!state->stencilEnable || GXM_INTERNAL_DepthIsAbsent(renderer))
	{
		sceGxmSetFrontStencilFunc(
			renderer->context,
			SCE_GXM_STENCIL_FUNC_ALWAYS,
			SCE_GXM_STENCIL_OP_KEEP,
			SCE_GXM_STENCIL_OP_KEEP,
			SCE_GXM_STENCIL_OP_KEEP,
			0xFF, 0x00
		);
		sceGxmSetTwoSidedEnable(renderer->context, SCE_GXM_TWO_SIDED_DISABLED);
		return;
	}

	sceGxmSetFrontStencilRef(renderer->context, (unsigned int) state->referenceStencil);
	sceGxmSetFrontStencilFunc(
		renderer->context,
		XNAToGXM_StencilFunc(state->stencilFunction),
		XNAToGXM_StencilOp(state->stencilFail),
		XNAToGXM_StencilOp(state->stencilDepthBufferFail),
		XNAToGXM_StencilOp(state->stencilPass),
		(unsigned char) state->stencilMask,
		(unsigned char) state->stencilWriteMask
	);

	if (state->twoSidedStencilMode)
	{
		sceGxmSetTwoSidedEnable(renderer->context, SCE_GXM_TWO_SIDED_ENABLED);
		sceGxmSetBackStencilRef(renderer->context, (unsigned int) state->referenceStencil);
		sceGxmSetBackStencilFunc(
			renderer->context,
			XNAToGXM_StencilFunc(state->ccwStencilFunction),
			XNAToGXM_StencilOp(state->ccwStencilFail),
			XNAToGXM_StencilOp(state->ccwStencilDepthBufferFail),
			XNAToGXM_StencilOp(state->ccwStencilPass),
			(unsigned char) state->stencilMask,
			(unsigned char) state->stencilWriteMask
		);
		sceGxmSetBackDepthFunc(
			renderer->context,
			state->depthBufferEnable
				? XNAToGXM_DepthFunc(state->depthBufferFunction)
				: SCE_GXM_DEPTH_FUNC_ALWAYS
		);
		sceGxmSetBackDepthWriteEnable(
			renderer->context,
			state->depthBufferWriteEnable
				? SCE_GXM_DEPTH_WRITE_ENABLED
				: SCE_GXM_DEPTH_WRITE_DISABLED
		);
	}
	else
	{
		sceGxmSetTwoSidedEnable(renderer->context, SCE_GXM_TWO_SIDED_DISABLED);
	}
}

static void GXM_UNLOCKED_SetDepthStencilState(
	FNA3D_Renderer *driverData,
	FNA3D_DepthStencilState *depthStencilState
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	if (memcmp(&renderer->depthStencilState, depthStencilState,
	           sizeof(FNA3D_DepthStencilState)) == 0)
	{
		return;
	}
	renderer->depthStencilState = *depthStencilState;
	renderer->stencilRef = depthStencilState->referenceStencil;

	if (renderer->sceneActive)
	{
		int absent = GXM_INTERNAL_DepthIsAbsent(renderer);
		/* The scene-open path already suppressed writes. A new SpriteBatch
		 * state must not re-enable them on the shared scratch plane. */
		if (absent && (depthStencilState->depthBufferWriteEnable || depthStencilState->stencilEnable))
		{
			static int reported;
			if (!reported)
			{
				reported = 1;
				FNA3D_LogInfo("GXM: depth-none prevented a mid-scene depth/stencil write");
			}
		}
		sceGxmSetFrontDepthFunc(
			renderer->context,
			(depthStencilState->depthBufferEnable && !absent)
				? XNAToGXM_DepthFunc(depthStencilState->depthBufferFunction)
				: SCE_GXM_DEPTH_FUNC_ALWAYS
		);
		sceGxmSetFrontDepthWriteEnable(
			renderer->context,
			(depthStencilState->depthBufferWriteEnable && !absent)
				? SCE_GXM_DEPTH_WRITE_ENABLED
				: SCE_GXM_DEPTH_WRITE_DISABLED
		);
		GXM_INTERNAL_ApplyStencilState(renderer);
	}
}

static void GXM_UNLOCKED_ApplyRasterizerState(
	FNA3D_Renderer *driverData,
	FNA3D_RasterizerState *rasterizerState
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	if (memcmp(&renderer->rasterizerState, rasterizerState,
	           sizeof(FNA3D_RasterizerState)) == 0)
	{
		return;
	}
	renderer->rasterizerState = *rasterizerState;

	if (!renderer->sceneActive)
	{
		return;
	}

	sceGxmSetCullMode(renderer->context, XNAToGXM_CullMode(rasterizerState->cullMode));
	sceGxmSetFrontPolygonMode(
		renderer->context,
		(rasterizerState->fillMode == FNA3D_FILLMODE_WIREFRAME)
			? SCE_GXM_POLYGON_MODE_TRIANGLE_LINE
			: SCE_GXM_POLYGON_MODE_TRIANGLE_FILL
	);

	/* GXM takes integral bias factors/units where XNA uses floats scaled by
	 * the depth format range. This matches what the OpenGL driver does for
	 * polygon offset closely enough for 2D content. */
	sceGxmSetFrontDepthBias(
		renderer->context,
		(int) rasterizerState->slopeScaleDepthBias,
		(int) (rasterizerState->depthBias * 65535.0f)
	);

	if (rasterizerState->scissorTestEnable)
	{
		GXM_INTERNAL_ApplyScissor(renderer);
	}
	else
	{
		sceGxmSetRegionClip(
			renderer->context, SCE_GXM_REGION_CLIP_NONE,
			0, 0,
			(unsigned int) renderer->currentWidth - 1,
			(unsigned int) renderer->currentHeight - 1
		);
	}
}

/* ---------------------------------------------------------------- samplers */

static void GXM_INTERNAL_ApplySamplerState(
	GXM_Texture *texture,
	FNA3D_SamplerState *sampler
) {
	if (texture->samplerApplied &&
	    memcmp(&texture->appliedSampler, sampler, sizeof(FNA3D_SamplerState)) == 0)
	{
		return;
	}

	sceGxmTextureSetMinFilter(&texture->texture, XNAToGXM_MinFilter(sampler->filter));
	sceGxmTextureSetMagFilter(&texture->texture, XNAToGXM_MagFilter(sampler->filter));
	sceGxmTextureSetUAddrMode(&texture->texture, XNAToGXM_AddressMode(sampler->addressU));
	sceGxmTextureSetVAddrMode(&texture->texture, XNAToGXM_AddressMode(sampler->addressV));
	sceGxmTextureSetMipFilter(
		&texture->texture,
		(texture->levelCount > 1)
			? SCE_GXM_TEXTURE_MIP_FILTER_ENABLED
			: SCE_GXM_TEXTURE_MIP_FILTER_DISABLED
	);

	texture->appliedSampler = *sampler;
	texture->samplerApplied = 1;
}

static void GXM_UNLOCKED_VerifySampler(
	FNA3D_Renderer *driverData,
	int32_t index,
	FNA3D_Texture *texture,
	FNA3D_SamplerState *sampler
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Texture *tex = (GXM_Texture*) texture;
	MOJOSHADER_gxmShader *vert, *frag;
	int reg;

	if (tex == NULL)
	{
		return;
	}

	GXM_INTERNAL_BoundShaders(renderer, &vert, &frag);
	if (frag == NULL)
	{
		return;
	}

	reg = MOJOSHADER_gxmGetSamplerRegister(frag, index);
	if (reg < 0)
	{
		/* The shader does not sample this slot; nothing to bind. */
		return;
	}

	GXM_INTERNAL_ApplySamplerState(tex, sampler);
	tex->lastUseFrame = renderer->frameIndex;
	renderer->tracedTexture = tex;
	if (GXM_INTERNAL_DeferTexBind() && reg < GXM_MAX_TEXUNITS)
	{
		renderer->pendingFragTex[reg] = tex;
		renderer->pendingFragMask |= (1u << reg);
		return;
	}
	GXM_INTERNAL_BeginScene(renderer);
	sceGxmSetFragmentTexture(renderer->context, (unsigned int) reg, &tex->texture);
}

static void GXM_UNLOCKED_VerifyVertexSampler(
	FNA3D_Renderer *driverData,
	int32_t index,
	FNA3D_Texture *texture,
	FNA3D_SamplerState *sampler
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Texture *tex = (GXM_Texture*) texture;
	MOJOSHADER_gxmShader *vert, *frag;
	int reg;

	if (tex == NULL)
	{
		return;
	}

	GXM_INTERNAL_BoundShaders(renderer, &vert, &frag);
	if (vert == NULL)
	{
		return;
	}

	reg = MOJOSHADER_gxmGetSamplerRegister(vert, index);
	if (reg < 0)
	{
		return;
	}

	GXM_INTERNAL_ApplySamplerState(tex, sampler);
	tex->lastUseFrame = renderer->frameIndex;
	if (GXM_INTERNAL_DeferTexBind() && reg < GXM_MAX_TEXUNITS)
	{
		renderer->pendingVertTex[reg] = tex;
		renderer->pendingVertMask |= (1u << reg);
		return;
	}
	GXM_INTERNAL_BeginScene(renderer);
	sceGxmSetVertexTexture(renderer->context, (unsigned int) reg, &tex->texture);
}

/* ---------------------------------------------------------- vertex bindings */

static void GXM_UNLOCKED_ApplyVertexBufferBindings(
	FNA3D_Renderer *driverData,
	FNA3D_VertexBufferBinding *bindings,
	int32_t numBindings,
	uint8_t bindingsUpdated,
	int32_t baseVertex
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	MOJOSHADER_gxmShader *vertexShader, *fragmentShader;
	FNA3D_VertexDeclaration *decl;
	FNA3D_VertexElement *element;
	GXM_Buffer *buffer;
	uint32_t hash = 2166136261u;
	int32_t i, j;
	int reg;

	GXM_INTERNAL_BoundShaders(renderer, &vertexShader, &fragmentShader);
	if (vertexShader == NULL)
	{
		return;
	}

	if (numBindings > GXM_MAX_VERTEX_STREAMS)
	{
		FNA3D_LogWarn(
			"GXM: %d vertex streams requested, only %d are supported",
			numBindings, GXM_MAX_VERTEX_STREAMS
		);
		numBindings = GXM_MAX_VERTEX_STREAMS;
	}

	renderer->vertexAttributeCount = 0;
	renderer->vertexStreamCount = numBindings;

	for (i = 0; i < numBindings; i += 1)
	{
		decl = &bindings[i].vertexDeclaration;
		buffer = (GXM_Buffer*) bindings[i].vertexBuffer;

		renderer->vertexStreams[i].stride = (uint16_t) decl->vertexStride;
		renderer->vertexStreams[i].indexSource = (bindings[i].instanceFrequency > 0)
			? SCE_GXM_INDEX_SOURCE_INSTANCE_16BIT
			: SCE_GXM_INDEX_SOURCE_INDEX_16BIT;

		/* GXM applies the base vertex through the stream pointer rather than
		 * through the draw call. */
		renderer->vertexStreamData[i] = buffer
			? (const void*) (GXM_INTERNAL_BufferData(renderer, buffer) +
			                 ((bindings[i].vertexOffset + baseVertex) * decl->vertexStride))
			: NULL;

		for (j = 0; j < decl->elementCount; j += 1)
		{
			uint8_t componentCount;
			element = &decl->elements[j];

			reg = MOJOSHADER_gxmGetVertexAttribRegister(
				vertexShader,
				VertexAttribUsage(element->vertexElementUsage),
				element->usageIndex
			);
			if (reg < 0)
			{
				/* Element the shader does not read. Leaving it unbound is
				 * correct and saves attribute slots. */
				continue;
			}
			if (renderer->vertexAttributeCount >= GXM_MAX_VERTEX_ATTRIBS)
			{
				FNA3D_LogWarn("GXM: too many vertex attributes, dropping the rest");
				break;
			}

			renderer->vertexAttributes[renderer->vertexAttributeCount].streamIndex =
				(uint16_t) i;
			renderer->vertexAttributes[renderer->vertexAttributeCount].offset =
				(uint16_t) element->offset;
			renderer->vertexAttributes[renderer->vertexAttributeCount].format =
				(uint8_t) XNAToGXM_VertexAttribFormat(
					element->vertexElementFormat, &componentCount
				);
			renderer->vertexAttributes[renderer->vertexAttributeCount].componentCount =
				componentCount;
			renderer->vertexAttributes[renderer->vertexAttributeCount].regIndex =
				(uint16_t) reg;
			renderer->vertexAttributeCount += 1;
		}
	}

	/* The layout is part of the vertex program identity, so hash exactly the
	 * bytes that were handed to the shader patcher. */
	hash = hash_bytes(
		renderer->vertexAttributes,
		sizeof(SceGxmVertexAttribute) * (size_t) renderer->vertexAttributeCount,
		hash
	);
	hash = hash_bytes(
		renderer->vertexStreams,
		sizeof(SceGxmVertexStream) * (size_t) renderer->vertexStreamCount,
		hash
	);

	if (hash != renderer->vertexLayoutHash || bindingsUpdated)
	{
		renderer->vertexLayoutHash = hash;
		renderer->vertexLayoutDirty = 1;
	}
}

/* ------------------------------------------------------------------- draws */

/* Binds the program pair and pushes uniforms. Everything a draw needs that is
 * not per-primitive happens here. */
static uint8_t GXM_INTERNAL_PrepareDraw(GXM_Renderer *renderer)
{
	MOJOSHADER_gxmShader *vertexShader, *fragmentShader;
	SceGxmVertexProgram *vertexProgram;
	SceGxmFragmentProgram *fragmentProgram;
	int32_t i;

	GXM_INTERNAL_BoundShaders(renderer, &vertexShader, &fragmentShader);
	if (vertexShader == NULL || fragmentShader == NULL)
	{
		FNA3D_LogWarn("GXM: draw with no shaders bound");
		return 0;
	}

	GXM_INTERNAL_BeginScene(renderer);
	if (!renderer->sceneActive)
	{
		return 0;
	}
	if (GXM_INTERNAL_DeferTexBind())
	{
		GXM_INTERNAL_FlushPendingTextures(renderer);
	}

	vertexProgram = GXM_INTERNAL_FetchVertexProgram(renderer, vertexShader);
	fragmentProgram = GXM_INTERNAL_FetchFragmentProgram(
		renderer, fragmentShader, vertexShader
	);
	if (vertexProgram == NULL || fragmentProgram == NULL)
	{
		return 0;
	}

	if (renderer->boundVertexProgram != vertexProgram || renderer->vertexLayoutDirty)
	{
		sceGxmSetVertexProgram(renderer->context, vertexProgram);
		renderer->boundVertexProgram = vertexProgram;
		renderer->vertexLayoutDirty = 0;
	}
	if (renderer->boundFragmentProgram != fragmentProgram || renderer->blendStateDirty)
	{
		sceGxmSetFragmentProgram(renderer->context, fragmentProgram);
		renderer->boundFragmentProgram = fragmentProgram;
		renderer->blendStateDirty = 0;
	}

	if (renderer->qActive && renderer->qUniforms != NULL)
	{
		MOJOSHADER_gxmUploadUniformSnapshot(
			renderer->context, vertexShader, fragmentShader, renderer->qUniforms
		);
	}
	else
	{
		MOJOSHADER_gxmUploadUniforms(renderer->context);
	}

	for (i = 0; i < renderer->vertexStreamCount; i += 1)
	{
		if (renderer->vertexStreamData[i] != NULL)
		{
			sceGxmSetVertexStream(
				renderer->context, (unsigned int) i, renderer->vertexStreamData[i]
			);
		}
	}
	return 1;
}

static void GXM_UNLOCKED_DrawIndexedPrimitives(
	FNA3D_Renderer *driverData,
	FNA3D_PrimitiveType primitiveType,
	int32_t baseVertex,
	int32_t minVertexIndex,
	int32_t numVertices,
	int32_t startIndex,
	int32_t primitiveCount,
	FNA3D_Buffer *indices,
	FNA3D_IndexElementSize indexElementSize
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Buffer *indexBuffer = (GXM_Buffer*) indices;
	int32_t indexSize = (indexElementSize == FNA3D_INDEXELEMENTSIZE_16BIT) ? 2 : 4;
	const void *indexData;

	/* baseVertex is deliberately unused here. GXM has no base-vertex draw
	 * call, so ApplyVertexBufferBindings folds it into the vertex stream
	 * pointers instead -- the same thing FNA3D's OpenGL driver does when
	 * ARB_draw_elements_base_vertex is missing. Applying it in both places
	 * would double-count it. */
	(void) baseVertex;
	(void) minVertexIndex;   /* GXM has no draw-range hint */
	(void) numVertices;

	if (!GXM_INTERNAL_PrepareDraw(renderer))
	{
		return;
	}

	indexData = GXM_INTERNAL_BufferData(renderer, indexBuffer) + (startIndex * indexSize);

	gxmDrawsThisScene += 1;
	GXM_INTERNAL_TraceDraw(renderer, primitiveType, primitiveCount);
	GXM_INTERNAL_CheckDraw(renderer, sceGxmDraw(
		renderer->context,
		XNAToGXM_PrimitiveType(primitiveType),
		(indexElementSize == FNA3D_INDEXELEMENTSIZE_16BIT)
			? SCE_GXM_INDEX_FORMAT_U16
			: SCE_GXM_INDEX_FORMAT_U32,
		indexData,
		(unsigned int) PrimitiveVerts(primitiveType, primitiveCount)
	));
}

static void GXM_UNLOCKED_DrawInstancedPrimitives(
	FNA3D_Renderer *driverData,
	FNA3D_PrimitiveType primitiveType,
	int32_t baseVertex,
	int32_t minVertexIndex,
	int32_t numVertices,
	int32_t startIndex,
	int32_t primitiveCount,
	int32_t instanceCount,
	FNA3D_Buffer *indices,
	FNA3D_IndexElementSize indexElementSize
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Buffer *indexBuffer = (GXM_Buffer*) indices;
	int32_t indexSize = (indexElementSize == FNA3D_INDEXELEMENTSIZE_16BIT) ? 2 : 4;
	int32_t indicesPerInstance = PrimitiveVerts(primitiveType, primitiveCount);
	const void *indexData;

	(void) baseVertex;
	(void) minVertexIndex;
	(void) numVertices;

	if (!GXM_INTERNAL_PrepareDraw(renderer))
	{
		return;
	}

	indexData = GXM_INTERNAL_BufferData(renderer, indexBuffer) + (startIndex * indexSize);

	/* GXM expresses instancing as "advance the instance streams every
	 * indexWrap indices", so the total index count is per-instance * count. */
	gxmDrawsThisScene += 1;
	GXM_INTERNAL_TraceDraw(renderer, primitiveType, primitiveCount);
	GXM_INTERNAL_CheckDraw(renderer, sceGxmDrawInstanced(
		renderer->context,
		XNAToGXM_PrimitiveType(primitiveType),
		(indexElementSize == FNA3D_INDEXELEMENTSIZE_16BIT)
			? SCE_GXM_INDEX_FORMAT_U16
			: SCE_GXM_INDEX_FORMAT_U32,
		indexData,
		(unsigned int) (indicesPerInstance * instanceCount),
		(unsigned int) indicesPerInstance
	));
}

static void GXM_UNLOCKED_DrawPrimitives(
	FNA3D_Renderer *driverData,
	FNA3D_PrimitiveType primitiveType,
	int32_t vertexStart,
	int32_t primitiveCount
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	int32_t vertexCount = PrimitiveVerts(primitiveType, primitiveCount);
	int32_t vertsPerPrim, maxChunk, drawn = 0;
	int32_t i;

	if (!GXM_INTERNAL_PrepareDraw(renderer))
	{
		return;
	}

	/* A 16-bit identity list can only address 63999 vertices, so a larger
	 * DrawPrimitives is split into chunks rather than clamped. The split is
	 * exact for list and point primitives; strips cannot be chunked without
	 * duplicating vertices, so they are drawn whole and only warned about.
	 * Celeste's largest non-indexed batch is far below the limit either way. */
	vertsPerPrim =
		(primitiveType == FNA3D_PRIMITIVETYPE_TRIANGLELIST) ? 3 :
		(primitiveType == FNA3D_PRIMITIVETYPE_LINELIST)     ? 2 :
		(primitiveType == FNA3D_PRIMITIVETYPE_POINTLIST_EXT) ? 1 : 0;

	if (vertexCount > renderer->identityIndexCount && vertsPerPrim == 0)
	{
		FNA3D_LogWarn(
			"GXM: %d-vertex strip exceeds the %d-index limit and cannot be split",
			vertexCount, renderer->identityIndexCount
		);
		vertexCount = renderer->identityIndexCount;
		vertsPerPrim = 0;
	}

	maxChunk = (vertsPerPrim > 0)
		? renderer->identityIndexCount - (renderer->identityIndexCount % vertsPerPrim)
		: renderer->identityIndexCount;

	while (drawn < vertexCount)
	{
		int32_t chunk = vertexCount - drawn;
		if (chunk > maxChunk)
		{
			chunk = maxChunk;
		}

		/* vertexStart and the chunk offset are both applied by moving the
		 * streams, which is what lets one identity list serve every draw. */
		for (i = 0; i < renderer->vertexStreamCount; i += 1)
		{
			if (renderer->vertexStreamData[i] != NULL)
			{
				sceGxmSetVertexStream(
					renderer->context,
					(unsigned int) i,
					((const uint8_t*) renderer->vertexStreamData[i]) +
						((vertexStart + drawn) * renderer->vertexStreams[i].stride)
				);
			}
		}

		gxmDrawsThisScene += 1;
		GXM_INTERNAL_TraceDraw(renderer, primitiveType, primitiveCount);
		GXM_INTERNAL_CheckDraw(renderer, sceGxmDraw(
			renderer->context,
			XNAToGXM_PrimitiveType(primitiveType),
			SCE_GXM_INDEX_FORMAT_U16,
			renderer->identityIndices,
			(unsigned int) chunk
		));
		drawn += chunk;
	}

	/* Leave the streams as ApplyVertexBufferBindings set them. */
	for (i = 0; i < renderer->vertexStreamCount; i += 1)
	{
		if (renderer->vertexStreamData[i] != NULL)
		{
			sceGxmSetVertexStream(
				renderer->context, (unsigned int) i, renderer->vertexStreamData[i]
			);
		}
	}
}

/* ---------------------------------------------------------------- textures */

static FNA3D_Texture* GXM_INTERNAL_CreateTexture(
	GXM_Renderer *renderer,
	FNA3D_SurfaceFormat format,
	int32_t width,
	int32_t height,
	int32_t levelCount,
	uint8_t isRenderTarget,
	uint8_t isCube
) {
	GXM_Texture *result;
	SceGxmTextureFormat gxmFormat = XNAToGXM_TextureFormat(format);
	int texInitResult = 0;
	size_t totalSize = 0;
	size_t renderTargetPitch = 0;
	int32_t logicalWidth = width, logicalHeight = height;
	int32_t level, w, h;
	int32_t faces = isCube ? 6 : 1;
	uint64_t createT0 = (uint64_t) sceKernelGetProcessTimeWide();
	/* Classification of this render target, decided before the struct exists.
	 * MUST be a local: the size decision below runs long before
	 * result = SDL_malloc(...), so writing it through `result` there is a store
	 * through an uninitialised pointer. That is exactly the crash this caused. */
	const char *effectName = NULL;

	if (gxmFormat == (SceGxmTextureFormat) 0)
	{
		FNA3D_LogError("GXM: surface format %d has no GXM equivalent", format);
		return NULL;
	}

	/* Render a target larger than the panel at panel size, if asked to. From here
	 * down, width and height are the SURFACE size; the logical size the game
	 * believes in is logicalWidth/logicalHeight and is what lands in
	 * GXM_Texture.width/height. See GXM_INTERNAL_HiresHalf. */
	/* Per-effect resolution, applied to the size the game ASKED FOR, before the
	 * panel clamp.
	 *
	 * The two do not really compose, and the measured behaviour is worth stating
	 * because an earlier version of this comment got it wrong: LightBuffer is
	 * requested at 1024x1024, so at 100% the panel clamp takes it to 960x544, but
	 * at 50% it becomes 512x512 and the clamp then does not trigger at all (512 is
	 * under both panel dimensions). The pixel counts still land where wanted --
	 * 522 Kpix at 100% against 262 Kpix at 50% -- but the mechanism is "scale the
	 * request, then clamp if still oversized", not "clamp, then scale".
	 *
	 * WHICH BUFFER IS WHICH comes from creation order, verified against
	 * GameplayBuffers.Create on hardware (see the classification log below):
	 * among 320x180 targets the 6th and 7th are TempA and TempB. The counter is
	 * advanced HERE, once per render target, so the log line further down
	 * reports the same classification this decision used -- two counters would
	 * drift apart and the log would stop being a check on the behaviour. */
	if (isRenderTarget)
	{
		int pct = 100;
		int role = GXM_INTERNAL_TargetRole();

		if (role != 0)
		{
			static const char *roleNames[] = {
				"?", "named-other", "Gameplay", "Level", "ResortDust", "Light",
				"Displacement", "LightBuffer", "TempA(bloom)", "TempB(bloom)"
			};
			effectName = role > 0 && role < 10 ? roleNames[role] : "named-other";
			if (role == 7 && logicalWidth == 1024 && logicalHeight == 1024)
			{
				pct = GXM_INTERNAL_LightScale();
			}
			else if ((role == 8 || role == 9) && logicalWidth == 320 && logicalHeight == 180)
			{
				pct = GXM_INTERNAL_BloomScale();
			}
			FNA3D_LogInfo("GXM: named target %s; %dx%d at %d%%",
			              effectName, logicalWidth, logicalHeight, pct);
		}
		else if (logicalWidth == 1024 && logicalHeight == 1024)
		{
			pct = GXM_INTERNAL_LightScale();
			effectName = "LightBuffer";
		}
		else if (logicalWidth == 320 && logicalHeight == 180)
		{
			uint32_t n = renderer->rtSeqSmall;
			static const char *smallNames[] = {
				"Gameplay", "Level", "ResortDust", "Light", "Displacement",
				"TempA(bloom)", "TempB(bloom)"
			};
			renderer->rtSeqSmall += 1;
			effectName = (n < 7) ? smallNames[n] : "extra-320x180";
			if (n == 5 || n == 6)
			{
				pct = GXM_INTERNAL_BloomScale();
			}
		}

		if (pct != 100)
		{
			int32_t sw = (width * pct) / 100;
			int32_t sh = (height * pct) / 100;

			/* Never below one tile in either axis: the allocation is padded to
			 * whole 32-pixel tiles anyway, and a zero-sized surface is a fault
			 * rather than a small picture. */
			if (sw < 32) { sw = 32; }
			if (sh < 32) { sh = 32; }
			FNA3D_LogInfo("GXM: %s at %d%% -- %dx%d instead of %dx%d",
			              effectName, pct, sw, sh, width, height);
			width = sw;
			height = sh;
		}
	}

	if (isRenderTarget && GXM_INTERNAL_HiresHalf() &&
	    (width > GXM_DISPLAY_WIDTH || height > GXM_DISPLAY_HEIGHT))
	{
		if (width > GXM_DISPLAY_WIDTH)
		{
			width = GXM_DISPLAY_WIDTH;
		}
		if (height > GXM_DISPLAY_HEIGHT)
		{
			height = GXM_DISPLAY_HEIGHT;
		}
		FNA3D_LogInfo(
			"GXM: rendering the %dx%d target at %dx%d",
			logicalWidth, logicalHeight, width, height
		);
	}
	w = width;
	h = height;

	if (isRenderTarget)
	{
		/* A render target is written a tile at a time, and the last tile row of
		 * a surface whose height is not a multiple of the 32-pixel tile height
		 * is stored in full -- past the end of an allocation sized from the
		 * image. Pad the height to whole tiles.
		 *
		 * Not theoretical: Celeste's HUD target is 1922x1082, and with the
		 * unpadded allocation the emulator faulted on a guest access exactly one
		 * image past its base (0x71c00000 + 1922*1082*4 = 0x723ef7d0, reported
		 * as "Unhandled access to 0x723f0000") and its contents never reached
		 * the screen. The 320x180 and 960x540 targets overrun as well -- by 15KB
		 * and 8KB -- but landed inside neighbouring allocations, which is worse
		 * than a fault: it corrupts whatever is there and surfaces later as
		 * something else's bug.
		 *
		 * The row pitch is padded to whole tiles as well, and is passed to
		 * sceGxmColorSurfaceInit as the stride. Padding only the height was
		 * tried and the target came back black: every render target that has
		 * ever worked here is a multiple of the tile width (320, 480, 960), and
		 * 1922 -- the one that did not work -- is not.
		 *
		 * The cost is that a padded pitch makes the sampling texture a linear
		 * *strided* one, and GXM rejects min/mip filters on those, so a render
		 * target whose width is not a multiple of 32 is point-sampled when
		 * composited. That is visible on Celeste's HUD, which is drawn at
		 * 1922x1082 and scaled down to 960x540; it is aliasing rather than
		 * absence, which is the better of the two failures available. */
		uint32_t tiledWidth = ((uint32_t) width + (SCE_GXM_TILE_SIZEX - 1))
		                      & ~(SCE_GXM_TILE_SIZEX - 1);
		uint32_t tiledHeight = ((uint32_t) height + (SCE_GXM_TILE_SIZEY - 1))
		                       & ~(SCE_GXM_TILE_SIZEY - 1);

		renderTargetPitch = (size_t) tiledWidth * (size_t) FormatBytesPerBlock(format);
		totalSize = renderTargetPitch * tiledHeight;

		if (levelCount > 1)
		{
			/* Level 0 is all that is sized here. A mip chain would need every
			 * level padded and offset, and getting that wrong reintroduces the
			 * overrun described above -- so say so rather than allocate
			 * something plausible. Celeste asks for no mipmapped targets, and
			 * ResolveTarget does not generate mips either. */
			FNA3D_LogWarn(
				"GXM: render target %dx%d asked for %d mip levels; only level 0"
				" is allocated", width, height, levelCount
			);
		}
	}
	else
	{
		for (level = 0; level < levelCount; level += 1)
		{
			totalSize += TextureLevelSize(format, w, h);
			if (w > 1) w /= 2;
			if (h > 1) h /= 2;
		}
		totalSize *= (size_t) faces;
	}

	result = (GXM_Texture*) SDL_malloc(sizeof(GXM_Texture));
	SDL_memset(result, 0, sizeof(GXM_Texture));
	/* Carry the classification decided before the struct existed. The memset above
	 * is what makes "not a classified render target" reliably NULL rather than
	 * garbage, which the log below depends on. */
	result->effectName = effectName;

	/* Sampled textures: try CDRAM first, fall back to main RAM.
	 *
	 * The note below used to say atlases are "far larger than the 128MB of
	 * CDRAM", and for raw RGBA that is true -- but the port ships them
	 * block-compressed, and measured on the device Celeste's two biggest,
	 * Gameplay0 and Gui0, are 4096x4096 DXT5 at exactly 16 MiB each. Meanwhile
	 * main RAM is the contended partition (the C heap, the managed heap and the
	 * driver all live there, see docs/mono-port.md) and CDRAM sat at ~98 MiB
	 * free and almost unused. Putting textures in main RAM was spending the
	 * scarce pool to protect the abundant one, and it showed: hardware runs died
	 * with "out of memory allocating a 4096x4096 texture" while CDRAM was idle.
	 *
	 * Preference, not a hard move: total atlas residency can still exceed CDRAM,
	 * so a failed CDRAM allocation falls through to main RAM rather than failing
	 * the texture. The cost of CDRAM here is slower CPU writes, which these pay
	 * once at upload and never again -- the GPU then reads them every frame. */
	/* Allocate from a CHAIN of pools, not one.
	 *
	 * Sampled textures already worked this way -- CDRAM preferred, cached main RAM as
	 * a fallback -- but render targets went to a single pool and failed outright if it
	 * was full. That is what crashed collecting a crystal heart: Celeste.Poem's
	 * constructor asks for a 960x540 target, GXM_RENDER_TARGET_POOL is
	 * GXM_MEM_PHYCONT_NC_RW, and phycont is only ~26 MiB in total. Late in a level the
	 * driver had it down to 1024K against a 2040K request, so the allocation failed
	 * while 36864K of USER_RW sat unused. FNA turns FNA3D_LogError into a managed
	 * throw, so a failed texture is not a degraded frame, it is the game exiting.
	 *
	 * THE FALLBACKS FOR A RENDER TARGET MUST ALL BE UNCACHED. See the note below on
	 * why: in cached memory the CPU's own zeroing gets written back over what the GPU
	 * rendered, and the target then reads as its last CPU-written contents forever
	 * with every GXM call still returning success. GXM_MEM_LPDDR_RW is therefore NOT a
	 * candidate here even though it is the roomiest pool -- CDRAM and
	 * GXM_MEM_LPDDR_RW_UNCACHED are.
	 *
	 * Order matters for speed, not correctness: phycont/CDRAM first because the GPU
	 * reads these every frame, uncached main RAM last because it is the slowest of the
	 * three for GPU reads but comes out of the largest partition.
	 *
	 * Duplicates are skipped rather than retried -- rt-cdram.txt makes the preferred
	 * pool CDRAM, and retrying a pool that just failed only slows the failure down. */
	{
		GXM_MemPool candidates[3];
		int ncandidates = 0;
		int lendPhycont = !isRenderTarget &&
			GXM_INTERNAL_RenderTargetPool() == GXM_MEM_CDRAM_RW;
		int i;

		if (isRenderTarget)
		{
			candidates[ncandidates++] = GXM_INTERNAL_RenderTargetPool();
			candidates[ncandidates++] = GXM_MEM_CDRAM_RW;
			candidates[ncandidates++] = GXM_MEM_LPDDR_RW_UNCACHED;
		}
		else
		{
			/* Sampled textures: CDRAM first, then main RAM.
			 *
			 * The note that atlases are "far larger than the 128MB of CDRAM" was
			 * measured and is false for the block-compressed containers this port
			 * ships: Celeste's two biggest, Gameplay0 and Gui0, are 4096x4096 DXT5 at
			 * exactly 16 MiB each. Main RAM is the contended partition (C heap,
			 * managed heap and driver all live there, see docs/mono-port.md) while
			 * CDRAM sat ~98 MiB free and almost unused, so preferring main RAM was
			 * spending the scarce pool to protect the abundant one -- runs died with
			 * "out of memory allocating a 4096x4096 texture" while CDRAM was idle.
			 *
			 * A preference, not a hard move: total atlas residency can still exceed
			 * CDRAM. These pay CDRAM's slower CPU writes once at upload; the GPU then
			 * reads them every frame. Cached main RAM suits them in principle, it is
			 * just second choice. */
			if (GXM_INTERNAL_TextureFitsCdram(totalSize))
			{
				candidates[ncandidates++] = GXM_MEM_CDRAM_RW;
				candidates[ncandidates++] = GXM_MEM_LPDDR_RW;
			}
			else
			{
				if (lendPhycont && GXM_INTERNAL_TextureFitsPhycont(totalSize))
					candidates[ncandidates++] = GXM_MEM_PHYCONT_NC_RW;
				/* Extra main RAM lets cold textures yield video memory to
				 * targets written and sampled every frame. If main RAM runs
				 * out, correctness takes priority over retaining the reserve. */
				candidates[ncandidates++] = GXM_MEM_LPDDR_RW;
				candidates[ncandidates++] = GXM_MEM_CDRAM_RW;
			}
		}

		result->data = NULL;
		if (!isRenderTarget)
		{
			/* The reserve protects unallocated CDRAM. Space already held in
			 * slabs can serve textures without taking any of that headroom. */
			result->data = GXM_SubAllocExisting(
				GXM_MEM_CDRAM_RW, totalSize,
				(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE),
				&result->mem
			);
			if (result->data == NULL && lendPhycont && candidates[0] != GXM_MEM_CDRAM_RW)
			{
				/* Reusing a slab consumes no additional pool budget. */
				result->data = GXM_SubAllocExisting(
					GXM_MEM_PHYCONT_NC_RW, totalSize,
					(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE),
					&result->mem
				);
			}
		}
		for (i = 0; i < ncandidates && result->data == NULL; i += 1)
		{
			int seen = 0;
			int j;

			for (j = 0; j < i; j += 1)
			{
				if (candidates[j] == candidates[i])
				{
					seen = 1;
				}
			}
			if (seen)
			{
				continue;
			}
			result->data = GXM_SubAlloc(
				candidates[i],
				totalSize,
				(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE),
				&result->mem
			);
			if (result->data != NULL && i > 0)
			{
				/* Worth one line: a render target living in the fallback pool is
				 * correct but slower for the GPU, so a log full of these means the
				 * preferred pool is undersized rather than that anything is broken. */
				static int reported[3];

				if (!reported[i])
				{
					reported[i] = 1;
					FNA3D_LogInfo(
						"GXM: %dx%d %s fell back to pool %d (preferred pool full);"
						" reported once per pool",
						width, height,
						isRenderTarget ? "render target" : "texture",
						(int) candidates[i]
					);
				}
			}
		}
	}
	if (result->data == NULL)
	{
		/* Say where the memory went, not just that there was none.
		 *
		 * "out of memory allocating a 160x160 texture" is unactionable on its
		 * own -- it does not say whether the driver is holding too much, whether
		 * the atlases are simply too large, or which pool ran dry, and those need
		 * different fixes. This is the same lesson the shader-patcher failure
		 * taught: a budget line turns an exhaustion report into a decision.
		 *
		 * LogInfo BEFORE LogError, deliberately. FNA hooks FNA3D's error callback
		 * to a managed function that throws, so FNA3D_LogError never returns and
		 * anything after it here is unreachable. */
		SceKernelFreeMemorySizeInfo freeInfo;

		FNA3D_LogInfo(
			"GXM: this driver is holding -- LPDDR %uK, LPDDR-uncached %uK,"
			" CDRAM %uK (peaks %uK / %uK / %uK)",
			(unsigned) (GXM_MemAllocated(GXM_MEM_LPDDR_RW) / 1024),
			(unsigned) (GXM_MemAllocated(GXM_MEM_LPDDR_RW_UNCACHED) / 1024),
			(unsigned) (GXM_MemAllocated(GXM_MEM_CDRAM_RW) / 1024),
			(unsigned) (GXM_MemPeakAllocated(GXM_MEM_LPDDR_RW) / 1024),
			(unsigned) (GXM_MemPeakAllocated(GXM_MEM_LPDDR_RW_UNCACHED) / 1024),
			(unsigned) (GXM_MemPeakAllocated(GXM_MEM_CDRAM_RW) / 1024)
		);
		{
			/* Slab occupancy separates "the pool is full" from "the slabs are
			 * fragmented", which need different fixes. */
			size_t cu = 0, cr = 0, lu = 0, lr = 0;
			int cs = 0, ls = 0;

			GXM_SubStats(GXM_MEM_CDRAM_RW, &cu, &cr, &cs);
			GXM_SubStats(GXM_MEM_LPDDR_RW, &lu, &lr, &ls);
			FNA3D_LogInfo(
				"GXM: texture slabs -- CDRAM %u slab(s) %uK used of %uK,"
				" main RAM %d slab(s) %uK used of %uK",
				(unsigned) cs, (unsigned) (cu / 1024), (unsigned) (cr / 1024),
				ls, (unsigned) (lu / 1024), (unsigned) (lr / 1024)
			);
		}
		freeInfo.size = sizeof (freeInfo);
		if (sceKernelGetFreeMemorySize (&freeInfo) == 0)
		{
			/* SIGNED: USER_RW comes back negative when the partition is
			 * over-subscribed, and an unsigned cast prints it as 4294965248K. */
			FNA3D_LogInfo(
				"GXM: kernel free -- USER_RW %dK, CDRAM %dK, phycont %dK;"
				" this request wanted %uK for %dx%d",
				(int) (freeInfo.size_user / 1024),
				(int) (freeInfo.size_cdram / 1024),
				(int) (freeInfo.size_phycont / 1024),
				(unsigned) (totalSize / 1024), width, height
			);
		}
		FNA3D_LogError("GXM: out of memory allocating a %dx%d texture", width, height);
		SDL_free(result);
		return NULL;
	}
	/* Do NOT zero a render target's memory from the CPU.
	 *
	 * This allocation is CPU-cached. Zeroing it dirties every cache line in it,
	 * and those lines are then written back over whatever the GPU renders --
	 * so the target reads as its last CPU-written contents forever after, with
	 * no error from anywhere. That is a silent, total failure of
	 * render-to-texture, and it presents as "the GPU never wrote the target":
	 * CPU readbacks return the stale cached bytes, and the composite that
	 * samples the target shows them too.
	 *
	 * A render target does not need zeroing anyway -- FNA clears it before use,
	 * and its usage is DISCARDCONTENTS. Sampled textures do need it, since a
	 * caller may upload only part of one. */
	{
		uint64_t t0 = (uint64_t) sceKernelGetProcessTimeWide();
		SDL_memset(result->data, 0, totalSize);
		g_texZeroUs += (uint64_t) sceKernelGetProcessTimeWide() - t0;
		g_texZeroBytes += totalSize;
		g_texZeroCount += 1;
	}

	result->dataSize = totalSize;
	g_texCreateUs += (uint64_t) sceKernelGetProcessTimeWide() - createT0;
	g_texCreateCount += 1;

	if (!isRenderTarget)
	{
		g_liveTextures += 1;
		g_liveTextureBytes += totalSize;
		/* Name the big ones. Live texture bytes measured 111.5 MiB against a
		 * staged startup set of 78.8 MiB, and the gap has to be textures that do
		 * not come from the packaged .cvtx containers -- uncompressed PNGs are the
		 * obvious candidate. One line each above 1 MiB is a handful of lines and
		 * identifies them by size, which is enough to match against the content. */
		if (totalSize >= 1024 * 1024)
		{
			FNA3D_LogInfo("GXM: large texture #%d: %dx%d fmt=%d -> %uK",
			              g_liveTextures, width, height, (int) format,
			              (unsigned) (totalSize / 1024));
		}
	}
	/* The game's dimensions, not the surface's: FNA, the sampler's normalised
	 * coordinates and every caller reason in these. physWidth/physHeight carry
	 * what was actually allocated. */
	result->width = logicalWidth;
	result->height = logicalHeight;
	result->physWidth = width;
	result->physHeight = height;
	result->levelCount = levelCount;
	result->format = format;
	result->isRenderTarget = isRenderTarget;
	result->isCube = isCube;
	result->rowPitch = FormatIsCompressed(format)
		? 0
		: (uint32_t) (isRenderTarget ? renderTargetPitch
		                            : TextureRowPitch(format, width));

	if (isCube)
	{
		texInitResult = sceGxmTextureInitCube(
			&result->texture, result->data, gxmFormat,
			(unsigned int) width, (unsigned int) height,
			(unsigned int) levelCount
		);
	}
	else if (FormatIsCompressed(format))
	{
		/* UBC (DXT) textures are swizzled on GXM, not linear -- vitaGL calls its
		 * compressed path "swizzled compressed texture" and never uses the
		 * linear type for them. Initialised as linear they sample as black.
		 * The arbitrary variant is used so non-power-of-two atlases work:
		 * Celeste's are not all POT, and padding every one of them to POT would
		 * cost far more memory than the port can spare. */
		texInitResult = sceGxmTextureInitSwizzledArbitrary(
			&result->texture, result->data, gxmFormat,
			(unsigned int) width, (unsigned int) height,
			(unsigned int) levelCount
		);
	}
	else if (isRenderTarget && GXM_INTERNAL_TiledTargets())
	{
		/* A tiled surface must be sampled as a tiled texture: the layout is a
		 * property of the bytes, and reading them back as linear would scramble
		 * the image rather than fail. Logical width and height are passed, not
		 * the tile-aligned ones -- GXM stores the real dimensions and knows the
		 * padding, so normalised UVs still address the image and not the pad
		 * rows. If composites come out skewed or show a strip of garbage at the
		 * edge, that assumption is what is wrong. */
		texInitResult = sceGxmTextureInitTiled(
			&result->texture, result->data, gxmFormat,
			(unsigned int) width, (unsigned int) height,
			(unsigned int) levelCount
		);
	}
	else
	{
		size_t pitch = result->rowPitch;
		size_t natural = (size_t) width * (size_t) FormatBytesPerBlock(format);

		if (pitch != natural)
		{
			/* Padded row: GXM needs the pitch spelled out. Strided textures
			 * support a single mip level only, which is fine -- FNA only asks
			 * for mips on power-of-two textures, whose rows are already
			 * aligned. */
			if (levelCount > 1)
			{
				FNA3D_LogWarn(
					"GXM: %dx%d format %d needs a padded row pitch, so only "
					"mip level 0 is available", width, height, (int) format
				);
			}
			texInitResult = sceGxmTextureInitLinearStrided(
				&result->texture, result->data, gxmFormat,
				(unsigned int) width, (unsigned int) height,
				(unsigned int) pitch
			);
		}
		else
		{
			texInitResult = sceGxmTextureInitLinear(
				&result->texture, result->data, gxmFormat,
				(unsigned int) width, (unsigned int) height,
				(unsigned int) levelCount
			);
		}
	}

	/* An init failure leaves the SceGxmTexture zeroed, and a zeroed texture
	 * samples as transparent black rather than faulting -- which is exactly how
	 * a rejected format/type pairing shows up on screen. Discarding this return
	 * code turns a diagnosable error into a silently black frame. */
	if (texInitResult < 0)
	{
		FNA3D_LogError(
			"GXM: texture init failed (0x%08X) for %dx%d fmt=%d gxm=0x%08X"
			" levels=%d cube=%d compressed=%d",
			(unsigned int) texInitResult, width, height, (int) format,
			(unsigned int) gxmFormat, levelCount, isCube,
			FormatIsCompressed(format)
		);
		GXM_SubFree(&result->mem);
		SDL_free(result);
		return NULL;
	}

	if (isRenderTarget)
	{
		SceGxmRenderTargetParams params;
		unsigned int driverMemSize = 0;
		int driverSizeResult;
		int driverAllocResult = SCE_UID_INVALID_UID;
		int targetResult;
		SDL_memset(&params, 0, sizeof(params));
		params.width = (uint16_t) width;
		params.height = (uint16_t) height;
		result->scenesPerFrame = GXM_INTERNAL_ScenesForTarget(width, height);
		params.scenesPerFrame = result->scenesPerFrame;
		params.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;

		/* SUPPLY GXM'S PER-TARGET MEMORY RATHER THAN LETTING IT FIND SOME.
		 *
		 * MEASURED REASON. sceGxmCreateRenderTarget reserves internal structures
		 * sized from the target's dimensions and scenesPerFrame, and with
		 * SCE_UID_INVALID_UID that comes out of sceGxm's own pool. On hardware that
		 * pool ran dry while a level was being built:
		 *
		 *     GXM: could not create a 384x244 render target
		 *
		 * -- on one of Celeste's small mirror buffers, because the two 1922x1082
		 * targets had already taken the bulk of it. The pool is not something this
		 * driver can grow, but the allocation can be moved out of it: the field
		 * wants an uncached LPDDR memblock, and the port has a partition it can ask.
		 *
		 * Raw and unmapped on purpose. GXM maps this itself, so it must not go
		 * through GXM_MemAlloc, which maps what it allocates.
		 *
		 * Falling back to SCE_UID_INVALID_UID is exactly the previous behaviour, so
		 * a refusal here cannot make anything worse than it already was. */
		result->rtDriverBlock = SCE_UID_INVALID_UID;
		driverSizeResult = sceGxmGetRenderTargetMemSize(&params, &driverMemSize);
		if (driverSizeResult >= 0 && driverMemSize > 0)
		{
			driverAllocResult = sceKernelAllocMemBlock(
				"cv_rt_driver",
				SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,
				(SceSize) ((driverMemSize + 0xFFFu) & ~0xFFFu),
				NULL
			);
			if (driverAllocResult >= 0)
			{
				result->rtDriverBlock = driverAllocResult;
			}
		}
		params.driverMemBlock = result->rtDriverBlock;

		targetResult = sceGxmCreateRenderTarget(&params, &result->renderTarget);
		if (targetResult < 0)
		{
			SceKernelFreeMemorySizeInfo available;
			SDL_memset(&available, 0, sizeof(available));
			available.size = sizeof(available);
			int freeResult = sceKernelGetFreeMemorySize(&available);
			FNA3D_LogInfo(
				"GXM: target allocation failed: %dx%d scenes=%u driver=%u bytes"
				" query=0x%08X alloc=0x%08X target=0x%08X"
				" free-query=0x%08X USER_RW=%dK CDRAM=%dK phycont=%dK",
				width, height, (unsigned) params.scenesPerFrame, driverMemSize,
				(unsigned) driverSizeResult, (unsigned) driverAllocResult,
				(unsigned) targetResult, (unsigned) freeResult,
				(int) (available.size_user / 1024),
				(int) (available.size_cdram / 1024),
				(int) (available.size_phycont / 1024)
			);
			/* LogError raises a managed exception; release ownership first. */
			if (result->rtDriverBlock >= 0)
			{
				sceKernelFreeMemBlock(result->rtDriverBlock);
			}
			GXM_SubFree(&result->mem);
			SDL_free(result);
			FNA3D_LogError("GXM: could not create a %dx%d render target (0x%08X)",
				width, height, (unsigned) targetResult);
			return NULL;
		}
		if (sceGxmSyncObjectCreate(&result->syncObject) < 0)
		{
			sceGxmDestroyRenderTarget(result->renderTarget);
			if (result->rtDriverBlock >= 0)
			{
				sceKernelFreeMemBlock(result->rtDriverBlock);
			}
			GXM_SubFree(&result->mem);
			SDL_free(result);
			FNA3D_LogError("GXM: could not create a render target sync object");
			return NULL;
		}
		/* As with sceGxmTextureInit*, a rejected surface init leaves the
		 * SceGxmColorSurface zeroed -- and a zeroed colour surface means the
		 * GPU renders the scene to nowhere, with no error at draw time. */
		if (sceGxmColorSurfaceInit(
			&result->colorSurface,
			XNAToGXM_ColorFormat(format),
			GXM_INTERNAL_TiledTargets() ? SCE_GXM_COLOR_SURFACE_TILED
			                            : SCE_GXM_COLOR_SURFACE_LINEAR,
			SCE_GXM_COLOR_SURFACE_SCALE_NONE,
			SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
			(unsigned int) width,
			(unsigned int) height,
			(unsigned int) (result->rowPitch / FormatBytesPerBlock(format)),
			result->data
		) < 0) {   /* stride in pixels; the pitch is the natural one */
			sceGxmSyncObjectDestroy(result->syncObject);
			sceGxmDestroyRenderTarget(result->renderTarget);
			if (result->rtDriverBlock >= 0)
			{
				sceKernelFreeMemBlock(result->rtDriverBlock);
			}
			GXM_SubFree(&result->mem);
			SDL_free(result);
			FNA3D_LogError(
				"GXM: colour surface init failed for the %dx%d render target "
				"(format %d)", width, height, (int) format
			);
			return NULL;
		}
		{
			/* Reports the classification the size decision above actually used,
			 * so the log stays a check on the behaviour rather than a parallel
			 * guess that could disagree with it. */
			const char *guess = result->effectName ? result->effectName : "?";
			if (result->effectName != NULL)
			{
				/* Already classified by the size decision above; leave it. */
			}
			else if (logicalWidth == 384 && logicalHeight == 244)
			{
				guess = "Mirror";
			}
			else if (logicalWidth == 512 && logicalHeight == 512)
			{
				guess = "SpeedRings";
			}
			else if (logicalWidth == 160 && logicalHeight == 160)
			{
				guess = "Lightning";
			}
			else if (logicalWidth == 1922 && logicalHeight == 1082)
			{
				guess = "Hud/Wipe";
			}
			else
			{
				renderer->rtSeqOther += 1;
			}
			FNA3D_LogInfo(
				"GXM: render target %dx%d (phys %dx%d) = %s -- colour surface %p pool %d",
				logicalWidth, logicalHeight, width, height, guess,
				sceGxmColorSurfaceGetData(&result->colorSurface), (int) result->mem.pool
			);
		}
	}

	return (FNA3D_Texture*) result;
}

static FNA3D_Texture* GXM_UNLOCKED_CreateTexture2D(
	FNA3D_Renderer *driverData,
	FNA3D_SurfaceFormat format,
	int32_t width,
	int32_t height,
	int32_t levelCount,
	uint8_t isRenderTarget
) {
	if (!isRenderTarget && levelCount == 1 && width >= 2 && height >= 2 &&
	    (format == FNA3D_SURFACEFORMAT_COLOR || format == FNA3D_SURFACEFORMAT_DXT1 ||
	     format == FNA3D_SURFACEFORMAT_DXT3 || format == FNA3D_SURFACEFORMAT_DXT5) &&
	    GXM_INTERNAL_HalfScaleWanted())
	{
		GXM_Texture *half = (GXM_Texture*) GXM_INTERNAL_CreateTexture(
			(GXM_Renderer*) driverData, FNA3D_SURFACEFORMAT_COLOR,
			(width + 1) / 2, (height + 1) / 2, 1, 0, 0
		);
		if (half != NULL)
		{
			half->width = width;
			half->height = height;
			half->halfFrom = (uint8_t) (format + 1);
			if (g_halfScaleTextures++ == 0)
				FNA3D_LogInfo("GXM: %dx%d (format %d) stored at half size; end-of-chapter art"
				              " is held this way (logged once)", width, height, (int) format);
		}
		return (FNA3D_Texture*) half;
	}
	return GXM_INTERNAL_CreateTexture(
		(GXM_Renderer*) driverData, format, width, height,
		levelCount, isRenderTarget, 0
	);
}

/* ---- half-size uploads ---------------------------------------------------- */

static void GXM_INTERNAL_SyncBeforeTextureWrite(GXM_Renderer *renderer, GXM_Texture *texture);

static void GXM_INTERNAL_Rgb565(uint16_t c, uint8_t *out)
{
	uint32_t r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
	out[0] = (uint8_t) ((r << 3) | (r >> 2));
	out[1] = (uint8_t) ((g << 2) | (g >> 4));
	out[2] = (uint8_t) ((b << 3) | (b >> 2));
}

/* One 4x4 block of a BC1/BC2/BC3 (DXT1/3/5) texture to RGBA, row-major. */
static void GXM_INTERNAL_DecodeBlock(FNA3D_SurfaceFormat format, const uint8_t *b, uint8_t out[16][4])
{
	uint8_t colours[4][4];
	const uint8_t *cb = (format == FNA3D_SURFACEFORMAT_DXT1) ? b : b + 8;
	uint16_t c0 = (uint16_t) (cb[0] | (cb[1] << 8)), c1 = (uint16_t) (cb[2] | (cb[3] << 8));
	uint32_t bits = (uint32_t) cb[4] | ((uint32_t) cb[5] << 8) | ((uint32_t) cb[6] << 16) | ((uint32_t) cb[7] << 24);
	int i, k;
	GXM_INTERNAL_Rgb565(c0, colours[0]);
	GXM_INTERNAL_Rgb565(c1, colours[1]);
	colours[0][3] = colours[1][3] = colours[2][3] = colours[3][3] = 255;
	if (format != FNA3D_SURFACEFORMAT_DXT1 || c0 > c1)
	{
		for (k = 0; k < 3; k++)
		{
			colours[2][k] = (uint8_t) ((2 * colours[0][k] + colours[1][k]) / 3);
			colours[3][k] = (uint8_t) ((colours[0][k] + 2 * colours[1][k]) / 3);
		}
	}
	else
	{
		for (k = 0; k < 3; k++)
		{
			colours[2][k] = (uint8_t) ((colours[0][k] + colours[1][k]) / 2);
			colours[3][k] = 0;
		}
		colours[3][3] = 0;
	}
	for (i = 0; i < 16; i++)
		SDL_memcpy(out[i], colours[(bits >> (2 * i)) & 3], 4);
	if (format == FNA3D_SURFACEFORMAT_DXT3)
	{
		for (i = 0; i < 16; i++)
			out[i][3] = (uint8_t) (((b[i / 2] >> ((i & 1) * 4)) & 15) * 17);
	}
	else if (format == FNA3D_SURFACEFORMAT_DXT5)
	{
		uint8_t a[8];
		uint64_t abits = 0;
		a[0] = b[0];
		a[1] = b[1];
		for (k = 0; k < 6; k++)
			abits |= (uint64_t) b[2 + k] << (8 * k);
		if (a[0] > a[1])
			for (k = 1; k < 7; k++)
				a[k + 1] = (uint8_t) (((7 - k) * a[0] + k * a[1]) / 7);
		else
		{
			for (k = 1; k < 5; k++)
				a[k + 1] = (uint8_t) (((5 - k) * a[0] + k * a[1]) / 5);
			a[6] = 0;
			a[7] = 255;
		}
		for (i = 0; i < 16; i++)
			out[i][3] = a[(abits >> (3 * i)) & 7];
	}
}

/* Upload a full-size rect into a half-size texture: decode a band of rows (a
 * block row for compressed data), then average each 2x2 into one texel. */
static void GXM_INTERNAL_UploadHalf(
	GXM_Renderer *renderer,
	GXM_Texture *tex,
	int32_t x, int32_t y, int32_t w, int32_t h,
	int32_t level,
	const uint8_t *src,
	int32_t dataLength
) {
	static uint8_t *band;
	static size_t bandCap;
	FNA3D_SurfaceFormat from = (FNA3D_SurfaceFormat) (tex->halfFrom - 1);
	int compressed = FormatIsCompressed(from);
	int32_t bandRows = compressed ? 4 : 2, by, bx, r, c;
	int32_t blocksWide = (w + 3) / 4, blockBytes = compressed ? FormatBytesPerBlock(from) : 0;
	size_t need = (size_t) ((w + 3) & ~3) * 4u * 4u;
	if (level != 0 || (x & 1) || (y & 1) || w <= 0 || h <= 0 ||
	    x + w > tex->width || y + h > tex->height ||
	    (size_t) dataLength < TextureLevelLinearSize(from, w, h))
	{
		FNA3D_LogWarn("GXM: half-size texture upload of %dx%d at %d,%d (level %d) not supported",
		              w, h, x, y, level);
		return;
	}
	if (bandCap < need)
	{
		SDL_free(band);
		band = (uint8_t*) SDL_malloc(need);
		bandCap = band ? need : 0;
		if (!band)
		{
			FNA3D_LogError("GXM: out of memory for a half-size texture upload");
			return;
		}
	}
	GXM_INTERNAL_SyncBeforeTextureWrite(renderer, tex);
	for (by = 0; by < h; by += bandRows)
	{
		int32_t rows = (h - by < bandRows) ? h - by : bandRows;
		size_t stride = (size_t) w * 4u;
		if (compressed)
		{
			uint8_t block[16][4];
			const uint8_t *row = src + (size_t) (by / 4) * blocksWide * blockBytes;
			for (bx = 0; bx < blocksWide; bx++)
			{
				GXM_INTERNAL_DecodeBlock(from, row + (size_t) bx * blockBytes, block);
				for (r = 0; r < rows; r++)
					for (c = 0; c < 4 && bx * 4 + c < w; c++)
						SDL_memcpy(band + r * stride + (size_t) (bx * 4 + c) * 4u, block[r * 4 + c], 4);
			}
		}
		else
		{
			for (r = 0; r < rows; r++)
				SDL_memcpy(band + r * stride, src + (size_t) (by + r) * stride, stride);
		}
		for (r = 0; 2 * r < rows; r++)
		{
			const uint8_t *r0 = band + (size_t) (2 * r) * stride;
			const uint8_t *r1 = band + (size_t) ((2 * r + 1 < rows) ? 2 * r + 1 : 2 * r) * stride;
			int32_t oy = (y + by) / 2 + r;
			uint8_t *dst;
			if (oy >= tex->physHeight)
				break;
			dst = (uint8_t*) tex->data + (size_t) oy * tex->rowPitch + (size_t) (x / 2) * 4u;
			for (c = 0; 2 * c < w && x / 2 + c < tex->physWidth; c++)
			{
				int32_t c0 = 2 * c, c1 = (2 * c + 1 < w) ? 2 * c + 1 : 2 * c, k;
				for (k = 0; k < 4; k++)
					dst[c * 4 + k] = (uint8_t) ((r0[c0 * 4 + k] + r0[c1 * 4 + k] +
					                             r1[c0 * 4 + k] + r1[c1 * 4 + k] + 2) >> 2);
			}
		}
	}
}

static FNA3D_Texture* GXM_CreateTexture3D(
	FNA3D_Renderer *driverData,
	FNA3D_SurfaceFormat format,
	int32_t width,
	int32_t height,
	int32_t depth,
	int32_t levelCount
) {
	(void) driverData; (void) format; (void) width; (void) height;
	(void) depth; (void) levelCount;
	/* GXM has no volume texture type at all. Celeste never creates one. */
	FNA3D_LogError("GXM: 3D textures are not supported by sceGxm");
	return NULL;
}

static FNA3D_Texture* GXM_UNLOCKED_CreateTextureCube(
	FNA3D_Renderer *driverData,
	FNA3D_SurfaceFormat format,
	int32_t size,
	int32_t levelCount,
	uint8_t isRenderTarget
) {
	(void) driverData; (void) format; (void) size;
	(void) levelCount; (void) isRenderTarget;
	/* GXM's only cube layouts (SCE_GXM_TEXTURE_CUBE and _CUBE_ARBITRARY) are
	 * swizzled types, but this driver's upload path writes row-linear
	 * scanlines, so every face would sample as a shuffled image. The correct
	 * swizzled write is not something to guess at with no hardware to check it
	 * against, and Celeste creates no cube textures, so this fails honestly
	 * instead of rendering garbage. */
	FNA3D_LogError("GXM: cube textures are not implemented");
	return NULL;
}

static void GXM_UNLOCKED_AddDisposeTexture(FNA3D_Renderer *driverData, FNA3D_Texture *texture)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Texture *tex = (GXM_Texture*) texture;
	uint32_t slot;

	if (tex == NULL)
	{
		return;
	}

	/* Forget any deferred binding of this texture before it is freed.
	 *
	 * GXM_INTERNAL_DeferTexBind records a RAW POINTER in pendingFragTex/pendingVertTex
	 * and the entry is never cleared -- it is re-applied ahead of every draw until the
	 * slot is set to something else. If the texture is disposed while an entry still
	 * points at it, the next flush calls sceGxmSetFragmentTexture on freed memory and
	 * the draw samples whatever now occupies it, which renders as garbage rather than
	 * failing. Nothing forced the issue while every sprite came from one long-lived
	 * atlas page, but Celeste builds the Portraits atlas with PackerNoAtlas, so each
	 * portrait frame is its own short-lived VirtualTexture. */
	for (slot = 0; slot < GXM_MAX_TEXUNITS; slot += 1)
	{
		if (renderer->pendingFragTex[slot] == tex)
		{
			renderer->pendingFragTex[slot] = NULL;
			renderer->pendingFragMask &= ~(1u << slot);
		}
		if (renderer->pendingVertTex[slot] == tex)
		{
			renderer->pendingVertTex[slot] = NULL;
			renderer->pendingVertMask &= ~(1u << slot);
		}
	}
	if (renderer->tracedTexture == tex)
	{
		renderer->tracedTexture = NULL;
	}

	/* The GPU may still be reading this texture from a queued scene. */
	if (renderer->sceneActive)
	{
		GXM_INTERNAL_EndScene(renderer);
	}
	GXM_INTERNAL_Finish(renderer);

	if (tex->renderTarget != NULL)
	{
		sceGxmDestroyRenderTarget(tex->renderTarget);
	}
	if (tex->syncObject != NULL)
	{
		sceGxmSyncObjectDestroy(tex->syncObject);
	}
	/* Nothing to free for depth: a depth-less target's surface descriptor points
	 * into the renderer's shared scratch planes, which outlive every texture. */
	if (tex->rtDriverBlock > 0)
	{
		/* GXM's per-target structures, if this driver supplied them. Freed after
		 * sceGxmDestroyRenderTarget above, which is what stops using them. */
		sceKernelFreeMemBlock(tex->rtDriverBlock);
		tex->rtDriverBlock = SCE_UID_INVALID_UID;
	}
	if (!tex->isRenderTarget)
	{
		g_liveTextures -= 1;
		if (g_liveTextureBytes >= tex->dataSize)
			g_liveTextureBytes -= tex->dataSize;
	}
	GXM_SubFree(&tex->mem);
	SDL_free(tex);
}

/* Offset of a mip level within a texture allocation. */
static size_t GXM_INTERNAL_LevelOffset(
	FNA3D_SurfaceFormat format,
	int32_t width,
	int32_t height,
	int32_t level
) {
	size_t offset = 0;
	int32_t i, w = width, h = height;
	for (i = 0; i < level; i += 1)
	{
		offset += TextureLevelSize(format, w, h);
		if (w > 1) w /= 2;
		if (h > 1) h /= 2;
	}
	return offset;
}

static void GXM_INTERNAL_CopyTextureRegion(
	GXM_Texture *tex,
	int32_t x, int32_t y, int32_t w, int32_t h,
	int32_t level,
	int32_t faceIndex,
	void *data,
	int32_t dataLength,
	uint8_t upload
) {
	uint8_t *dst;
	uint8_t *src = (uint8_t*) data;
	int32_t levelWidth = tex->width >> level;
	int32_t levelHeight = tex->height >> level;

	/* A downscaled hires target holds fewer pixels than its logical size claims,
	 * so a readback would be wrong. Celeste never reads these back; say so
	 * loudly rather than return quietly incorrect data. */
	if (tex->physWidth != tex->width || tex->physHeight != tex->height)
	{
		FNA3D_LogWarn(
			"GXM: reading back a %dx%d render target that is stored at %dx%d; "
			"the data will not match the requested size",
			tex->width, tex->height, tex->physWidth, tex->physHeight
		);
	}
	int32_t bpb = FormatBytesPerBlock(tex->format);
	int32_t row;

	if (levelWidth < 1) levelWidth = 1;
	if (levelHeight < 1) levelHeight = 1;

	/* The caller's buffer holds the rect in linear form. A buffer too small for
	 * it would be read off the end, so refuse instead. */
	if ((size_t) dataLength < TextureLevelLinearSize(tex->format, w, h))
	{
		FNA3D_LogError(
			"GXM: %s buffer is %d bytes, too small for a %dx%d rect in format %d",
			upload ? "upload" : "readback", dataLength, w, h, (int) tex->format
		);
		return;
	}

	dst = ((uint8_t*) tex->data) +
	      ((size_t) faceIndex * (tex->dataSize / (tex->isCube ? 6 : 1))) +
	      GXM_INTERNAL_LevelOffset(tex->format, tex->width, tex->height, level);

	if (FormatIsCompressed(tex->format))
	{
		/* Compressed levels are stored swizzled, so a block row is not
		 * contiguous in the destination and cannot be memcpy'd. The rect is
		 * given in texels; the swizzler works in blocks. */
		uint32_t levelBw, levelBh, rectBw, rectBh;

		BlockExtent(levelWidth, levelHeight, &levelBw, &levelBh);
		BlockExtent(w, h, &rectBw, &rectBh);

		if (upload)
		{
			{
				uint64_t swzT0 = (uint64_t) sceKernelGetProcessTimeWide();
				GXM_SwizzleRect(
					dst, src, levelBw, levelBh,
					(uint32_t) (x / 4), (uint32_t) (y / 4), rectBw, rectBh,
					rectBw, (uint32_t) bpb
				);
				g_texSwizzleUs +=
					(uint64_t) sceKernelGetProcessTimeWide() - swzT0;
			}
		}
		else
		{
			GXM_UnswizzleRect(
				src, dst, levelBw, levelBh,
				(uint32_t) (x / 4), (uint32_t) (y / 4), rectBw, rectBh,
				rectBw, (uint32_t) bpb
			);
		}
		(void) row;
		return;
	}

	{
		int32_t srcPitch = w * bpb;
		int32_t dstPitch = (int32_t) (level == 0 && tex->rowPitch != 0
			? tex->rowPitch
			: TextureRowPitch(tex->format, levelWidth));
		dst += ((size_t) y * dstPitch) + ((size_t) x * bpb);
		if (x == 0 && w == levelWidth && (int32_t) (srcPitch * h) <= dataLength)
		{
			/* Whole rows: one copy. This is the common case for atlas uploads. */
			if (upload) SDL_memcpy(dst, src, (size_t) srcPitch * h);
			else        SDL_memcpy(src, dst, (size_t) srcPitch * h);
			return;
		}
		for (row = 0; row < h; row += 1)
		{
			if (upload) SDL_memcpy(dst + (row * dstPitch), src + (row * srcPitch), srcPitch);
			else        SDL_memcpy(src + (row * srcPitch), dst + (row * dstPitch), srcPitch);
		}
	}
}

/* Texture memory is written by the CPU straight into a GPU-mapped allocation,
 * so an upload to a texture a queued scene is still sampling would tear. GXM
 * has no staging-buffer path here, so the scene is closed and the GPU drained
 * first.
 *
 * Only when the texture could actually be in flight, though. A texture the GPU
 * has never sampled cannot be, and that covers every upload during a load:
 * create, fill, draw with it much later. Skipping the stall there is not just an
 * optimisation. These uploads come from Celeste's loader threads (see
 * GXM_Renderer.contextLock), and ending the render thread's scene from another
 * thread cost a frame's draws outright: sceGxmDraw failed with
 * NOT_WITHIN_SCENE, FNA turned the driver's error into a managed exception, and
 * the game died -- observed once, mid-load, on the fourth run of the same
 * build. Even serialised it would split the frame into a new scene per upload,
 * and a render target is created for a fixed number of scenes per frame. */
static void GXM_INTERNAL_SyncBeforeTextureWrite(
	GXM_Renderer *renderer,
	GXM_Texture *texture
) {
	if (texture != NULL &&
	    (texture->lastUseFrame == 0 ||
	     (renderer->frameIndex - texture->lastUseFrame) > GXM_DISPLAY_MAX_PENDING))
	{
		return;
	}
	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);
}

static void GXM_UNLOCKED_SetTextureData2D(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x, int32_t y, int32_t w, int32_t h,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	/* Says out loud that the device lock is load-bearing. If uploads ever stop
	 * arriving from Celeste's loader threads this line stops appearing, and the
	 * reasoning in the thread-safety section can be revisited on evidence
	 * rather than on memory. */
	if (SDL_ThreadID() != renderer->deviceThread && !renderer->notedForeignThread)
	{
		renderer->notedForeignThread = 1;
		FNA3D_LogInfo(
			"GXM: texture uploads are arriving from a thread other than the one"
			" that created the device; the device lock is load-bearing"
			" (reported once)"
		);
	}

	if (texture != NULL && ((GXM_Texture*) texture)->halfFrom)
	{
		GXM_INTERNAL_UploadHalf(renderer, (GXM_Texture*) texture, x, y, w, h, level,
		                        (const uint8_t*) data, dataLength);
		return;
	}
	GXM_INTERNAL_SyncBeforeTextureWrite(renderer, (GXM_Texture*) texture);
	GXM_INTERNAL_CopyTextureRegion(
		(GXM_Texture*) texture, x, y, w, h, level, 0, data, dataLength, 1
	);
}

static void GXM_SetTextureData3D(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x, int32_t y, int32_t z,
	int32_t w, int32_t h, int32_t d,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	(void) driverData; (void) texture; (void) x; (void) y; (void) z;
	(void) w; (void) h; (void) d; (void) level; (void) data; (void) dataLength;
	FNA3D_LogError("GXM: 3D textures are not supported by sceGxm");
}

static void GXM_UNLOCKED_SetTextureDataCube(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x, int32_t y, int32_t w, int32_t h,
	FNA3D_CubeMapFace cubeMapFace,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_INTERNAL_SyncBeforeTextureWrite(
		(GXM_Renderer*) driverData, (GXM_Texture*) texture
	);
	GXM_INTERNAL_CopyTextureRegion(
		(GXM_Texture*) texture, x, y, w, h, level,
		(int32_t) cubeMapFace, data, dataLength, 1
	);
}

static void GXM_UNLOCKED_SetTextureDataYUV(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *y, FNA3D_Texture *u, FNA3D_Texture *v,
	int32_t yWidth, int32_t yHeight,
	int32_t uvWidth, int32_t uvHeight,
	void *data,
	int32_t dataLength
) {
	uint8_t *src = (uint8_t*) data;
	(void) dataLength;

	/* Three textures, so no single one of them can carry the decision: the
	 * unconditional form covers all three. */
	GXM_INTERNAL_SyncBeforeTextureWrite((GXM_Renderer*) driverData, NULL);

	/* Used only by FNA's Theorafile video path. Celeste ships no video, but
	 * the planes are trivially separable so support it anyway. */
	GXM_INTERNAL_CopyTextureRegion(
		(GXM_Texture*) y, 0, 0, yWidth, yHeight, 0, 0, src, yWidth * yHeight, 1
	);
	src += yWidth * yHeight;
	GXM_INTERNAL_CopyTextureRegion(
		(GXM_Texture*) u, 0, 0, uvWidth, uvHeight, 0, 0, src, uvWidth * uvHeight, 1
	);
	src += uvWidth * uvHeight;
	GXM_INTERNAL_CopyTextureRegion(
		(GXM_Texture*) v, 0, 0, uvWidth, uvHeight, 0, 0, src, uvWidth * uvHeight, 1
	);
}

static void GXM_UNLOCKED_GetTextureData2D(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x, int32_t y, int32_t w, int32_t h,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	if (texture != NULL && ((GXM_Texture*) texture)->halfFrom)
	{
		FNA3D_LogWarn("GXM: reading back a texture stored at half size; returning zeros");
		SDL_memset(data, 0, (size_t) dataLength);
		return;
	}
	/* The texture may be a render target the GPU has not finished writing. */
	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);
	GXM_INTERNAL_CopyTextureRegion(
		(GXM_Texture*) texture, x, y, w, h, level, 0, data, dataLength, 0
	);
}

static void GXM_GetTextureData3D(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x, int32_t y, int32_t z,
	int32_t w, int32_t h, int32_t d,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	(void) driverData; (void) texture; (void) x; (void) y; (void) z;
	(void) w; (void) h; (void) d; (void) level; (void) data; (void) dataLength;
	FNA3D_LogError("GXM: 3D textures are not supported by sceGxm");
}

static void GXM_UNLOCKED_GetTextureDataCube(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x, int32_t y, int32_t w, int32_t h,
	FNA3D_CubeMapFace cubeMapFace,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);
	GXM_INTERNAL_CopyTextureRegion(
		(GXM_Texture*) texture, x, y, w, h, level,
		(int32_t) cubeMapFace, data, dataLength, 0
	);
}

/* ----------------------------------------------------------- renderbuffers */

static FNA3D_Renderbuffer* GXM_UNLOCKED_GenColorRenderbuffer(
	FNA3D_Renderer *driverData,
	int32_t width,
	int32_t height,
	FNA3D_SurfaceFormat format,
	int32_t multiSampleCount,
	FNA3D_Texture *texture
) {
	GXM_Renderbuffer *result;
	(void) driverData; (void) texture;

	/* Without MSAA a colour renderbuffer is just bookkeeping: rendering goes
	 * straight into the target texture's own surface. */
	result = (GXM_Renderbuffer*) SDL_malloc(sizeof(GXM_Renderbuffer));
	SDL_memset(result, 0, sizeof(GXM_Renderbuffer));
	result->isDepth = 0;
	result->colorFormat = format;
	result->width = width;
	result->height = height;
	result->multiSampleCount = multiSampleCount;
	if (multiSampleCount > 1)
	{
		FNA3D_LogWarn("GXM: multisampling is not implemented, ignoring %dx MSAA",
		              multiSampleCount);
	}
	return (FNA3D_Renderbuffer*) result;
}


static FNA3D_Renderbuffer* GXM_UNLOCKED_GenDepthStencilRenderbuffer(
	FNA3D_Renderer *driverData,
	int32_t width,
	int32_t height,
	FNA3D_DepthFormat format,
	int32_t multiSampleCount
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Renderbuffer *result;
	uint32_t alignedWidth, alignedHeight;

	result = (GXM_Renderbuffer*) SDL_malloc(sizeof(GXM_Renderbuffer));
	SDL_memset(result, 0, sizeof(GXM_Renderbuffer));
	result->isDepth = 1;
	result->depthFormat = format;
	result->width = width;
	result->height = height;
	result->multiSampleCount = multiSampleCount;

	/* Depth surfaces are tiled: the allocation is rounded to whole 32x32 tiles
	 * and the stride is measured in samples, not bytes. */
	alignedWidth = ((uint32_t) width + (SCE_GXM_TILE_SIZEX - 1))
	               & ~(SCE_GXM_TILE_SIZEX - 1);
	alignedHeight = ((uint32_t) height + (SCE_GXM_TILE_SIZEY - 1))
	                & ~(SCE_GXM_TILE_SIZEY - 1);
	result->alignedWidth = alignedWidth;
	result->samples = (size_t) alignedWidth * alignedHeight;

	/* BORROWS THE SHARED PLANES. It used to allocate its own, and at 1922x1082
	 * that is 10.6 MiB for a target the game asks depth on -- Celeste asks for
	 * exactly two, MountainModel's "mountain-a" and WaveDashPresentation's buffer.
	 * With the depth-less targets already sharing a plane of the same size, the
	 * driver was holding two ~10 MiB planes, and level construction ran out of
	 * memory on the second one (see docs/mono-port.md).
	 *
	 * WHY SHARING IS SAFE NOW, WHEN IT WOULD NOT HAVE BEEN BEFORE. Depth-less
	 * scenes bind the shared plane with force-load AND force-store disabled, so the
	 * GPU never reads or writes that memory -- their tiles start from the surface's
	 * background values instead. The memory's contents are therefore irrelevant to
	 * every depth-less target, which leaves real-depth scenes as its only user, and
	 * only one of those is ever bound at a time. Before force-load/store was turned
	 * off, the plane's primed pattern was load-bearing and this would have
	 * destroyed it.
	 *
	 * The surface itself is built at bind time, not here: the shared planes can
	 * grow, and a descriptor built now would point at freed memory afterwards. */
	if (!GXM_INTERNAL_EnsureScratchDepth(renderer, result->samples))
	{
		FNA3D_LogError(
			"GXM: no room for a %dx%d depth buffer even shared", width, height
		);
		SDL_free(result);
		return NULL;
	}
	return (FNA3D_Renderbuffer*) result;
}

/* Point a real-depth renderbuffer's surface at the shared planes.
 *
 * Called at bind time because the planes move when they grow. Returns 0 only if
 * the planes could not be made large enough, which the caller reports. */
static uint8_t GXM_INTERNAL_EnsureRenderbufferDepth(
	GXM_Renderer *renderer,
	GXM_Renderbuffer *depth
) {
	SceGxmDepthStencilFormat dsFormat;

	if (!GXM_INTERNAL_EnsureScratchDepth(renderer, depth->samples))
	{
		return 0;
	}
	if (depth->depthGen == renderer->scratchGen)
	{
		return 1;
	}

	/* DF32M_S8 is the SEPARATE-plane depth+stencil format, so a stencil pointer is
	 * only meaningful for it; the other two formats get NULL and never touch the
	 * stencil plane. */
	if (depth->depthFormat == FNA3D_DEPTHFORMAT_D16)
	{
		dsFormat = SCE_GXM_DEPTH_STENCIL_FORMAT_D16;
	}
	else if (depth->depthFormat == FNA3D_DEPTHFORMAT_D24)
	{
		dsFormat = SCE_GXM_DEPTH_STENCIL_FORMAT_DF32M;
	}
	else
	{
		dsFormat = SCE_GXM_DEPTH_STENCIL_FORMAT_DF32M_S8;
	}

	if (sceGxmDepthStencilSurfaceInit(
		&depth->surface,
		dsFormat,
		SCE_GXM_DEPTH_STENCIL_SURFACE_TILED,
		(unsigned int) depth->alignedWidth,
		renderer->scratchDepthData,
		(dsFormat == SCE_GXM_DEPTH_STENCIL_FORMAT_DF32M_S8)
			? renderer->scratchStencilData : NULL
	) < 0) {
		FNA3D_LogError("GXM: sceGxmDepthStencilSurfaceInit failed for a renderbuffer");
		return 0;
	}
	depth->depthData = renderer->scratchDepthData;
	depth->stencilData = renderer->scratchStencilData;
	depth->depthGen = renderer->scratchGen;
	return 1;
}

static void GXM_UNLOCKED_AddDisposeRenderbuffer(
	FNA3D_Renderer *driverData,
	FNA3D_Renderbuffer *renderbuffer
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Renderbuffer *buffer = (GXM_Renderbuffer*) renderbuffer;

	if (buffer == NULL)
	{
		return;
	}
	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);

	/* Nothing to free: a real-depth renderbuffer borrows the renderer's shared
	 * planes rather than owning memory, and those outlive every renderbuffer.
	 * The uids are left at 0 by the generator for exactly this reason. */
	if (renderer->lastDepthRenderbuffer == (void*) buffer)
	{
		renderer->lastDepthRenderbuffer = NULL;
	}
	SDL_free(buffer);
}

/* ----------------------------------------------------------------- buffers */

/* Appends one freshly allocated slot. Returns its index, or -1. */
static int32_t GXM_INTERNAL_AddBufferSlot(GXM_Buffer *buffer)
{
	void *data;

	if (buffer->slotCount == buffer->slotCapacity)
	{
		int32_t capacity = buffer->slotCapacity ? (buffer->slotCapacity * 2) : 4;
		void **slotData = (void**) SDL_realloc(buffer->slotData, sizeof(void*) * capacity);
		GXM_SubHandle *slotMem = (GXM_SubHandle*) SDL_realloc(
			buffer->slotMem, sizeof(GXM_SubHandle) * capacity);
		uint32_t *slotFrame =
			(uint32_t*) SDL_realloc(buffer->slotFrame, sizeof(uint32_t) * capacity);
		if (slotData == NULL || slotMem == NULL || slotFrame == NULL)
		{
			/* Keep whichever reallocs succeeded; they are all still valid. */
			if (slotData) buffer->slotData = slotData;
			if (slotMem) buffer->slotMem = slotMem;
			if (slotFrame) buffer->slotFrame = slotFrame;
			return -1;
		}
		buffer->slotData = slotData;
		buffer->slotMem = slotMem;
		buffer->slotFrame = slotFrame;
		buffer->slotCapacity = capacity;
	}

	/* Static buffers prefer CDRAM, dynamic ones stay in cached main RAM.
	 *
	 * The split is about who writes them. A dynamic buffer is rewritten by the
	 * CPU every frame -- SpriteBatch's vertices -- and CDRAM's CPU writes are
	 * slow, so those belong in cached main RAM. A static buffer is written once
	 * and then only read by the GPU, which is exactly what CDRAM is for.
	 *
	 * Measured reason for caring: main RAM is the contended partition, and after
	 * the texture suballocator freed CDRAM the first thing to fail on hardware
	 * was a 2005080-byte static buffer -- the mountain model's vertices -- while
	 * CDRAM had room. The game survived it (Celeste logged the exception and kept
	 * running) but the mountain would not have drawn.
	 *
	 * Falls back to main RAM rather than failing, since CDRAM is also finite. */
	/* Through the suballocator, not GXM_MemAlloc.
	 *
	 * This paid a full 256 KiB CDRAM memblock per renamed slot -- a 5 KiB static
	 * index buffer cost 256 KiB, which is precisely the rounding the suballocator
	 * exists to eliminate. The attribs here are READ-only rather than READ|WRITE,
	 * so these get their own slab family and do not fragment the texture slabs. */
	data = NULL;
	if (!buffer->dynamic)
	{
		data = GXM_SubAlloc(
			GXM_MEM_CDRAM_RW,
			(size_t) buffer->size,
			(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ,
			&buffer->slotMem[buffer->slotCount]
		);
	}
	if (data == NULL)
	{
		data = GXM_SubAlloc(
			GXM_MEM_LPDDR_RW,
			(size_t) buffer->size,
			(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ,
			&buffer->slotMem[buffer->slotCount]
		);
	}
	if (data == NULL)
	{
		return -1;
	}

	buffer->slotData[buffer->slotCount] = data;

	buffer->slotFrame[buffer->slotCount] = 0;
	g_bufferSlots += 1;
	g_bufferBytes += buffer->slotMem[buffer->slotCount].size;
	if (buffer->dynamic)
		g_dynamicBufferBytes += buffer->slotMem[buffer->slotCount].size;
	buffer->slotCount += 1;
	if (buffer->slotCount >= 32 && (buffer->slotCount & (buffer->slotCount - 1)) == 0)
	{
		FNA3D_LogInfo("GXM: buffer copies size=%d dynamic=%d slots=%d total=%uK",
			buffer->size, buffer->dynamic, buffer->slotCount,
			(unsigned) ((size_t) buffer->size * buffer->slotCount / 1024));
	}
	return buffer->slotCount - 1;
}

/* Moves the buffer to a slot the GPU is finished with, growing if needed. */
static void GXM_INTERNAL_RenameBuffer(GXM_Renderer *renderer, GXM_Buffer *buffer)
{
	int32_t i, candidate, next = -1;

	for (i = 1; i <= buffer->slotCount; i += 1)
	{
		candidate = (buffer->slotIndex + i) % buffer->slotCount;
		if ((renderer->frameIndex - buffer->slotFrame[candidate]) > GXM_DISPLAY_MAX_PENDING)
		{
			next = candidate;
			break;
		}
	}

	if (next < 0)
	{
		next = GXM_INTERNAL_AddBufferSlot(buffer);
	}
	if (next < 0)
	{
		/* Out of GPU-mapped memory. Correctness over frame rate: drain the GPU
		 * so every existing slot becomes reusable. */
		FNA3D_LogWarn("GXM: buffer renaming ran out of memory, draining the GPU");
		GXM_INTERNAL_EndScene(renderer);
		GXM_INTERNAL_Finish(renderer);
		for (i = 0; i < buffer->slotCount; i += 1)
		{
			buffer->slotFrame[i] = 0;
		}
		next = (buffer->slotIndex + 1) % buffer->slotCount;
	}

	buffer->slotIndex = next;
	buffer->slotFrame[next] = renderer->frameIndex;
}

/* The live slot's base address. */
static uint8_t* GXM_INTERNAL_BufferData(GXM_Renderer *renderer, GXM_Buffer *buffer)
{
	/* Stamp on use as well as on write: a buffer filled once with Discard and
	 * then drawn across many frames is legal XNA, and must not have its slot
	 * recycled while still bound. */
	buffer->slotFrame[buffer->slotIndex] = renderer->frameIndex;
	return (uint8_t*) buffer->slotData[buffer->slotIndex];
}

static FNA3D_Buffer* GXM_INTERNAL_CreateBuffer(
	uint8_t dynamic,
	int32_t sizeInBytes
) {
	GXM_Buffer *result = (GXM_Buffer*) SDL_malloc(sizeof(GXM_Buffer));
	SDL_memset(result, 0, sizeof(GXM_Buffer));

	result->size = sizeInBytes;
	result->dynamic = dynamic;

	if (GXM_INTERNAL_AddBufferSlot(result) < 0)
	{
		FNA3D_LogError("GXM: out of memory allocating a %d byte buffer", sizeInBytes);
		SDL_free(result->slotData);
		SDL_free(result->slotMem);
		SDL_free(result->slotFrame);
		SDL_free(result);
		return NULL;
	}
	return (FNA3D_Buffer*) result;
}

static FNA3D_Buffer* GXM_UNLOCKED_GenVertexBuffer(
	FNA3D_Renderer *driverData,
	uint8_t dynamic,
	FNA3D_BufferUsage usage,
	int32_t sizeInBytes
) {
	(void) driverData; (void) usage;
	return GXM_INTERNAL_CreateBuffer(dynamic, sizeInBytes);
}

static FNA3D_Buffer* GXM_UNLOCKED_GenIndexBuffer(
	FNA3D_Renderer *driverData,
	uint8_t dynamic,
	FNA3D_BufferUsage usage,
	int32_t sizeInBytes
) {
	(void) driverData; (void) usage;
	return GXM_INTERNAL_CreateBuffer(dynamic, sizeInBytes);
}

static void GXM_INTERNAL_DisposeBuffer(GXM_Renderer *renderer, GXM_Buffer *buffer)
{
	int32_t i;

	if (buffer == NULL)
	{
		return;
	}
	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);
	for (i = 0; i < buffer->slotCount; i += 1)
	{
		g_bufferSlots -= 1;
		g_bufferBytes -= buffer->slotMem[i].size;
		if (buffer->dynamic)
			g_dynamicBufferBytes -= buffer->slotMem[i].size;
		GXM_SubFree(&buffer->slotMem[i]);
	}
	SDL_free(buffer->slotData);
	SDL_free(buffer->slotMem);
	SDL_free(buffer->slotFrame);
	SDL_free(buffer);
}

static void GXM_UNLOCKED_AddDisposeVertexBuffer(FNA3D_Renderer *driverData, FNA3D_Buffer *buffer)
{
	GXM_INTERNAL_DisposeBuffer((GXM_Renderer*) driverData, (GXM_Buffer*) buffer);
}

static void GXM_UNLOCKED_AddDisposeIndexBuffer(FNA3D_Renderer *driverData, FNA3D_Buffer *buffer)
{
	GXM_INTERNAL_DisposeBuffer((GXM_Renderer*) driverData, (GXM_Buffer*) buffer);
}

static void GXM_INTERNAL_SetBufferData(
	GXM_Renderer *renderer,
	GXM_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t dataLength,
	FNA3D_SetDataOptions options
) {
	int profile = GXM_INTERNAL_ProfileWanted();
	uint64_t uploadStartUs = profile ? (uint64_t) sceKernelGetProcessTimeWide() : 0;
	uint8_t *dst;

	if (options == FNA3D_SETDATAOPTIONS_DISCARD && buffer->dynamic)
	{
		GXM_INTERNAL_RenameBuffer(renderer, buffer);
	}
	else if (options == FNA3D_SETDATAOPTIONS_NONE)
	{
		/* The caller intends to modify the buffer in place, which is only safe
		 * once the GPU has stopped reading it. (NoOverwrite is the caller
		 * promising it will not touch bytes in flight, so it needs no stall.)
		 *
		 * Draining the GPU is the obvious way to wait, and it was costing
		 * 93ms of a 158ms frame on hardware -- the single largest item left in
		 * the frame after the resolve flushes were removed. Celeste's
		 * MountainModel rewrites its billboard vertices every frame through this
		 * path, so the driver was stalling on the GPU once per frame to write a
		 * buffer it could simply have written somewhere else.
		 *
		 * Renaming is that somewhere else, and the driver already does it for
		 * Discard: move to a slot the GPU has provably finished with. The one
		 * extra obligation is that None means "leave the rest of the buffer
		 * alone", so a fresh slot must start as a copy of the old one -- unless
		 * this write covers the whole buffer, which is the common case. */
		if (buffer->slotFrame[buffer->slotIndex] != 0 &&
		    (renderer->frameIndex - buffer->slotFrame[buffer->slotIndex])
		        <= GXM_DISPLAY_MAX_PENDING)
		{
			int32_t oldSlot = buffer->slotIndex;

			/* Safe whichever branch it takes: it either finds a slot the GPU is
			 * done with, adds one, or (only if out of memory) drains. */
			GXM_INTERNAL_RenameBuffer(renderer, buffer);

			if (buffer->slotIndex != oldSlot &&
			    !(offsetInBytes == 0 && dataLength >= buffer->size))
			{
				SDL_memcpy(
					buffer->slotData[buffer->slotIndex],
					buffer->slotData[oldSlot],
					(size_t) buffer->size
				);
			}
			if (!renderer->notedInPlaceRename)
			{
				renderer->notedInPlaceRename = 1;
				FNA3D_LogInfo(
					"GXM: an in-place buffer update (%d bytes of a %d-byte "
					"%s buffer) is renaming rather than draining the GPU "
					"(reported once)",
					(int) dataLength, (int) buffer->size,
					buffer->dynamic ? "dynamic" : "static"
				);
			}
		}
	}

	dst = ((uint8_t*) buffer->slotData[buffer->slotIndex]) + offsetInBytes;
	SDL_memcpy(dst, data, (size_t) dataLength);
	buffer->slotFrame[buffer->slotIndex] = renderer->frameIndex;
	/* profUploadUs was declared and zeroed for a long time without anything ever
	 * incrementing it, so "upload cost" was unmeasured rather than small. Celeste
	 * draws through SpriteBatch, which rewrites a vertex buffer every frame, so
	 * this is exactly where per-frame copying would hide. */
	if (profile)
	{
		renderer->profUploadUs += (uint64_t) sceKernelGetProcessTimeWide() - uploadStartUs;
		renderer->profUploadBytes += (uint32_t) dataLength;
		renderer->profUploadCalls += 1;
	}
}

static void GXM_UNLOCKED_SetVertexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t elementCount,
	int32_t elementSizeInBytes,
	int32_t vertexStride,
	FNA3D_SetDataOptions options
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Buffer *buf = (GXM_Buffer*) buffer;
	uint8_t *dst;
	int32_t i;

	if (elementSizeInBytes == vertexStride)
	{
		GXM_INTERNAL_SetBufferData(
			renderer, buf, offsetInBytes, data,
			elementCount * elementSizeInBytes, options
		);
		return;
	}

	/* Strided upload: the source is packed but the destination is not. */
	if (options == FNA3D_SETDATAOPTIONS_DISCARD && buf->dynamic)
	{
		GXM_INTERNAL_RenameBuffer(renderer, buf);
	}
	dst = ((uint8_t*) buf->slotData[buf->slotIndex]) + offsetInBytes;
	buf->slotFrame[buf->slotIndex] = renderer->frameIndex;
	for (i = 0; i < elementCount; i += 1)
	{
		SDL_memcpy(
			dst + (i * vertexStride),
			((uint8_t*) data) + (i * elementSizeInBytes),
			(size_t) elementSizeInBytes
		);
	}
}

static void GXM_UNLOCKED_GetVertexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t elementCount,
	int32_t elementSizeInBytes,
	int32_t vertexStride
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Buffer *buf = (GXM_Buffer*) buffer;
	uint8_t *src;
	int32_t i;

	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);

	src = ((uint8_t*) buf->slotData[buf->slotIndex]) + offsetInBytes;
	if (elementSizeInBytes == vertexStride)
	{
		SDL_memcpy(data, src, (size_t) elementCount * elementSizeInBytes);
		return;
	}
	for (i = 0; i < elementCount; i += 1)
	{
		SDL_memcpy(
			((uint8_t*) data) + (i * elementSizeInBytes),
			src + (i * vertexStride),
			(size_t) elementSizeInBytes
		);
	}
}

static void GXM_UNLOCKED_SetIndexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t dataLength,
	FNA3D_SetDataOptions options
) {
	GXM_INTERNAL_SetBufferData(
		(GXM_Renderer*) driverData, (GXM_Buffer*) buffer,
		offsetInBytes, data, dataLength, options
	);
}

static void GXM_UNLOCKED_GetIndexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t dataLength
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Buffer *buf = (GXM_Buffer*) buffer;

	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);
	SDL_memcpy(
		data,
		((uint8_t*) buf->slotData[buf->slotIndex]) + offsetInBytes,
		(size_t) dataLength
	);
}

/* ----------------------------------------------------------------- effects */

static void GXM_UNLOCKED_CreateEffect(
	FNA3D_Renderer *driverData,
	uint8_t *effectCode,
	uint32_t effectCodeLength,
	FNA3D_Effect **effect,
	MOJOSHADER_effect **effectData
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	MOJOSHADER_effectShaderContext shaderBackend;
	GXM_Effect *result;
	int32_t i;

	shaderBackend.compileShader = (MOJOSHADER_compileShaderFunc) MOJOSHADER_gxmCompileShader;
	shaderBackend.shaderAddRef = (MOJOSHADER_shaderAddRefFunc) MOJOSHADER_gxmShaderAddRef;
	shaderBackend.deleteShader = (MOJOSHADER_deleteShaderFunc) MOJOSHADER_gxmDeleteShader;
	shaderBackend.getParseData = (MOJOSHADER_getParseDataFunc) MOJOSHADER_gxmGetShaderParseData;
	shaderBackend.bindShaders = (MOJOSHADER_bindShadersFunc) MOJOSHADER_gxmBindShaders;
	shaderBackend.getBoundShaders =
		(MOJOSHADER_getBoundShadersFunc) MOJOSHADER_gxmGetBoundShaders;
	shaderBackend.mapUniformBufferMemory = MOJOSHADER_gxmMapUniformBufferMemory;
	shaderBackend.unmapUniformBufferMemory = MOJOSHADER_gxmUnmapUniformBufferMemory;
	shaderBackend.getError = MOJOSHADER_gxmGetError;
	shaderBackend.m = NULL;
	shaderBackend.f = NULL;
	shaderBackend.malloc_data = NULL;

	*effectData = MOJOSHADER_compileEffect(
		effectCode, effectCodeLength, NULL, 0, NULL, 0, &shaderBackend
	);
	if (*effectData == NULL)
	{
		FNA3D_LogError("GXM: MOJOSHADER_compileEffect failed: %s",
		               MOJOSHADER_gxmGetError());
		*effect = NULL;
		return;
	}
	for (i = 0; i < (*effectData)->error_count; i += 1)
	{
		FNA3D_LogError("GXM: effect error: %s", (*effectData)->errors[i].error);
	}

	/* Report the layout once.
	 *
	 * FNA reads this effect through hand-written [StructLayout(Sequential)]
	 * mirrors of MojoShader's C structs, and indexes a 6-entry table by
	 * value.type.parameter_class. An IndexOutOfRangeException there means it is
	 * reading that field from the wrong offset -- i.e. its mirrors and our ARM
	 * layout disagree -- so the offsets are what need comparing, not the values. */
	{
		static uint8_t reported = 0;
		if (!reported)
		{
			reported = 1;
			FNA3D_LogInfo(
				"GXM: MojoShader layout: effect=%u param=%u value=%u typeinfo=%u"
				" | param.value@%u value.type@%u type.parameter_class@%u"
				" type.parameter_type@%u type.rows@%u type.columns@%u"
				" type.elements@%u",
				(unsigned) sizeof(MOJOSHADER_effect),
				(unsigned) sizeof(MOJOSHADER_effectParam),
				(unsigned) sizeof(MOJOSHADER_effectValue),
				(unsigned) sizeof(MOJOSHADER_symbolTypeInfo),
				(unsigned) offsetof(MOJOSHADER_effectParam, value),
				(unsigned) offsetof(MOJOSHADER_effectValue, type),
				(unsigned) offsetof(MOJOSHADER_symbolTypeInfo, parameter_class),
				(unsigned) offsetof(MOJOSHADER_symbolTypeInfo, parameter_type),
				(unsigned) offsetof(MOJOSHADER_symbolTypeInfo, rows),
				(unsigned) offsetof(MOJOSHADER_symbolTypeInfo, columns),
				(unsigned) offsetof(MOJOSHADER_symbolTypeInfo, elements)
			);
			FNA3D_LogInfo(
				"GXM: effect has %d params, %d techniques, %d objects, %d errors",
				(*effectData)->param_count, (*effectData)->technique_count,
				(*effectData)->object_count, (*effectData)->error_count
			);
		}
	}

	result = (GXM_Effect*) SDL_malloc(sizeof(GXM_Effect));
	result->effect = *effectData;
	*effect = (FNA3D_Effect*) result;
	(void) renderer;
}

static void GXM_UNLOCKED_CloneEffect(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *cloneSource,
	FNA3D_Effect **effect,
	MOJOSHADER_effect **effectData
) {
	GXM_Effect *clone;
	(void) driverData;

	*effectData = MOJOSHADER_cloneEffect(((GXM_Effect*) cloneSource)->effect);
	if (*effectData == NULL)
	{
		FNA3D_LogError("GXM: MOJOSHADER_cloneEffect failed: %s",
		               MOJOSHADER_gxmGetError());
		*effect = NULL;
		return;
	}
	clone = (GXM_Effect*) SDL_malloc(sizeof(GXM_Effect));
	clone->effect = *effectData;
	*effect = (FNA3D_Effect*) clone;
}

static void GXM_UNLOCKED_AddDisposeEffect(FNA3D_Renderer *driverData, FNA3D_Effect *effect)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Effect *gxmEffect = (GXM_Effect*) effect;

	/* Deleting shaders unregisters programs from the patcher, which must not
	 * happen while a scene still references them. */
	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);

	if (gxmEffect->effect == renderer->currentEffect)
	{
		MOJOSHADER_effectEndPass(renderer->currentEffect);
		MOJOSHADER_effectEnd(renderer->currentEffect);
		renderer->currentEffect = NULL;
		renderer->currentTechnique = NULL;
		renderer->currentPass = 0;
	}

	MOJOSHADER_deleteEffect(gxmEffect->effect);
	SDL_free(gxmEffect);
}

static void GXM_SetEffectTechnique(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect,
	MOJOSHADER_effectTechnique *technique
) {
	(void) driverData;
	MOJOSHADER_effectSetTechnique(((GXM_Effect*) effect)->effect, technique);
}

static void GXM_UNLOCKED_ApplyEffect(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect,
	uint32_t pass,
	MOJOSHADER_effectStateChanges *stateChanges
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	MOJOSHADER_effect *effectData = ((GXM_Effect*) effect)->effect;
	const MOJOSHADER_effectTechnique *technique = effectData->current_technique;
	uint32_t numPasses;

	/* Every path below can rebind the shader pair -- even commitChanges can,
	 * for a pass that selects its shader through a preshader -- so the cached
	 * program lookups are invalidated up front, before the early returns. */
	renderer->boundVertexProgram = NULL;
	renderer->boundFragmentProgram = NULL;
	renderer->vertexLayoutDirty = 1;

	if (effectData == renderer->currentEffect)
	{
		if (technique == renderer->currentTechnique && pass == renderer->currentPass)
		{
			MOJOSHADER_effectCommitChanges(renderer->currentEffect);
			return;
		}
		MOJOSHADER_effectEndPass(renderer->currentEffect);
		MOJOSHADER_effectBeginPass(renderer->currentEffect, pass);
		renderer->currentTechnique = technique;
		renderer->currentPass = pass;
		return;
	}
	else if (renderer->currentEffect != NULL)
	{
		MOJOSHADER_effectEndPass(renderer->currentEffect);
		MOJOSHADER_effectEnd(renderer->currentEffect);
	}

	MOJOSHADER_effectBegin(effectData, &numPasses, 0, stateChanges);
	MOJOSHADER_effectBeginPass(effectData, pass);
	renderer->currentEffect = effectData;
	renderer->currentTechnique = technique;
	renderer->currentPass = pass;
}


static void GXM_UNLOCKED_BeginPassRestore(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect,
	MOJOSHADER_effectStateChanges *stateChanges
) {
	MOJOSHADER_effect *effectData = ((GXM_Effect*) effect)->effect;
	uint32_t numPasses;
	(void) driverData;

	MOJOSHADER_effectBegin(effectData, &numPasses, 1, stateChanges);
	MOJOSHADER_effectBeginPass(effectData, 0);
}

static void GXM_UNLOCKED_EndPassRestore(FNA3D_Renderer *driverData, FNA3D_Effect *effect)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	MOJOSHADER_effect *effectData = ((GXM_Effect*) effect)->effect;

	MOJOSHADER_effectEndPass(effectData);
	MOJOSHADER_effectEnd(effectData);
	renderer->boundVertexProgram = NULL;
	renderer->boundFragmentProgram = NULL;
	renderer->vertexLayoutDirty = 1;
}

/* ----------------------------------------------------------------- queries */

/* GXM implements occlusion queries with a visibility buffer that has to be
 * sized and bound before the scene begins, and read back after the GPU
 * finishes the frame. FNA only uses queries for OcclusionQuery, which Celeste
 * never touches, so rather than ship a plausible-looking implementation that
 * has never returned a real number, these fail loudly. */
static FNA3D_Query* GXM_CreateQuery(FNA3D_Renderer *driverData)
{
	(void) driverData;
	FNA3D_LogError("GXM: occlusion queries are not implemented");
	return NULL;
}

static void GXM_AddDisposeQuery(FNA3D_Renderer *driverData, FNA3D_Query *query)
{
	(void) driverData; (void) query;
}

static void GXM_QueryBegin(FNA3D_Renderer *driverData, FNA3D_Query *query)
{
	(void) driverData; (void) query;
}

static void GXM_QueryEnd(FNA3D_Renderer *driverData, FNA3D_Query *query)
{
	(void) driverData; (void) query;
}

static uint8_t GXM_QueryComplete(FNA3D_Renderer *driverData, FNA3D_Query *query)
{
	(void) driverData; (void) query;
	return 1;
}

static int32_t GXM_QueryPixelCount(FNA3D_Renderer *driverData, FNA3D_Query *query)
{
	(void) driverData; (void) query;
	return 0;
}

/* ----------------------------------------------------------- render targets */

static int GXM_INTERNAL_ResolveOrder(void)
{
	static int loaded, enabled;
	if (!loaded)
	{
		SceUID fd = sceIoOpen("ux0:data/Celeste/resolve-order.txt", SCE_O_RDONLY, 0777);
		loaded = 1;
		if (fd >= 0)
		{
			sceIoClose(fd);
			enabled = 1;
			FNA3D_LogInfo("GXM: resolve-order enabled; resolves retain target identity");
		}
	}
	return enabled;
}

static void GXM_INTERNAL_FlushTargetBeforeUnbind(GXM_Renderer *renderer)
{
	/* FNA binds the next surface before resolving the previous one. Commit
	 * a clear-only texture while its own colour/depth surfaces are still bound.
	 * Backbuffer clears can stay deferred until drawing or presentation. */
	if (GXM_INTERNAL_ResolveOrder() && renderer->currentColorAttachment != NULL &&
	    !renderer->sceneActive)
	{
		GXM_PendingClear *pending = GXM_INTERNAL_PendingClear(renderer);
		if (pending->color || pending->depth || pending->stencil)
		{
			GXM_INTERNAL_BeginScene(renderer);
		}
	}
}

static void GXM_UNLOCKED_SetRenderTargets(
	FNA3D_Renderer *driverData,
	FNA3D_RenderTargetBinding *renderTargets,
	int32_t numRenderTargets,
	FNA3D_Renderbuffer *depthStencilBuffer,
	FNA3D_DepthFormat depthFormat,
	uint8_t preserveTargetContents
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	GXM_Texture *target;
	GXM_Renderbuffer *depth = (GXM_Renderbuffer*) depthStencilBuffer;

	(void) depthFormat;

	if (GXM_INTERNAL_Tracing(renderer))
	{
		GXM_Texture *bound = (numRenderTargets > 0 && renderTargets != NULL)
			? (GXM_Texture*) renderTargets[0].texture : NULL;
		/* Dimensions identify WHICH target, which is the whole point of the
		 * line: SetRenderTargets ends the open pass unconditionally, so two
		 * consecutive binds of the same surface cost two GPU passes where one
		 * would do. At a measured ~2.3ms per pass that is worth knowing about,
		 * and "target" alone cannot show it. Celeste's buffers are distinct
		 * enough by size to tell apart (320x180 gameplay, 1024x1024 lightbuffer,
		 * 512x512 speedrings, 160x160 lightning). */
		/* Logical size is what the game thinks it bound; physical is what the
		 * GPU actually rasterises, and hires-half makes them differ. The
		 * physical figure is the one that costs fill rate, so a trace that
		 * printed only the logical size would misattribute the frame -- the
		 * 1024x1024 LightBuffer is the case in point. */
		FNA3D_LogInfo(
			"GXM: trace f%u bind %s %ux%u (phys %ux%u)%s",
			(unsigned int) renderer->frameIndex,
			bound != NULL ? "target" : "backbuffer",
			bound != NULL ? (unsigned int) bound->width : GXM_DISPLAY_WIDTH,
			bound != NULL ? (unsigned int) bound->height : GXM_DISPLAY_HEIGHT,
			bound != NULL ? (unsigned int) bound->physWidth : GXM_DISPLAY_WIDTH,
			bound != NULL ? (unsigned int) bound->physHeight : GXM_DISPLAY_HEIGHT,
			preserveTargetContents ? " (preserve)" : ""
		);
	}
	(void) preserveTargetContents;

	/* A rebind of the surface already being drawn into is a no-op, and ending
	 * the pass for it costs a full extra GPU pass. Counted either way so the
	 * log says whether this is happening at all. */
	if (numRenderTargets > 0 && renderTargets != NULL)
	{
		GXM_Texture *want = (GXM_Texture*) renderTargets[0].texture;

		if (renderer->sceneActive &&
		    want != NULL &&
		    want == renderer->currentColorAttachment &&
		    depth == renderer->currentDepthBuffer)
		{
			renderer->profRedundantBinds += 1;
			if (GXM_INTERNAL_MergePasses())
			{
				return;
			}
		}
	}

	/* A pass cannot be redirected once open. */
	GXM_INTERNAL_FlushTargetBeforeUnbind(renderer);
	GXM_INTERNAL_EndScene(renderer);

	if (numRenderTargets <= 0 || renderTargets == NULL)
	{
		renderer->currentTarget = renderer->backbufferTarget;
		renderer->currentColorSurface =
			&renderer->displayBuffers[renderer->backBufferIndex].surface;
		renderer->currentDepthSurface = &renderer->backbufferDepth.surface;
		renderer->currentDepthEnabled = 1;
		renderer->currentDepthIsScratch = 0;
		renderer->currentDepthBuffer = NULL;
		renderer->currentFragmentSync =
			renderer->displayBuffers[renderer->backBufferIndex].sync;
		renderer->currentWidth = GXM_DISPLAY_WIDTH;
		renderer->currentHeight = GXM_DISPLAY_HEIGHT;
		renderer->targetScaleX = 1.0f;
		renderer->targetScaleY = 1.0f;
		renderer->renderTargetBound = 0;
		renderer->currentColorAttachment = NULL;
		/* Output format may have changed, so fragment programs must be
		 * re-fetched for the backbuffer format. */
		renderer->blendStateDirty = 1;
		return;
	}

	if (numRenderTargets > 1)
	{
		FNA3D_LogWarn(
			"GXM: %d simultaneous render targets requested; only the first is used",
			numRenderTargets
		);
	}

	target = (GXM_Texture*) renderTargets[0].texture;
	if (target == NULL || target->renderTarget == NULL)
	{
		FNA3D_LogWarn("GXM: render target binding has no renderable texture");
		return;
	}

	renderer->currentTarget = target->renderTarget;
	renderer->currentColorSurface = &target->colorSurface;
	renderer->currentColorAttachment = target;
	/* No fragment sync object for an off-screen target.
	 *
	 * A sync object exists to serialise a scene against the *display* queue:
	 * sceGxmDisplayQueueAddEntry signals it, and the next scene targeting the
	 * same buffer waits on it. An off-screen target never enters that queue, so
	 * nothing ever signals this object -- and handing sceGxmBeginScene a sync
	 * object that is never signalled means the scene's store never completes.
	 * The symptom is exact: the scene opens, the draws are accepted, EndScene
	 * and sceGxmFinish return, and the target's memory is untouched -- CPU
	 * writes made before the pass are still there afterwards.
	 *
	 * The homebrew GL driver passes NULL here for framebuffer objects for the
	 * same reason. Scenes on one context still execute in submission order, so
	 * a later pass sampling this target sees finished work regardless. */
	renderer->currentFragmentSync = NULL;
	renderer->currentWidth = target->physWidth;
	renderer->currentHeight = target->physHeight;
	/* The game's viewport and scissor arrive in this target's logical pixels. */
	renderer->targetScaleX = (float) target->physWidth / (float) target->width;
	renderer->targetScaleY = (float) target->physHeight / (float) target->height;
	renderer->renderTargetBound = 1;
	renderer->blendStateDirty = 1;

	if (depth != NULL && depth->isDepth &&
	    GXM_INTERNAL_EnsureRenderbufferDepth(renderer, depth))
	{
		/* Two real-depth targets in one frame would share the plane and overwrite
		 * each other's depth. Celeste has exactly two and they are never live
		 * together -- the Overworld's mountain and a cutscene buffer -- so say so
		 * loudly rather than silently corrupt if that ever stops being true. */
		if (renderer->lastDepthRenderbuffer != NULL &&
		    renderer->lastDepthRenderbuffer != depth &&
		    renderer->lastDepthFrame == renderer->frameIndex &&
		    !renderer->warnedDepthShare)
		{
			renderer->warnedDepthShare = 1;
			FNA3D_LogWarn(
				"GXM: two different depth renderbuffers bound in one frame; they "
				"share one plane, so their depth will overwrite each other "
				"(reported once)"
			);
		}
		renderer->lastDepthRenderbuffer = depth;
		renderer->lastDepthFrame = renderer->frameIndex;

		renderer->currentDepthSurface = &depth->surface;
		renderer->currentDepthBuffer = depth;
		renderer->currentDepthEnabled = 1;
		renderer->currentDepthIsScratch = 0;
	}
	else if (GXM_INTERNAL_EnsureTargetDepth(renderer, target))
	{
		/* Celeste renders most of its passes without asking for a depth buffer.
		 * Give the target real memory anyway -- see GXM_Texture.depthSurface --
		 * but the shared plane, not one of its own. */
		renderer->currentDepthSurface = &target->depthSurface;
		renderer->currentDepthBuffer = depth;
		renderer->currentDepthEnabled = 1;
		renderer->currentDepthIsScratch = 1;
	}
	else
	{
		FNA3D_LogError(
			"GXM: no depth buffer for this render target; falling back to a "
			"disabled surface, which is known to fault the GPU on hardware"
		);
		renderer->currentDepthSurface = &renderer->disabledDepthSurface;
		renderer->currentDepthBuffer = depth;
		renderer->currentDepthEnabled = 0;
		renderer->currentDepthIsScratch = 0;
	}
}

static void GXM_UNLOCKED_ResolveTarget(FNA3D_Renderer *driverData, FNA3D_RenderTargetBinding *target)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	/* Without MSAA there is nothing to resolve: the shader wrote straight into
	 * the texture. Mipmap generation for render targets is not implemented --
	 * Celeste does not request it, and doing it properly needs a downsample
	 * pass per level. */
	if (target != NULL && target->levelCount > 1)
	{
		FNA3D_LogWarn("GXM: mipmap generation for render targets is not implemented");
	}
	if (GXM_INTERNAL_ResolveOrder() &&
	    (target == NULL || renderer->currentColorAttachment == NULL ||
	     (GXM_Texture*) target->texture != renderer->currentColorAttachment))
	{
		/* SetRenderTargets already committed this outgoing texture. Resolving
		 * it must not open or end a scene on the newly bound surface. */
		return;
	}
	/* A target that was cleared but never drawn to still has to produce that
	 * clear. The clear is deferred until a scene opens, and if nothing ever
	 * draws, nothing ever opens one -- so the clear would be silently dropped.
	 * Celeste clears targets it then leaves alone, so this matters. */
	if (!renderer->sceneActive)
	{
		GXM_PendingClear *pending = GXM_INTERNAL_PendingClear(renderer);
		if (pending != NULL && (pending->color || pending->depth || pending->stencil))
		{
			GXM_INTERNAL_BeginScene(renderer);
		}
	}
	GXM_INTERNAL_EndScene(renderer);

	/* No CPU wait here. The target must be written before anyone samples it,
	 * but that ordering is now expressed to the GPU: EndScene marked the
	 * off-screen fragment work outstanding, and the next scene's vertex stage
	 * waits on it (see GXM_INTERNAL_BeginScene). Blocking the CPU here was
	 * costing 158ms of a 238ms frame, measured on hardware over five calls. */
}

/* --------------------------------------------------------------- backbuffer */

static void GXM_ResetBackbuffer(
	FNA3D_Renderer *driverData,
	FNA3D_PresentationParameters *presentationParameters
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;

	/* The Vita panel is fixed at 960x544 and the display buffers are allocated
	 * once for that size. FNA is free to ask for something else; it renders
	 * into its own targets and scales, so only the present interval matters. */
	if (presentationParameters->backBufferWidth != GXM_DISPLAY_WIDTH ||
	    presentationParameters->backBufferHeight != GXM_DISPLAY_HEIGHT)
	{
		FNA3D_LogInfo(
			"GXM: backbuffer %dx%d requested; the display is fixed at %dx%d",
			presentationParameters->backBufferWidth,
			presentationParameters->backBufferHeight,
			GXM_DISPLAY_WIDTH, GXM_DISPLAY_HEIGHT
		);
	}
	renderer->vsync =
		(presentationParameters->presentationInterval != FNA3D_PRESENTINTERVAL_IMMEDIATE);
	/* The display callback waits for vblank, while the main thread can queue
	 * multiple frames. This caps presentation at refresh rate without forcing
	 * a 60/N staircase. The marker removes that ceiling for measurements. */
	if (renderer->vsync && GXM_INTERNAL_NoVsync())
	{
		renderer->vsync = 0;
		FNA3D_LogInfo("GXM: no-vsync.txt present -- presenting without waiting for vblank");
	}
	FNA3D_LogInfo("GXM: presentation vblank wait=%s", renderer->vsync ? "on" : "off");
	g_captureRenderer = renderer;   /* for the on-demand frame capture */
}

static void GXM_UNLOCKED_ReadBackbuffer(
	FNA3D_Renderer *driverData,
	int32_t x, int32_t y, int32_t w, int32_t h,
	void *data,
	int32_t dataLength
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	uint8_t *src;
	uint8_t *dst = (uint8_t*) data;
	int32_t row;

	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);
	sceGxmDisplayQueueFinish();

	/* The buffer just rendered into is the back buffer; the front buffer is
	 * the previously presented frame. FNA's callers (Texture2D.SaveAsPng and
	 * friends) expect the contents they just drew. */
	src = (uint8_t*) renderer->displayBuffers[renderer->backBufferIndex].address;
	for (row = 0; row < h; row += 1)
	{
		int32_t bytes = w * 4;
		if (((row + 1) * bytes) > dataLength)
		{
			break;
		}
		SDL_memcpy(
			dst + (row * bytes),
			src + (((y + row) * GXM_DISPLAY_STRIDE + x) * 4),
			(size_t) bytes
		);
	}
}

static void GXM_GetBackbufferSize(FNA3D_Renderer *driverData, int32_t *w, int32_t *h)
{
	(void) driverData;
	*w = GXM_DISPLAY_WIDTH;
	*h = GXM_DISPLAY_HEIGHT;
}

static FNA3D_SurfaceFormat GXM_GetBackbufferSurfaceFormat(FNA3D_Renderer *driverData)
{
	return ((GXM_Renderer*) driverData)->backbufferFormat;
}

static FNA3D_DepthFormat GXM_GetBackbufferDepthFormat(FNA3D_Renderer *driverData)
{
	return ((GXM_Renderer*) driverData)->backbufferDepthFormat;
}

static int32_t GXM_GetBackbufferMultiSampleCount(FNA3D_Renderer *driverData)
{
	(void) driverData;
	return 1;
}

/* ------------------------------------------------------------------- caps */

static uint8_t GXM_SupportsDXT1(FNA3D_Renderer *driverData)
{
	/* GXM exposes DXT1/3/5 as UBC1/2/3. */
	return ((GXM_Renderer*) driverData)->supportsDXT;
}

static uint8_t GXM_SupportsS3TC(FNA3D_Renderer *driverData)
{
	return ((GXM_Renderer*) driverData)->supportsDXT;
}

static uint8_t GXM_SupportsHardwareInstancing(FNA3D_Renderer *driverData)
{
	(void) driverData;
	return 1; /* sceGxmDrawInstanced */
}

static uint8_t GXM_SupportsNoOverwrite(FNA3D_Renderer *driverData)
{
	(void) driverData;
	/* NoOverwrite promises the caller will not touch bytes the GPU is reading.
	 * Buffers are plain mapped memory here, so honouring it is a no-op write. */
	return 1;
}

static void GXM_GetMaxTextureSlots(
	FNA3D_Renderer *driverData,
	int32_t *textures,
	int32_t *vertexTextures
) {
	(void) driverData;
	*textures = GXM_MAX_TEXTURE_SLOTS;
	*vertexTextures = GXM_MAX_VERTEX_TEXTURES;
}

static int32_t GXM_GetMaxMultiSampleCount(
	FNA3D_Renderer *driverData,
	FNA3D_SurfaceFormat format,
	int32_t multiSampleCount
) {
	(void) driverData; (void) format; (void) multiSampleCount;
	return 1; /* MSAA is not implemented */
}

static void GXM_UNLOCKED_SetStringMarker(FNA3D_Renderer *driverData, const char *text)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	if (renderer->sceneActive)
	{
		sceGxmSetUserMarker(renderer->context, text);
	}
}

static void GXM_GetSysRenderer(FNA3D_Renderer *driverData, FNA3D_SysRendererEXT *sysrenderer)
{
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	sysrenderer->version = FNA3D_SYSRENDERER_VERSION_EXT;
	/* FNA3D 21.03 has no GXM enum in FNA3D_SysRendererTypeEXT, so report the
	 * renderer pointer under the opaque slot and leave the type unset rather
	 * than claiming to be an API we are not. */
	SDL_memset(&sysrenderer->renderer, 0, sizeof(sysrenderer->renderer));
	(void) renderer;
}

static FNA3D_Texture* GXM_CreateSysTexture(
	FNA3D_Renderer *driverData,
	FNA3D_SysTextureEXT *externalTextureInfo
) {
	(void) driverData; (void) externalTextureInfo;
	FNA3D_LogError("GXM: importing external textures is not supported");
	return NULL;
}

/* ------------------------------------------------------------------ device */

static uint8_t GXM_PrepareWindowAttributes(uint32_t *flags)
{
	/* GXM owns the display directly through sceGxmDisplayQueueAddEntry, so the
	 * SDL window must not carry a graphics API flag: FNA only needs it for
	 * events and input. */
	*flags = 0;
	return 1;
}

static void GXM_GetDrawableSize(void *window, int32_t *w, int32_t *h)
{
	(void) window;
	*w = GXM_DISPLAY_WIDTH;
	*h = GXM_DISPLAY_HEIGHT;
}

static void GXM_Q_Stop(GXM_Renderer *renderer);

static void GXM_DestroyDevice(FNA3D_Device *device)
{
	GXM_Renderer *renderer = (GXM_Renderer*) device->driverData;
	GXM_VertexProgramEntry *vp, *vpNext;
	GXM_FragmentProgramEntry *fp, *fpNext;
	int32_t i;

	GXM_Q_Stop(renderer);

	GXM_INTERNAL_EndScene(renderer);
	GXM_INTERNAL_Finish(renderer);
	sceGxmDisplayQueueFinish();

	for (vp = renderer->vertexPrograms; vp != NULL; vp = vpNext)
	{
		vpNext = vp->next;
		sceGxmShaderPatcherReleaseVertexProgram(renderer->patcher, vp->program);
		SDL_free(vp);
	}
	for (fp = renderer->fragmentPrograms; fp != NULL; fp = fpNext)
	{
		fpNext = fp->next;
		sceGxmShaderPatcherReleaseFragmentProgram(renderer->patcher, fp->program);
		SDL_free(fp);
	}

	if (renderer->clearVertexProgram != NULL)
	{
		sceGxmShaderPatcherReleaseVertexProgram(renderer->patcher, renderer->clearVertexProgram);
	}
	if (renderer->clearFragmentProgram != NULL)
	{
		sceGxmShaderPatcherReleaseFragmentProgram(renderer->patcher, renderer->clearFragmentProgram);
	}
	GXM_MemFree(renderer->clearVerticesUid);
	GXM_MemFree(renderer->clearIndicesUid);
	GXM_MemFree(renderer->identityIndicesUid);

	MOJOSHADER_gxmDestroyContext(renderer->shaderContext);

	sceGxmShaderPatcherDestroy(renderer->patcher);
	GXM_MemFree(renderer->patcherBufferUid);
	GXM_VertexUsseFree(renderer->patcherVertexUsseUid, renderer->patcherVertexUsse,
	                   GXM_PATCHER_VERTEX_USSE);
	GXM_FragmentUsseFree(renderer->patcherFragmentUsseUid, renderer->patcherFragmentUsse,
	                     GXM_PATCHER_FRAGMENT_USSE);

	sceGxmDestroyRenderTarget(renderer->backbufferTarget);
	GXM_MemFree(renderer->backbufferDepth.depthUid);
	GXM_MemFree(renderer->backbufferDepth.stencilUid);
	/* The planes shared by every depth-less render target. Textures do not own
	 * these, so nothing else has released them. */
	if (renderer->scratchDepthUid > 0)
	{
		GXM_MemFree(renderer->scratchDepthUid);
	}
	if (renderer->scratchStencilUid > 0)
	{
		GXM_MemFree(renderer->scratchStencilUid);
	}
	for (i = 0; i < GXM_DISPLAY_BUFFER_COUNT; i += 1)
	{
		GXM_MemFree(renderer->displayBuffers[i].memUid);
		sceGxmSyncObjectDestroy(renderer->displayBuffers[i].sync);
	}

	sceGxmDestroyContext(renderer->context);
	GXM_MemFree(renderer->vdmRingUid);
	GXM_MemFree(renderer->vertexRingUid);
	GXM_MemFree(renderer->fragmentRingUid);
	GXM_FragmentUsseFree(renderer->fragmentUsseRingUid, renderer->fragmentUsseRing,
	                     GXM_FRAGMENT_USSE_SIZE);
	SDL_free(renderer->contextHostMem);

	sceGxmTerminate();

	SDL_DestroyMutex(renderer->contextLock);
	SDL_free(renderer);
	SDL_free(device);
}

/* Shader patcher callbacks: it needs a host allocator for its bookkeeping. */
static void* GXM_INTERNAL_PatcherHostAlloc(void *userData, uint32_t size)
{
	(void) userData;
	return SDL_malloc(size);
}

static void GXM_INTERNAL_PatcherHostFree(void *userData, void *mem)
{
	(void) userData;
	SDL_free(mem);
}

static uint8_t GXM_INTERNAL_InitClearResources(GXM_Renderer *renderer)
{
	SceGxmProgram *vertexProgram, *fragmentProgram;
	uint32_t vertexSize = 0, fragmentSize = 0;
	const SceGxmProgramParameter *positionParam;
	SceGxmVertexAttribute attribute;
	SceGxmVertexStream stream;
	float *vertices;

	vertexProgram = MOJOSHADER_gxmCompileCgSource(CLEAR_VERTEX_CG, 1, &vertexSize);
	fragmentProgram = MOJOSHADER_gxmCompileCgSource(CLEAR_FRAGMENT_CG, 0, &fragmentSize);
	if (vertexProgram == NULL || fragmentProgram == NULL)
	{
		FNA3D_LogError(
			"GXM: could not build the internal clear shaders: %s",
			MOJOSHADER_gxmGetError()
		);
		return 0;
	}

	if (sceGxmShaderPatcherRegisterProgram(
		renderer->patcher, vertexProgram, &renderer->clearVertexId) < 0 ||
	    sceGxmShaderPatcherRegisterProgram(
		renderer->patcher, fragmentProgram, &renderer->clearFragmentId) < 0)
	{
		FNA3D_LogError("GXM: could not register the clear shaders");
		return 0;
	}

	positionParam = sceGxmProgramFindParameterByName(vertexProgram, "aPosition");
	if (positionParam == NULL)
	{
		FNA3D_LogError("GXM: clear vertex shader has no aPosition attribute");
		return 0;
	}
	renderer->clearDepthParam = sceGxmProgramFindParameterByName(vertexProgram, "uClearDepth");
	renderer->clearColorParam = sceGxmProgramFindParameterByName(vertexProgram, "uClearColor");
	if (renderer->clearDepthParam == NULL || renderer->clearColorParam == NULL)
	{
		FNA3D_LogError("GXM: clear shader is missing uClearDepth/uClearColor");
		return 0;
	}

	SDL_memset(&attribute, 0, sizeof(attribute));
	attribute.streamIndex = 0;
	attribute.offset = 0;
	attribute.format = SCE_GXM_ATTRIBUTE_FORMAT_F32;
	attribute.componentCount = 2;
	attribute.regIndex = (uint16_t) sceGxmProgramParameterGetResourceIndex(positionParam);
	stream.stride = sizeof(float) * 2;
	stream.indexSource = SCE_GXM_INDEX_SOURCE_INDEX_16BIT;

	if (sceGxmShaderPatcherCreateVertexProgram(
		renderer->patcher, renderer->clearVertexId,
		&attribute, 1, &stream, 1, &renderer->clearVertexProgram) < 0)
	{
		FNA3D_LogError("GXM: could not create the clear vertex program");
		return 0;
	}
	/* The clear must overwrite whatever is there, so no blending and all
	 * channels enabled regardless of the game's current blend state. */
	if (sceGxmShaderPatcherCreateFragmentProgram(
		renderer->patcher, renderer->clearFragmentId,
		SCE_GXM_OUTPUT_REGISTER_FORMAT_UCHAR4,
		SCE_GXM_MULTISAMPLE_NONE,
		NULL,
		vertexProgram,
		&renderer->clearFragmentProgram) < 0)
	{
		FNA3D_LogError("GXM: could not create the clear fragment program");
		return 0;
	}

	vertices = (float*) GXM_MemAlloc(
		GXM_MEM_LPDDR_RW, sizeof(float) * 8,
		(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ,
		&renderer->clearVerticesUid
	);
	renderer->clearIndices = (uint16_t*) GXM_MemAlloc(
		GXM_MEM_LPDDR_RW, sizeof(uint16_t) * 4,
		(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ,
		&renderer->clearIndicesUid
	);
	if (vertices == NULL || renderer->clearIndices == NULL)
	{
		FNA3D_LogError("GXM: out of memory allocating clear geometry");
		return 0;
	}

	/* A clip-space triangle strip covering the whole surface. */
	vertices[0] = -1.0f; vertices[1] = -1.0f;
	vertices[2] =  1.0f; vertices[3] = -1.0f;
	vertices[4] = -1.0f; vertices[5] =  1.0f;
	vertices[6] =  1.0f; vertices[7] =  1.0f;
	renderer->clearVertices = vertices;
	renderer->clearIndices[0] = 0;
	renderer->clearIndices[1] = 1;
	renderer->clearIndices[2] = 2;
	renderer->clearIndices[3] = 3;

	return 1;
}

static uint8_t GXM_INTERNAL_InitIdentityIndices(GXM_Renderer *renderer)
{
	/* gxm.h, SceGxmIndexSource: 16-bit index values must be lower than 64000.
	 * 63999 is also a whole number of triangles. */
	const int32_t count = 63999;
	int32_t i;

	renderer->identityIndices = (uint16_t*) GXM_MemAlloc(
		GXM_MEM_LPDDR_RW, sizeof(uint16_t) * (size_t) count,
		(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ,
		&renderer->identityIndicesUid
	);
	if (renderer->identityIndices == NULL)
	{
		return 0;
	}
	for (i = 0; i < count; i += 1)
	{
		renderer->identityIndices[i] = (uint16_t) i;
	}
	renderer->identityIndexCount = count;
	return 1;
}

/* ---------------------------------------------------------- thread safety */

/* Every entry point that touches the GXM context, the shader patcher or GPU
 * memory runs under one lock, and the implementations above are the unlocked
 * bodies.
 *
 * Celeste does not use the graphics device from one thread. Its loader threads
 * (RunThread: GAME_LOADER, OVERWORLD_LOADER) create and fill textures, vertex
 * buffers and render targets while the main thread renders, and FNA passes
 * those calls straight through. Two things go wrong without a lock: two threads
 * in the GXM context at once, and -- what actually bit -- one thread closing the
 * scene the other is drawing into, which fails that draw with NOT_WITHIN_SCENE
 * and, because FNA turns a driver error into a managed exception, kills the
 * game mid-load.
 *
 * FNA3D's own OpenGL driver marshals such calls to the render thread through a
 * command queue drained at present time. That would serialise every upload to a
 * frame boundary, and Celeste's load creates about a thousand textures: at 60Hz
 * that is a floor of sixteen seconds. A mutex costs nothing by comparison, and
 * it is sufficient here because scenes are the only state that spans calls and
 * every drawing path opens one if none is open. SDL's mutexes are recursive, so
 * a locked entry point calling another is safe -- though the one place that
 * happens calls the unlocked body directly.
 *
 * Uploads to a texture the GPU has never sampled no longer close the scene at
 * all (see GXM_INTERNAL_SyncBeforeTextureWrite), so the loading path mostly
 * takes this lock without ever making the render thread wait. */

/* Every public entry point brackets itself with these, so timing them measures
 * how much of the frame is spent inside this driver as opposed to in the game and
 * the runtime. With the GPU no longer the bottleneck that is the next thing worth
 * knowing, and guessing at it would be in keeping with every other performance
 * guess this port has made and had to retract.
 *
 * Depth-counted because SDL's mutexes are recursive and a nested entry would
 * otherwise restart the clock. Note the figure mixes threads: the loader also
 * takes this lock to upload textures, so it is only a clean render-thread
 * measurement once loading has finished. */
/* WHERE THE DRIVER'S OWN MILLISECONDS GO.
 *
 * At gameplay the driver spends 9-17ms per frame across 24 draws -- roughly
 * 480us per draw, which is far too much for submitting a quad and cannot be
 * reasoned about from a single total. Attribution beats guessing: this port has
 * already produced five wrong mechanism claims from plausible reasoning about
 * numbers it had not broken down.
 *
 * `__func__` expands inside whichever entry point holds the lock, and its address
 * is unique and stable per function, so the entry name comes for free and the
 * bucket is found by pointer comparison rather than strcmp. */
#define GXM_LOCK(driverData) \
	do { \
		GXM_Renderer *lockR_ = (GXM_Renderer*) (driverData); \
		GXM_Q_SyncBegin(lockR_); \
		SDL_LockMutex(lockR_->contextLock); \
		if (g_gxmLockDepth++ == 0) \
			g_gxmLockOwner = SDL_ThreadID(); \
		/* Keep synchronization in play builds, but skip unused timer calls. */ \
		if (GXM_INTERNAL_ProfileWanted() && lockR_->profLockDepth++ == 0) { \
			lockR_->profEntryUs = (uint64_t) sceKernelGetProcessTimeWide(); \
			lockR_->profEntryName = __func__; \
		} \
	} while (0)
#define GXM_UNLOCK(driverData) \
	do { \
		GXM_Renderer *lockR_ = (GXM_Renderer*) (driverData); \
		if (lockR_->profLockDepth > 0 && --lockR_->profLockDepth == 0) { \
			uint64_t elapsed_ = (uint64_t) sceKernelGetProcessTimeWide() \
			                    - lockR_->profEntryUs; \
			lockR_->profDriverUs += elapsed_; \
			GXM_INTERNAL_ProfCharge(lockR_->profEntryName, elapsed_); \
		} \
		char pendingError_[512]; \
		pendingError_[0] = 0; \
		if (--g_gxmLockDepth == 0 && g_gxmPendingSet) \
		{ \
			SDL_strlcpy(pendingError_, g_gxmPendingError, sizeof(pendingError_)); \
			g_gxmPendingSet = 0; \
		} \
		SDL_UnlockMutex(lockR_->contextLock); \
		GXM_Q_SyncEnd(lockR_); \
		/* Raised only now that no lock is held (see GXM_LogError). */ \
		if (pendingError_[0]) \
			FNA3D_LogError("%s", pendingError_); \
	} while (0)

/* The runtime's per-frame game-thread callbacks, called by both SwapBuffers
 * paths once the swap has returned and NO DEVICE LOCK IS HELD.
 *
 * They used to run inside GXM_UNLOCKED_SwapBuffers, i.e. under the device lock.
 * vita_settings_tick installs the port's hooks on the first frames, and each
 * installer runs a self-check comparing the hook with the game's own code --
 * about 200 seconds of them in all by October 2026. All that time the main
 * thread held the device lock, so Celeste's loader thread, whose next step
 * (MTN DATA LOAD) creates vertex buffers, waited for it: "MTN DATA LOAD:
 * 208844ms", a load that takes 1 s, and a title screen that sat for four
 * minutes before a save could be opened. It grew with every hook added. The
 * gxm-thread path never had it because it already ran these outside the lock.
 * None of them needs the lock: anything they do to the device goes through the
 * locked entry points like any other caller. */
static void GXM_INTERNAL_RunGameThreadHooks(void)
{
	extern void vita_settings_tick(void) __attribute__((weak));
	extern void vita_autoinput_level_started(void) __attribute__((weak));
	extern void vita_managed_prof_report(unsigned int frames) __attribute__((weak));
	unsigned int frames = g_gxmPendingProfFrames;
	if (vita_settings_tick != NULL)
		vita_settings_tick();
	if (g_gxmPendingLevelStarted)
	{
		g_gxmPendingLevelStarted = 0;
		if (vita_autoinput_level_started != NULL)
			vita_autoinput_level_started();
	}
	if (frames != 0)
	{
		g_gxmPendingProfFrames -= frames;
		if (vita_managed_prof_report != NULL)
			vita_managed_prof_report(frames);
	}
}

static void GXM_Q_SyncBegin(GXM_Renderer *renderer);
static void GXM_Q_SyncEnd(GXM_Renderer *renderer);
#include "gxm_queue.inc"


static void GXM_SwapBuffers(
	FNA3D_Renderer *driverData,
	FNA3D_Rect *sourceRectangle,
	FNA3D_Rect *destinationRectangle,
	void *overrideWindowHandle
) {
	extern void vita_prof_frame(void) __attribute__((weak));
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SwapBuffers(driverData, sourceRectangle, destinationRectangle, overrideWindowHandle);
	GXM_UNLOCK(driverData);
	GXM_INTERNAL_RunGameThreadHooks();
	/* The timer sampler reports from the game thread, between frames: resolving
	 * method names from the watchdog thread deadlocked the game. */
	if (vita_prof_frame != NULL)
		vita_prof_frame();
}

static void GXM_Clear(
	FNA3D_Renderer *driverData,
	FNA3D_ClearOptions options,
	FNA3D_Vec4 *color,
	float depth,
	int32_t stencil
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_Clear(driverData, options, color, depth, stencil);
	GXM_UNLOCK(driverData);
}

static void GXM_DrawIndexedPrimitives(
	FNA3D_Renderer *driverData,
	FNA3D_PrimitiveType primitiveType,
	int32_t baseVertex,
	int32_t minVertexIndex,
	int32_t numVertices,
	int32_t startIndex,
	int32_t primitiveCount,
	FNA3D_Buffer *indices,
	FNA3D_IndexElementSize indexElementSize
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_DrawIndexedPrimitives(driverData, primitiveType, baseVertex, minVertexIndex, numVertices, startIndex, primitiveCount, indices, indexElementSize);
	GXM_UNLOCK(driverData);
}

static void GXM_DrawInstancedPrimitives(
	FNA3D_Renderer *driverData,
	FNA3D_PrimitiveType primitiveType,
	int32_t baseVertex,
	int32_t minVertexIndex,
	int32_t numVertices,
	int32_t startIndex,
	int32_t primitiveCount,
	int32_t instanceCount,
	FNA3D_Buffer *indices,
	FNA3D_IndexElementSize indexElementSize
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_DrawInstancedPrimitives(driverData, primitiveType, baseVertex, minVertexIndex, numVertices, startIndex, primitiveCount, instanceCount, indices, indexElementSize);
	GXM_UNLOCK(driverData);
}

static void GXM_DrawPrimitives(
	FNA3D_Renderer *driverData,
	FNA3D_PrimitiveType primitiveType,
	int32_t vertexStart,
	int32_t primitiveCount
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_DrawPrimitives(driverData, primitiveType, vertexStart, primitiveCount);
	GXM_UNLOCK(driverData);
}

static void GXM_SetRenderTargets(
	FNA3D_Renderer *driverData,
	FNA3D_RenderTargetBinding *renderTargets,
	int32_t numRenderTargets,
	FNA3D_Renderbuffer *depthStencilBuffer,
	FNA3D_DepthFormat depthFormat,
	uint8_t preserveTargetContents
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetRenderTargets(driverData, renderTargets, numRenderTargets, depthStencilBuffer, depthFormat, preserveTargetContents);
	GXM_UNLOCK(driverData);
}

static void GXM_ResolveTarget(
	FNA3D_Renderer *driverData,
	FNA3D_RenderTargetBinding *target
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_ResolveTarget(driverData, target);
	GXM_UNLOCK(driverData);
}

static void GXM_VerifySampler(
	FNA3D_Renderer *driverData,
	int32_t index,
	FNA3D_Texture *texture,
	FNA3D_SamplerState *sampler
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_VerifySampler(driverData, index, texture, sampler);
	GXM_UNLOCK(driverData);
}

static void GXM_VerifyVertexSampler(
	FNA3D_Renderer *driverData,
	int32_t index,
	FNA3D_Texture *texture,
	FNA3D_SamplerState *sampler
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_VerifyVertexSampler(driverData, index, texture, sampler);
	GXM_UNLOCK(driverData);
}

static void GXM_ApplyVertexBufferBindings(
	FNA3D_Renderer *driverData,
	FNA3D_VertexBufferBinding *bindings,
	int32_t numBindings,
	uint8_t bindingsUpdated,
	int32_t baseVertex
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_ApplyVertexBufferBindings(driverData, bindings, numBindings, bindingsUpdated, baseVertex);
	GXM_UNLOCK(driverData);
}

static void GXM_ApplyEffect(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect,
	uint32_t pass,
	MOJOSHADER_effectStateChanges *stateChanges
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_ApplyEffect(driverData, effect, pass, stateChanges);
	GXM_UNLOCK(driverData);
}

static void GXM_BeginPassRestore(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect,
	MOJOSHADER_effectStateChanges *stateChanges
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_BeginPassRestore(driverData, effect, stateChanges);
	GXM_UNLOCK(driverData);
}

static void GXM_EndPassRestore(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_EndPassRestore(driverData, effect);
	GXM_UNLOCK(driverData);
}

static FNA3D_Texture* GXM_CreateTexture2D(
	FNA3D_Renderer *driverData,
	FNA3D_SurfaceFormat format,
	int32_t width,
	int32_t height,
	int32_t levelCount,
	uint8_t isRenderTarget
) {
	FNA3D_Texture* result;
	GXM_LOCK(driverData);
	result = GXM_UNLOCKED_CreateTexture2D(driverData, format, width, height, levelCount, isRenderTarget);
	GXM_UNLOCK(driverData);
	return result;
}

static FNA3D_Texture* GXM_CreateTextureCube(
	FNA3D_Renderer *driverData,
	FNA3D_SurfaceFormat format,
	int32_t size,
	int32_t levelCount,
	uint8_t isRenderTarget
) {
	FNA3D_Texture* result;
	GXM_LOCK(driverData);
	result = GXM_UNLOCKED_CreateTextureCube(driverData, format, size, levelCount, isRenderTarget);
	GXM_UNLOCK(driverData);
	return result;
}

static void GXM_SetTextureData2D(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x,
	int32_t y,
	int32_t w,
	int32_t h,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetTextureData2D(driverData, texture, x, y, w, h, level, data, dataLength);
	GXM_UNLOCK(driverData);
}

static void GXM_SetTextureDataCube(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x,
	int32_t y,
	int32_t w,
	int32_t h,
	FNA3D_CubeMapFace cubeMapFace,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetTextureDataCube(driverData, texture, x, y, w, h, cubeMapFace, level, data, dataLength);
	GXM_UNLOCK(driverData);
}

static void GXM_SetTextureDataYUV(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *y,
	FNA3D_Texture *u,
	FNA3D_Texture *v,
	int32_t yWidth,
	int32_t yHeight,
	int32_t uvWidth,
	int32_t uvHeight,
	void *data,
	int32_t dataLength
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetTextureDataYUV(driverData, y, u, v, yWidth, yHeight, uvWidth, uvHeight, data, dataLength);
	GXM_UNLOCK(driverData);
}

static void GXM_GetTextureData2D(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x,
	int32_t y,
	int32_t w,
	int32_t h,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_GetTextureData2D(driverData, texture, x, y, w, h, level, data, dataLength);
	GXM_UNLOCK(driverData);
}

static void GXM_GetTextureDataCube(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture,
	int32_t x,
	int32_t y,
	int32_t w,
	int32_t h,
	FNA3D_CubeMapFace cubeMapFace,
	int32_t level,
	void *data,
	int32_t dataLength
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_GetTextureDataCube(driverData, texture, x, y, w, h, cubeMapFace, level, data, dataLength);
	GXM_UNLOCK(driverData);
}

static void GXM_AddDisposeTexture(
	FNA3D_Renderer *driverData,
	FNA3D_Texture *texture
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_AddDisposeTexture(driverData, texture);
	GXM_UNLOCK(driverData);
}

static FNA3D_Renderbuffer* GXM_GenColorRenderbuffer(
	FNA3D_Renderer *driverData,
	int32_t width,
	int32_t height,
	FNA3D_SurfaceFormat format,
	int32_t multiSampleCount,
	FNA3D_Texture *texture
) {
	FNA3D_Renderbuffer* result;
	GXM_LOCK(driverData);
	result = GXM_UNLOCKED_GenColorRenderbuffer(driverData, width, height, format, multiSampleCount, texture);
	GXM_UNLOCK(driverData);
	return result;
}

static FNA3D_Renderbuffer* GXM_GenDepthStencilRenderbuffer(
	FNA3D_Renderer *driverData,
	int32_t width,
	int32_t height,
	FNA3D_DepthFormat format,
	int32_t multiSampleCount
) {
	FNA3D_Renderbuffer* result;
	GXM_LOCK(driverData);
	result = GXM_UNLOCKED_GenDepthStencilRenderbuffer(driverData, width, height, format, multiSampleCount);
	GXM_UNLOCK(driverData);
	return result;
}

static void GXM_AddDisposeRenderbuffer(
	FNA3D_Renderer *driverData,
	FNA3D_Renderbuffer *renderbuffer
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_AddDisposeRenderbuffer(driverData, renderbuffer);
	GXM_UNLOCK(driverData);
}

static FNA3D_Buffer* GXM_GenVertexBuffer(
	FNA3D_Renderer *driverData,
	uint8_t dynamic,
	FNA3D_BufferUsage usage,
	int32_t sizeInBytes
) {
	FNA3D_Buffer* result;
	GXM_LOCK(driverData);
	result = GXM_UNLOCKED_GenVertexBuffer(driverData, dynamic, usage, sizeInBytes);
	GXM_UNLOCK(driverData);
	return result;
}

static FNA3D_Buffer* GXM_GenIndexBuffer(
	FNA3D_Renderer *driverData,
	uint8_t dynamic,
	FNA3D_BufferUsage usage,
	int32_t sizeInBytes
) {
	FNA3D_Buffer* result;
	GXM_LOCK(driverData);
	result = GXM_UNLOCKED_GenIndexBuffer(driverData, dynamic, usage, sizeInBytes);
	GXM_UNLOCK(driverData);
	return result;
}

static void GXM_SetVertexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t elementCount,
	int32_t elementSizeInBytes,
	int32_t vertexStride,
	FNA3D_SetDataOptions options
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetVertexBufferData(driverData, buffer, offsetInBytes, data, elementCount, elementSizeInBytes, vertexStride, options);
	GXM_UNLOCK(driverData);
}

static void GXM_SetIndexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t dataLength,
	FNA3D_SetDataOptions options
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetIndexBufferData(driverData, buffer, offsetInBytes, data, dataLength, options);
	GXM_UNLOCK(driverData);
}

static void GXM_GetVertexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t elementCount,
	int32_t elementSizeInBytes,
	int32_t vertexStride
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_GetVertexBufferData(driverData, buffer, offsetInBytes, data, elementCount, elementSizeInBytes, vertexStride);
	GXM_UNLOCK(driverData);
}

static void GXM_GetIndexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t dataLength
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_GetIndexBufferData(driverData, buffer, offsetInBytes, data, dataLength);
	GXM_UNLOCK(driverData);
}

static void GXM_AddDisposeVertexBuffer(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_AddDisposeVertexBuffer(driverData, buffer);
	GXM_UNLOCK(driverData);
}

static void GXM_AddDisposeIndexBuffer(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_AddDisposeIndexBuffer(driverData, buffer);
	GXM_UNLOCK(driverData);
}

static void GXM_CreateEffect(
	FNA3D_Renderer *driverData,
	uint8_t *effectCode,
	uint32_t effectCodeLength,
	FNA3D_Effect **effect,
	MOJOSHADER_effect **effectData
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_CreateEffect(driverData, effectCode, effectCodeLength, effect, effectData);
	GXM_UNLOCK(driverData);
}

static void GXM_CloneEffect(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *cloneSource,
	FNA3D_Effect **effect,
	MOJOSHADER_effect **effectData
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_CloneEffect(driverData, cloneSource, effect, effectData);
	GXM_UNLOCK(driverData);
}

static void GXM_AddDisposeEffect(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_AddDisposeEffect(driverData, effect);
	GXM_UNLOCK(driverData);
}

static void GXM_SetViewport(
	FNA3D_Renderer *driverData,
	FNA3D_Viewport *viewport
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetViewport(driverData, viewport);
	GXM_UNLOCK(driverData);
}

static void GXM_SetScissorRect(
	FNA3D_Renderer *driverData,
	FNA3D_Rect *scissor
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetScissorRect(driverData, scissor);
	GXM_UNLOCK(driverData);
}

static void GXM_SetReferenceStencil(
	FNA3D_Renderer *driverData,
	int32_t ref
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetReferenceStencil(driverData, ref);
	GXM_UNLOCK(driverData);
}

static void GXM_SetDepthStencilState(
	FNA3D_Renderer *driverData,
	FNA3D_DepthStencilState *depthStencilState
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetDepthStencilState(driverData, depthStencilState);
	GXM_UNLOCK(driverData);
}

static void GXM_ApplyRasterizerState(
	FNA3D_Renderer *driverData,
	FNA3D_RasterizerState *rasterizerState
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_ApplyRasterizerState(driverData, rasterizerState);
	GXM_UNLOCK(driverData);
}

static void GXM_ReadBackbuffer(
	FNA3D_Renderer *driverData,
	int32_t x,
	int32_t y,
	int32_t w,
	int32_t h,
	void *data,
	int32_t dataLength
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_ReadBackbuffer(driverData, x, y, w, h, data, dataLength);
	GXM_UNLOCK(driverData);
}

static void GXM_SetStringMarker(
	FNA3D_Renderer *driverData,
	const char *text
) {
	GXM_LOCK(driverData);
	GXM_UNLOCKED_SetStringMarker(driverData, text);
	GXM_UNLOCK(driverData);
}

/* Reserve optional texture slabs before content loading starts. */
static void GXM_INTERNAL_PrewarmTextureSlabs(void)
{
	char spec[32];
	if (!GXM_INTERNAL_ReadSmallFile(
		"ux0:data/Celeste/prewarm-slabs.txt", spec, sizeof(spec)))
	{
		return;
	}

	int want = SDL_atoi(spec);
	if (want <= 0)
	{
		return;
	}

	uint64_t start = sceKernelGetProcessTimeWide();
	int made = GXM_SubPrewarm(
		GXM_MEM_LPDDR_RW,
		(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ |
		                          SCE_GXM_MEMORY_ATTRIB_WRITE),
		want
	);
	FNA3D_LogInfo("GXM: prewarm -- asked %d slab(s), made %d, took %uus",
	              want, made,
	              (unsigned int) (sceKernelGetProcessTimeWide() - start));
}

/* gxm-thread.txt: start the worker and route the per-frame entry points
 * through the command queue (see "command queue"). */
static void GXM_INTERNAL_StartQueue(GXM_Renderer *renderer, FNA3D_Device *device)
{
	GXM_Queue *q;
	SceUID fd = sceIoOpen("ux0:data/Celeste/gxm-thread.txt", SCE_O_RDONLY, 0);
	GXM_Renderer *arg = renderer;
	int started;
	/* Placement, from the marker's contents: "cores=12" lets the worker run on
	 * either of the second and third user cores -- the default, since pinned to
	 * one core it was sometimes starved there for half a minute at a time by
	 * audio streaming (the game thread then waited ~3 ms a frame for it); "cores=2"
	 * pins it to the third. "prio=N" sets its priority (default: the process
	 * default). */
	char spec[64] = {0};
	int mask = 0x60000, prio = 0x10000100;
	const char *at;
	if (fd < 0)
	{
		return;
	}
	sceIoRead(fd, spec, sizeof(spec) - 1);
	sceIoClose(fd);
	if ((at = SDL_strstr(spec, "cores=")) != NULL)
	{
		mask = 0;
		for (at += 6; *at >= '0' && *at <= '2'; at++)
			mask |= 0x10000 << (*at - '0');
		if (mask == 0)
			mask = 0x60000;
	}
	if ((at = SDL_strstr(spec, "prio=")) != NULL)
	{
		int value = SDL_atoi(at + 5);
		if (value >= 64 && value <= 191)
			prio = value;
	}
	q = (GXM_Queue*) SDL_calloc(1, sizeof(GXM_Queue));
	if (q != NULL)
	{
		/* Its own memory block, not the C heap: the texture loader allocates
		 * each atlas's payload there (Marshal.AllocHGlobal) and the largest
		 * atlases stop fitting if 2 MiB of it goes to the queue. */
		SceUID block = sceKernelAllocMemBlock("gxm_queue", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
		                                      GXM_Q_RING, NULL);
		void *base = NULL;
		if (block >= 0 && sceKernelGetMemBlockBase(block, &base) >= 0)
			q->ring = (uint8_t*) base;
		q->producer = SDL_CreateMutex();
		q->wake = sceKernelCreateSema("gxm_queue", 0, 0, 0x7fffffff, NULL);
		/* Third user core; the game thread is on the first. */
		q->thread = sceKernelCreateThread("gxm_worker", GXM_Q_Worker, prio,
		                                  0x40000, 0, mask, NULL);
	}
	if (q == NULL || q->ring == NULL || q->producer == NULL || q->wake < 0 || q->thread < 0)
	{
		FNA3D_LogWarn("GXM: gxm-thread: could not create the worker; running single-threaded");
		return;
	}
	renderer->queue = q;
	GXM_Q_Barrier();
	started = sceKernelStartThread(q->thread, sizeof(arg), &arg);
	if (started < 0)
	{
		renderer->queue = NULL;
		FNA3D_LogWarn("GXM: gxm-thread: worker failed to start (0x%08X); running single-threaded",
		              (unsigned) started);
		return;
	}
	while (q->workerThreadId == 0)
	{
		sceKernelDelayThread(100);
	}
	device->SwapBuffers = GXMQ_SwapBuffers;
	device->Clear = GXMQ_Clear;
	device->DrawIndexedPrimitives = GXMQ_DrawIndexedPrimitives;
	device->DrawInstancedPrimitives = GXMQ_DrawInstancedPrimitives;
	device->DrawPrimitives = GXMQ_DrawPrimitives;
	device->SetRenderTargets = GXMQ_SetRenderTargets;
	device->ResolveTarget = GXMQ_ResolveTarget;
	device->VerifySampler = GXMQ_VerifySampler;
	device->VerifyVertexSampler = GXMQ_VerifyVertexSampler;
	device->ApplyVertexBufferBindings = GXMQ_ApplyVertexBufferBindings;
	device->ApplyEffect = GXMQ_ApplyEffect;
	device->BeginPassRestore = GXMQ_BeginPassRestore;
	device->EndPassRestore = GXMQ_EndPassRestore;
	device->SetViewport = GXMQ_SetViewport;
	device->SetScissorRect = GXMQ_SetScissorRect;
	device->SetDepthStencilState = GXMQ_SetDepthStencilState;
	device->ApplyRasterizerState = GXMQ_ApplyRasterizerState;
	device->SetBlendState = GXMQ_SetBlendState;
	device->SetBlendFactor = GXMQ_SetBlendFactor;
	device->SetMultiSampleMask = GXMQ_SetMultiSampleMask;
	device->SetReferenceStencil = GXMQ_SetReferenceStencil;
	device->SetVertexBufferData = GXMQ_SetVertexBufferData;
	device->SetIndexBufferData = GXMQ_SetIndexBufferData;
	device->GetBlendFactor = GXMQ_GetBlendFactor;
	device->GetMultiSampleMask = GXMQ_GetMultiSampleMask;
	device->GetReferenceStencil = GXMQ_GetReferenceStencil;
	device->ResetBackbuffer = GXMQ_ResetBackbuffer;
	device->CreateTexture3D = GXMQ_CreateTexture3D;
	device->SetTextureData3D = GXMQ_SetTextureData3D;
	device->GetTextureData3D = GXMQ_GetTextureData3D;
	FNA3D_LogInfo("GXM: gxm-thread: GXM context driven from a worker thread (%u KiB queue, cores 0x%X, priority 0x%X)",
	              (unsigned) (GXM_Q_RING >> 10), (unsigned) mask, (unsigned) prio);
}

static FNA3D_Device* GXM_CreateDevice(
	FNA3D_PresentationParameters *presentationParameters,
	uint8_t debugMode
) {
	FNA3D_Device *result;
	GXM_Renderer *renderer;
	SceGxmInitializeParams initParams;
	SceGxmContextParams contextParams;
	SceGxmShaderPatcherParams patcherParams;
	SceGxmRenderTargetParams targetParams;
	int32_t i;

	renderer = (GXM_Renderer*) SDL_malloc(sizeof(GXM_Renderer));
	SDL_memset(renderer, 0, sizeof(GXM_Renderer));
	/* Not zero: a zero scale would collapse the viewport to nothing on any frame
	 * drawn before the first render target is bound. */
	renderer->targetScaleX = 1.0f;
	renderer->targetScaleY = 1.0f;

	/* Before anything else: the entry points take this lock, and Celeste's
	 * loader threads reach some of them very early. */
	renderer->deviceThread = SDL_ThreadID();
	renderer->contextLock = SDL_CreateMutex();
	if (renderer->contextLock == NULL)
	{
		FNA3D_LogError("GXM: could not create the device lock: %s", SDL_GetError());
		SDL_free(renderer);
		return NULL;
	}

	renderer->window = (SDL_Window*) presentationParameters->deviceWindowHandle;
	renderer->backbufferFormat = FNA3D_SURFACEFORMAT_COLOR;
	renderer->backbufferDepthFormat = presentationParameters->depthStencilFormat;
	renderer->vsync =
		(presentationParameters->presentationInterval != FNA3D_PRESENTINTERVAL_IMMEDIATE);
	if (renderer->vsync && GXM_INTERNAL_NoVsync())
	{
		/* Same switch as the reset path: both assign vsync and only patching one of
		 * them made the marker silently ineffective on a fresh device. */
		renderer->vsync = 0;
	}
	FNA3D_LogInfo("GXM: presentation vblank wait=%s", renderer->vsync ? "on" : "off");
	renderer->supportsDXT = 1;
	GXM_INTERNAL_DepthNone();
	renderer->multiSampleMask = -1;
	/* Starts past the fence window so a fresh slot stamped 0 reads as free. */
	renderer->frameIndex = GXM_DISPLAY_MAX_PENDING + 1;

	/* --- library init --- */
	SDL_memset(&initParams, 0, sizeof(initParams));
	initParams.flags = 0;
	initParams.displayQueueMaxPendingCount = GXM_DISPLAY_MAX_PENDING;
	initParams.displayQueueCallback = GXM_INTERNAL_DisplayCallback;
	initParams.displayQueueCallbackDataSize = sizeof(GXM_DisplayCallbackData);
	initParams.parameterBufferSize = 16 * 1024 * 1024;

	FNA3D_LogInfo("GXM: sceGxmInitialize");
	if (sceGxmInitialize(&initParams) < 0)
	{
		FNA3D_LogError("GXM: sceGxmInitialize failed");
		SDL_free(renderer);
		return NULL;
	}

	/* --- context --- */
	renderer->vdmRing = GXM_MemAlloc(
		GXM_MEM_LPDDR_RW_UNCACHED, GXM_VDM_RING_SIZE,
		(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ, &renderer->vdmRingUid
	);
	renderer->vertexRing = GXM_MemAlloc(
		GXM_MEM_LPDDR_RW_UNCACHED, GXM_VERTEX_RING_SIZE,
		(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ, &renderer->vertexRingUid
	);
	renderer->fragmentRing = GXM_MemAlloc(
		GXM_MEM_LPDDR_RW_UNCACHED, GXM_FRAGMENT_RING_SIZE,
		(SceGxmMemoryAttribFlags) SCE_GXM_MEMORY_ATTRIB_READ, &renderer->fragmentRingUid
	);
	renderer->fragmentUsseRing = GXM_FragmentUsseAlloc(
		GXM_FRAGMENT_USSE_SIZE, &renderer->fragmentUsseRingUid, &renderer->fragmentUsseOffset
	);
	renderer->contextHostMem = SDL_malloc(SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE);

	if (renderer->vdmRing == NULL || renderer->vertexRing == NULL ||
	    renderer->fragmentRing == NULL || renderer->fragmentUsseRing == NULL)
	{
		FNA3D_LogError("GXM: out of memory allocating the command rings");
		SDL_free(renderer);
		return NULL;
	}

	SDL_memset(&contextParams, 0, sizeof(contextParams));
	contextParams.hostMem = renderer->contextHostMem;
	contextParams.hostMemSize = SCE_GXM_MINIMUM_CONTEXT_HOST_MEM_SIZE;
	contextParams.vdmRingBufferMem = renderer->vdmRing;
	contextParams.vdmRingBufferMemSize = GXM_VDM_RING_SIZE;
	contextParams.vertexRingBufferMem = renderer->vertexRing;
	contextParams.vertexRingBufferMemSize = GXM_VERTEX_RING_SIZE;
	contextParams.fragmentRingBufferMem = renderer->fragmentRing;
	contextParams.fragmentRingBufferMemSize = GXM_FRAGMENT_RING_SIZE;
	contextParams.fragmentUsseRingBufferMem = renderer->fragmentUsseRing;
	contextParams.fragmentUsseRingBufferMemSize = GXM_FRAGMENT_USSE_SIZE;
	contextParams.fragmentUsseRingBufferOffset = renderer->fragmentUsseOffset;

	FNA3D_LogInfo("GXM: creating the rendering context");
	if (sceGxmCreateContext(&contextParams, &renderer->context) < 0)
	{
		FNA3D_LogError("GXM: sceGxmCreateContext failed");
		SDL_free(renderer);
		return NULL;
	}

	if (debugMode)
	{
		/* Deliberately NOT calling sceGxmSetValidationEnable here.
		 *
		 * GXM's parameter validation is a devkit-only facility. On retail
		 * firmware the export is not provided, so the import resolves to NULL
		 * and calling it branches to address 0 -- which is exactly how this
		 * driver's first run on hardware died: PC=0, r12 holding the stub
		 * address, inside CreateDevice. There is no runtime way to ask whether
		 * an import resolved, so the only safe thing is not to reference it.
		 *
		 * FNA3D's debugMode still has meaning: the log hooks are already
		 * installed by the caller, and the driver is chatty about each
		 * initialisation step below. */
		FNA3D_LogInfo("GXM: debug mode on (GXM validation is devkit-only, skipped)");
	}

	/* --- shader patcher --- */
	/* CDRAM, not main memory.
	 *
	 * Measured on hardware: at this point in startup the app's USER_RW partition
	 * is already over-subscribed (sceKernelGetFreeMemorySize reported -2048K)
	 * while CDRAM had 96 MB free and untouched. This 2 MB request was the first
	 * thing to fail, and it took the whole graphics device with it. The patcher
	 * buffer holds patched shader programs: it is written by the CPU and read by
	 * the GPU, which is what CDRAM is for, and it is written rarely -- once per
	 * shader variant -- so CDRAM's slower CPU writes cost nothing measurable here.
	 *
	 * The emulator granted the main-memory version without complaint, which is why
	 * this went unnoticed until the first device run. */
	renderer->patcherBuffer = GXM_MemAlloc(
		GXM_MEM_CDRAM_RW, GXM_PATCHER_BUFFER_SIZE,
		(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE),
		&renderer->patcherBufferUid
	);
	{
		unsigned int vertexUsseOffset = 0, fragmentUsseOffset = 0;

		renderer->patcherVertexUsse = GXM_VertexUsseAlloc(
			GXM_PATCHER_VERTEX_USSE,
			&renderer->patcherVertexUsseUid,
			&vertexUsseOffset
		);
		renderer->patcherFragmentUsse = GXM_FragmentUsseAlloc(
			GXM_PATCHER_FRAGMENT_USSE,
			&renderer->patcherFragmentUsseUid,
			&fragmentUsseOffset
		);

		if (renderer->patcherBuffer == NULL ||
		    renderer->patcherVertexUsse == NULL ||
		    renderer->patcherFragmentUsse == NULL)
		{
			/* Say WHICH one, and how much it wanted.
			 *
			 * These are three different resources -- ordinary LPDDR, vertex USSE
			 * and fragment USSE -- and USSE is far scarcer than main memory on a
			 * real console while an emulator will hand over almost anything. One
			 * shared message for all three turns a specific, fixable failure into
			 * a guess, and on a device there is no debugger to resolve it. */
			SceKernelFreeMemorySizeInfo freeInfo;

			/* Report the budget BEFORE the error, and with LogInfo.
			 *
			 * FNA3D_LogError is not a logging call inside this driver: FNA hooks
			 * FNA3D's error callback to a managed function that throws, so it
			 * never returns and anything after it in the same function is
			 * unreachable. Two diagnostic lines were written after the LogError
			 * below and neither ever appeared on the device, which is how this was
			 * found. LogInfo and LogWarn are ordinary logging and safe here.
			 *
			 * "Out of memory" on its own does not say whether the driver is greedy
			 * or the budget is small, and those need opposite fixes. The kernel
			 * reports the three pools separately, which also answers whether CDRAM
			 * is a viable home for a buffer main memory cannot hold. */
			freeInfo.size = sizeof (freeInfo);
			if (sceKernelGetFreeMemorySize (&freeInfo) == 0)
			{
				/* SIGNED. These fields are int and USER_RW came back NEGATIVE on
				 * hardware -- the partition was over-subscribed -- which an
				 * unsigned cast printed as 4294965248K and made unreadable. */
				FNA3D_LogInfo(
					"GXM: free at that moment -- USER_RW %dK, CDRAM %dK,"
					" phycont %dK",
					(int) (freeInfo.size_user / 1024),
					(int) (freeInfo.size_cdram / 1024),
					(int) (freeInfo.size_phycont / 1024)
				);
			}
			FNA3D_LogInfo(
				"GXM: this driver had already taken -- LPDDR %uK,"
				" LPDDR-uncached %uK, CDRAM %uK",
				(unsigned) (GXM_MemAllocated(GXM_MEM_LPDDR_RW) / 1024),
				(unsigned) (GXM_MemAllocated(GXM_MEM_LPDDR_RW_UNCACHED) / 1024),
				(unsigned) (GXM_MemAllocated(GXM_MEM_CDRAM_RW) / 1024)
			);

			FNA3D_LogError(
				"GXM: out of memory allocating shader patcher memory:"
				" buffer(CDRAM %uK)=%s vertexUSSE(%uK)=%s fragmentUSSE(%uK)=%s",
				(unsigned) (GXM_PATCHER_BUFFER_SIZE >> 10),
				renderer->patcherBuffer ? "ok" : "FAILED",
				(unsigned) (GXM_PATCHER_VERTEX_USSE >> 10),
				renderer->patcherVertexUsse ? "ok" : "FAILED",
				(unsigned) (GXM_PATCHER_FRAGMENT_USSE >> 10),
				renderer->patcherFragmentUsse ? "ok" : "FAILED"
			);
			SDL_free(renderer);
			return NULL;
		}

		SDL_memset(&patcherParams, 0, sizeof(patcherParams));
		patcherParams.userData = NULL;
		patcherParams.hostAllocCallback = GXM_INTERNAL_PatcherHostAlloc;
		patcherParams.hostFreeCallback = GXM_INTERNAL_PatcherHostFree;
		patcherParams.bufferAllocCallback = NULL;
		patcherParams.bufferFreeCallback = NULL;
		patcherParams.bufferMem = renderer->patcherBuffer;
		patcherParams.bufferMemSize = GXM_PATCHER_BUFFER_SIZE;
		patcherParams.vertexUsseAllocCallback = NULL;
		patcherParams.vertexUsseFreeCallback = NULL;
		patcherParams.vertexUsseMem = renderer->patcherVertexUsse;
		patcherParams.vertexUsseMemSize = GXM_PATCHER_VERTEX_USSE;
		patcherParams.vertexUsseOffset = vertexUsseOffset;
		patcherParams.fragmentUsseAllocCallback = NULL;
		patcherParams.fragmentUsseFreeCallback = NULL;
		patcherParams.fragmentUsseMem = renderer->patcherFragmentUsse;
		patcherParams.fragmentUsseMemSize = GXM_PATCHER_FRAGMENT_USSE;
		patcherParams.fragmentUsseOffset = fragmentUsseOffset;
	}

	FNA3D_LogInfo("GXM: creating the shader patcher");
	if (sceGxmShaderPatcherCreate(&patcherParams, &renderer->patcher) < 0)
	{
		FNA3D_LogError("GXM: sceGxmShaderPatcherCreate failed");
		SDL_free(renderer);
		return NULL;
	}

	/* --- display buffers ---
	 *
	 * Physically contiguous memory first, CDRAM second.
	 *
	 * These are the one allocation the display controller itself scans out, via
	 * sceDisplaySetFrameBuf, so contiguity is a property they actually want --
	 * phycont guarantees it and CDRAM happens to provide it. The practical reason
	 * for the change is pressure: CDRAM runs to exactly zero free during loading and
	 * the textures that cannot fit spill into the contended main partition, where
	 * they compete with the managed heap. Three buffers at 960x544x4 is 6 MiB
	 * returned to the pool that runs out.
	 *
	 * TRIED AND REVERTED: phycont first, CDRAM second. The 6 MiB it would return to
	 * CDRAM is real, but phycont is only ~26 MiB and the render-target surfaces
	 * already occupy 18.5 of it -- adding the display buffers leaves 1.5 MiB, so any
	 * later target allocation falls back into CDRAM and undoes the saving. The one
	 * measurement afterwards was no better (1 of 2 runs reaching all six stages,
	 * against 4 of 4 before), which at that sample size proves nothing either way --
	 * and an unproven gain is not worth crowding the pool the targets depend on.
	 * Revisit only if phycont grows or the targets move. */
	FNA3D_LogInfo("GXM: allocating %d display buffers in CDRAM", GXM_DISPLAY_BUFFER_COUNT);
	for (i = 0; i < GXM_DISPLAY_BUFFER_COUNT; i += 1)
	{
		renderer->displayBuffers[i].address = GXM_MemAlloc(
			GXM_MEM_CDRAM_RW,
			(size_t) GXM_DISPLAY_STRIDE * GXM_DISPLAY_HEIGHT * 4,
			(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE),
			&renderer->displayBuffers[i].memUid
		);
		if (renderer->displayBuffers[i].address == NULL)
		{
			FNA3D_LogError("GXM: out of video memory allocating display buffers");
			SDL_free(renderer);
			return NULL;
		}
		SDL_memset(
			renderer->displayBuffers[i].address, 0,
			(size_t) GXM_DISPLAY_STRIDE * GXM_DISPLAY_HEIGHT * 4
		);
		sceGxmColorSurfaceInit(
			&renderer->displayBuffers[i].surface,
			SCE_GXM_COLOR_FORMAT_A8B8G8R8,
			SCE_GXM_COLOR_SURFACE_LINEAR,
			SCE_GXM_COLOR_SURFACE_SCALE_NONE,
			SCE_GXM_OUTPUT_REGISTER_SIZE_32BIT,
			GXM_DISPLAY_WIDTH,
			GXM_DISPLAY_HEIGHT,
			GXM_DISPLAY_STRIDE,
			renderer->displayBuffers[i].address
		);
		sceGxmSyncObjectCreate(&renderer->displayBuffers[i].sync);
	}
	renderer->backBufferIndex = 0;
	renderer->frontBufferIndex = GXM_DISPLAY_BUFFER_COUNT - 1;

	/* --- backbuffer render target and depth --- */
	SDL_memset(&targetParams, 0, sizeof(targetParams));
	targetParams.width = GXM_DISPLAY_WIDTH;
	targetParams.height = GXM_DISPLAY_HEIGHT;
	targetParams.scenesPerFrame = GXM_SCENES_PER_FRAME;
	targetParams.multisampleMode = SCE_GXM_MULTISAMPLE_NONE;
	targetParams.driverMemBlock = SCE_UID_INVALID_UID;

	/* How much GXM wants for its own bookkeeping, before asking for it.
	 *
	 * The failure here is SCE_GXM_ERROR_OUT_OF_MEMORY, and the memory in question
	 * is GXM's, not this driver's: driverMemBlock is SCE_UID_INVALID_UID, so GXM
	 * allocates internally from the app partition and no pool choice of ours
	 * affects it (moving the port's own render-target surfaces to CDRAM changed
	 * nothing, which is how that was established).
	 *
	 * That leaves three different fixes and this number picks between them. If the
	 * ask is large it scales with scenesPerFrame and that is the lever; if it is
	 * modest then the partition is simply full and the fix is upstream in what Mono
	 * reserves; and either way the size is what a driverMemBlock we supply
	 * ourselves would have to be. */
	{
		uint32_t rtMemSize = 0;
		int rtSizeErr = sceGxmGetRenderTargetMemSize(&targetParams, &rtMemSize);
		FNA3D_LogInfo(
			"GXM: the backbuffer render target needs %uK of driver memory"
			" (query returned 0x%08X) for %ux%u scenesPerFrame=%u",
			(unsigned) (rtMemSize / 1024), (unsigned) rtSizeErr,
			(unsigned) targetParams.width, (unsigned) targetParams.height,
			(unsigned) targetParams.scenesPerFrame
		);
	}

	FNA3D_LogInfo("GXM: creating the backbuffer render target");
	{
		int rtErr = sceGxmCreateRenderTarget(&targetParams, &renderer->backbufferTarget);
		if (rtErr < 0)
		{
			SceKernelFreeMemorySizeInfo rtFree;

			/* The error code, and the budget, BEFORE the throwing LogError.
			 *
			 * sceGxmCreateRenderTarget's return value was being discarded, which
			 * left "could not create" covering causes that need opposite fixes:
			 * 0x805B0006 is out of memory (this call allocates its own driver
			 * memblock, because driverMemBlock is SCE_UID_INVALID_UID, and it
			 * comes from the app partition rather than from any pool this driver
			 * controls -- so moving the port's own allocations to CDRAM does not
			 * help it, which was tried and did not), while an invalid-value code
			 * would mean the dimensions or scenesPerFrame are wrong instead.
			 *
			 * scenesPerFrame is printed because it scales that driver allocation
			 * and is the obvious lever if this is memory. */
			rtFree.size = sizeof (rtFree);
			if (sceKernelGetFreeMemorySize (&rtFree) == 0)
			{
				FNA3D_LogInfo(
					"GXM: at render-target creation -- free USER_RW %dK,"
					" CDRAM %dK, phycont %dK",
					(int) (rtFree.size_user / 1024),
					(int) (rtFree.size_cdram / 1024),
					(int) (rtFree.size_phycont / 1024)
				);
			}
			FNA3D_LogError(
				"GXM: could not create the backbuffer render target:"
				" sceGxmCreateRenderTarget returned 0x%08X for %ux%u,"
				" scenesPerFrame=%u",
				(unsigned) rtErr,
				(unsigned) targetParams.width,
				(unsigned) targetParams.height,
				(unsigned) targetParams.scenesPerFrame
			);
			SDL_free(renderer);
			return NULL;
		}
	}

	{
		int32_t alignedWidth = (GXM_DISPLAY_WIDTH + 31) & ~31;
		int32_t alignedHeight = (GXM_DISPLAY_HEIGHT + 31) & ~31;
		renderer->backbufferDepth.depthData = GXM_MemAlloc(
			GXM_MEM_LPDDR_RW,
			(size_t) alignedWidth * alignedHeight * 4,
			(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE),
			&renderer->backbufferDepth.depthUid
		);
		if (renderer->backbufferDepth.depthData == NULL)
		{
			FNA3D_LogError("GXM: out of memory allocating the backbuffer depth buffer");
			SDL_free(renderer);
			return NULL;
		}
		/* See GXM_GenDepthStencilRenderbuffer: DF32M_S8 needs a real stencil
		 * plane, and the backbuffer surface is bound in every single scene, so
		 * getting this wrong is a black screen from frame one. */
		renderer->backbufferDepth.stencilData = GXM_MemAlloc(
			GXM_MEM_LPDDR_RW,
			(size_t) alignedWidth * alignedHeight,
			(SceGxmMemoryAttribFlags) (SCE_GXM_MEMORY_ATTRIB_READ | SCE_GXM_MEMORY_ATTRIB_WRITE),
			&renderer->backbufferDepth.stencilUid
		);
		if (renderer->backbufferDepth.stencilData == NULL)
		{
			FNA3D_LogError("GXM: out of memory allocating the backbuffer stencil buffer");
			SDL_free(renderer);
			return NULL;
		}
		SDL_memset(renderer->backbufferDepth.depthData, 0xAA,
		           (size_t) alignedWidth * alignedHeight * 4);
		SDL_memset(renderer->backbufferDepth.stencilData, 0x55,
		           (size_t) alignedWidth * alignedHeight);
		renderer->backbufferDepth.isDepth = 1;
		if (sceGxmDepthStencilSurfaceInit(
			&renderer->backbufferDepth.surface,
			SCE_GXM_DEPTH_STENCIL_FORMAT_DF32M_S8,
			SCE_GXM_DEPTH_STENCIL_SURFACE_TILED,
			(unsigned int) alignedWidth,
			renderer->backbufferDepth.depthData,
			renderer->backbufferDepth.stencilData
		) < 0) {
			FNA3D_LogError("GXM: sceGxmDepthStencilSurfaceInit failed for the backbuffer");
			SDL_free(renderer);
			return NULL;
		}
	}

	/* --- shader backend --- */
	FNA3D_LogInfo("GXM: starting the shader backend");
	renderer->shaderContext = MOJOSHADER_gxmCreateContext(
		renderer->patcher,
		"ux0:data/Celeste/shadercache",
		NULL
	);
	if (renderer->shaderContext == NULL)
	{
		FNA3D_LogError("GXM: could not create the MojoShader GXM context");
		SDL_free(renderer);
		return NULL;
	}
	MOJOSHADER_gxmMakeContextCurrent(renderer->shaderContext);

	if (!GXM_INTERNAL_InitIdentityIndices(renderer))
	{
		FNA3D_LogError("GXM: out of memory allocating the identity index list");
		SDL_free(renderer);
		return NULL;
	}
	/* Cheap, and the difference between "my shader is wrong" and "the compiler
	 * is not working" is the single most useful thing to know during bring-up. */
	if (debugMode)
	{
		MOJOSHADER_gxmProbeCompiler();
	}

	FNA3D_LogInfo("GXM: compiling the clear shaders (first run is slow)");
	if (!GXM_INTERNAL_InitClearResources(renderer))
	{
		/* Every Clear would become a silent no-op, which presents as a black
		 * screen with a device that claims to have been created -- the least
		 * diagnosable failure there is. Refuse instead: the caller then reports
		 * device creation failure, and the Cg compiler's own error text is
		 * already in the log above it. */
		FNA3D_LogError(
			"GXM: refusing to create a device that cannot clear -- %s",
			MOJOSHADER_gxmGetError()
		);
		SDL_free(renderer);
		return NULL;
	}

	/* --- initial state --- */
	sceGxmDepthStencilSurfaceInitDisabled(&renderer->disabledDepthSurface);

	renderer->currentTarget = renderer->backbufferTarget;
	renderer->currentColorSurface = &renderer->displayBuffers[renderer->backBufferIndex].surface;
	renderer->currentDepthSurface = &renderer->backbufferDepth.surface;
	renderer->currentDepthEnabled = 1;
	renderer->currentFragmentSync = renderer->displayBuffers[renderer->backBufferIndex].sync;
	renderer->currentWidth = GXM_DISPLAY_WIDTH;
	renderer->currentHeight = GXM_DISPLAY_HEIGHT;

	renderer->viewport.x = 0;
	renderer->viewport.y = 0;
	renderer->viewport.w = GXM_DISPLAY_WIDTH;
	renderer->viewport.h = GXM_DISPLAY_HEIGHT;
	renderer->viewport.minDepth = 0.0f;
	renderer->viewport.maxDepth = 1.0f;
	renderer->scissorRect.x = 0;
	renderer->scissorRect.y = 0;
	renderer->scissorRect.w = GXM_DISPLAY_WIDTH;
	renderer->scissorRect.h = GXM_DISPLAY_HEIGHT;

	renderer->blendState.colorSourceBlend = FNA3D_BLEND_ONE;
	renderer->blendState.colorDestinationBlend = FNA3D_BLEND_ZERO;
	renderer->blendState.alphaSourceBlend = FNA3D_BLEND_ONE;
	renderer->blendState.alphaDestinationBlend = FNA3D_BLEND_ZERO;
	renderer->blendState.colorWriteEnable = FNA3D_COLORWRITECHANNELS_ALL;
	renderer->blendStateDirty = 1;

	GXM_INTERNAL_PrewarmTextureSlabs();

	FNA3D_LogInfo("FNA3D GXM driver ready (%dx%d, %s)",
	              GXM_DISPLAY_WIDTH, GXM_DISPLAY_HEIGHT,
	              renderer->vsync ? "vsync" : "no vsync");

	result = (FNA3D_Device*) SDL_malloc(sizeof(FNA3D_Device));
	ASSIGN_DRIVER(GXM)
	result->driverData = (FNA3D_Renderer*) renderer;
	GXM_INTERNAL_StartQueue(renderer, result);
	return result;
}

FNA3D_Driver GXMDriver = {
	"GXM",
	GXM_PrepareWindowAttributes,
	GXM_GetDrawableSize,
	GXM_CreateDevice
};
