/* ------------------------------------------------------------ command queue
 *
 * gxm-thread.txt: the GXM context is driven from a worker thread.
 *
 * In Celeste's large rooms the game thread spends ~3.5 ms of every frame inside
 * this driver (13 render-target switches at ~83 us of scene end/begin, ~20
 * draws, vertex uploads, the swap). None of that produces anything the game
 * reads back, so the per-frame entry points below only record their arguments
 * into a ring buffer and return; a worker thread on another core replays them,
 * in order, through the very same GXM_UNLOCKED_* functions under the context
 * lock. GPU work, its order and every GXM call are unchanged -- only which
 * core issues them.
 *
 * What a call reads at the moment it is made is captured with it:
 *  - pointer arguments (viewports, states, render-target bindings, vertex
 *    declarations, clear colours) are copied by value;
 *  - vertex and index uploads copy the caller's data (the game reuses those
 *    arrays as soon as the call returns);
 *  - the shaders MojoShader has bound (samplers, vertex bindings and draws
 *    resolve registers against them), and for draws the shaders' packed
 *    uniforms, are snapshotted (the game commits the next effect pass long
 *    before the worker reaches the draw).
 * ApplyEffect and the pass save/restore calls are MojoShader bookkeeping on the
 * game thread (they fill FNA's state-change output); only their "programs must
 * be re-bound" side effect is queued.
 *
 * Every other entry point (resource creation and disposal, texture uploads,
 * read-backs, getters, queries) is synchronous: it first waits for the worker
 * to drain the queue, then runs on the calling thread exactly as before. Calls
 * from Celeste's loader threads take the same path. The game thread runs at
 * most one frame ahead: SwapBuffers waits for the previous swap to have been
 * issued. */

#include <psp2/kernel/threadmgr.h>

#define GXM_Q_RING (2u << 20)
#define GXM_Q_ALIGN(n) (((n) + 7u) & ~7u)

enum
{
	GXM_Q_WRAP = 1,
	GXM_Q_SWAP,
	GXM_Q_CLEAR,
	GXM_Q_DRAW_INDEXED,
	GXM_Q_DRAW_INSTANCED,
	GXM_Q_DRAW,
	GXM_Q_RENDER_TARGETS,
	GXM_Q_RESOLVE,
	GXM_Q_SAMPLER,
	GXM_Q_VERTEX_SAMPLER,
	GXM_Q_VERTEX_BINDINGS,
	GXM_Q_INVALIDATE_PROGRAMS,
	GXM_Q_VIEWPORT,
	GXM_Q_SCISSOR,
	GXM_Q_STENCIL_REF,
	GXM_Q_DEPTH_STENCIL,
	GXM_Q_RASTERIZER,
	GXM_Q_BLEND,
	GXM_Q_BLEND_FACTOR,
	GXM_Q_MULTISAMPLE_MASK,
	GXM_Q_VERTEX_DATA,
	GXM_Q_INDEX_DATA
};

typedef struct GXM_QHeader
{
	uint32_t op;
	uint32_t size;          /* whole record, header included, 8-aligned */
	MOJOSHADER_gxmShader *vert, *frag;
} GXM_QHeader;

typedef struct GXM_Queue
{
	uint8_t *ring;
	volatile uint32_t head;     /* bytes written (game thread) */
	volatile uint32_t tail;     /* bytes replayed (worker) */
	volatile uint32_t swapsQueued, swapsDone;
	volatile uint8_t sleeping, stop;
	SDL_mutex *producer;        /* one producer at a time; held across sync calls */
	SceUID wake;                /* worker semaphore */
	SceUID thread;
	SceUID workerThreadId;
	uint32_t syncCalls, asyncCalls;
	uint64_t busyUs, waitUs;    /* worker replaying; game thread waiting on it */
} GXM_Queue;

static inline void GXM_Q_Barrier(void)
{
	__sync_synchronize();
}

static inline int GXM_Q_OnWorker(GXM_Queue *q)
{
	return q != NULL && sceKernelGetThreadId() == q->workerThreadId;
}

/* Wait until every queued call has been replayed. Caller holds q->producer. */
static void GXM_Q_Drain(GXM_Queue *q)
{
	uint64_t t0;
	if (q->tail == q->head)
	{
		GXM_Q_Barrier();
		return;
	}
	t0 = sceKernelGetProcessTimeWide();
	while (q->tail != q->head)
	{
		if (q->sleeping)
			sceKernelSignalSema(q->wake, 1);
		sceKernelDelayThread(30);
	}
	q->waitUs += sceKernelGetProcessTimeWide() - t0;
	GXM_Q_Barrier();
}

/* Room for one record of `bytes`; returns where to write it. Caller holds
 * q->producer and publishes the record with GXM_Q_Publish. */
static uint8_t *GXM_Q_Reserve(GXM_Queue *q, uint32_t op, uint32_t bytes)
{
	uint32_t need = GXM_Q_ALIGN(bytes), pos, gap;
	GXM_QHeader *h;
	SDL_assert(need <= GXM_Q_RING / 4);
	pos = q->head % GXM_Q_RING;
	gap = (pos + need > GXM_Q_RING) ? GXM_Q_RING - pos : 0;
	if (GXM_Q_RING - (q->head - q->tail) < need + gap)
	{
		uint64_t t0 = sceKernelGetProcessTimeWide();
		while (GXM_Q_RING - (q->head - q->tail) < need + gap)
		{
			if (q->sleeping)
				sceKernelSignalSema(q->wake, 1);
			sceKernelDelayThread(30);
		}
		q->waitUs += sceKernelGetProcessTimeWide() - t0;
	}
	if (gap)
	{
		h = (GXM_QHeader*) (q->ring + pos);
		h->op = GXM_Q_WRAP;
		h->size = gap;
		GXM_Q_Barrier();
		q->head += gap;
		pos = 0;
	}
	h = (GXM_QHeader*) (q->ring + pos);
	h->op = op;
	h->size = need;
	h->vert = NULL;
	h->frag = NULL;
	return (uint8_t*) h;
}

static void GXM_Q_Publish(GXM_Queue *q, uint8_t *record)
{
	GXM_Q_Barrier();
	q->head += ((GXM_QHeader*) record)->size;
	q->asyncCalls += 1;
	GXM_Q_Barrier();
	if (q->sleeping)
		sceKernelSignalSema(q->wake, 1);
}

/* GXM_LOCK/GXM_UNLOCK hooks: synchronous entry points drain the queue first and
 * keep other producers out until they return. Nothing to do on the worker
 * (nested locks while replaying) or with the queue off. */
static void GXM_Q_SyncBegin(GXM_Renderer *renderer)
{
	GXM_Queue *q = renderer->queue;
	if (q == NULL || GXM_Q_OnWorker(q))
		return;
	SDL_LockMutex(q->producer);
	GXM_Q_Drain(q);
	q->syncCalls += 1;
}

static void GXM_Q_SyncEnd(GXM_Renderer *renderer)
{
	GXM_Queue *q = renderer->queue;
	if (q == NULL || GXM_Q_OnWorker(q))
		return;
	SDL_UnlockMutex(q->producer);
}

/* --------------------------------------------------------- record layouts */

typedef struct { GXM_QHeader h; uint8_t hasSrc, hasDst; FNA3D_Rect src, dst; void *window; } GXM_QSwap;
typedef struct { GXM_QHeader h; FNA3D_ClearOptions options; FNA3D_Vec4 color; float depth; int32_t stencil; } GXM_QClear;
typedef struct
{
	GXM_QHeader h;
	FNA3D_PrimitiveType type;
	int32_t baseVertex, minVertexIndex, numVertices, startIndex, primitiveCount, instanceCount;
	int32_t vertexStart;
	FNA3D_Buffer *indices;
	FNA3D_IndexElementSize indexSize;
	uint32_t uniformFloats;
	/* float uniforms[uniformFloats] follow */
} GXM_QDraw;
typedef struct
{
	GXM_QHeader h;
	int32_t count;
	FNA3D_Renderbuffer *depth;
	FNA3D_DepthFormat depthFormat;
	uint8_t preserve;
	/* FNA3D_RenderTargetBinding targets[count] follow */
} GXM_QTargets;
typedef struct { GXM_QHeader h; FNA3D_RenderTargetBinding target; } GXM_QResolve;
typedef struct { GXM_QHeader h; int32_t index; FNA3D_Texture *texture; FNA3D_SamplerState sampler; } GXM_QSampler;
typedef struct
{
	GXM_QHeader h;
	int32_t count, baseVertex;
	uint8_t updated;
	/* FNA3D_VertexBufferBinding bindings[count], then each binding's
	 * FNA3D_VertexElement array, follow */
} GXM_QBindings;
typedef struct { GXM_QHeader h; FNA3D_Viewport viewport; } GXM_QViewport;
typedef struct { GXM_QHeader h; FNA3D_Rect rect; } GXM_QScissor;
typedef struct { GXM_QHeader h; int32_t value; } GXM_QInt;
typedef struct { GXM_QHeader h; FNA3D_DepthStencilState state; } GXM_QDepthStencil;
typedef struct { GXM_QHeader h; FNA3D_RasterizerState state; } GXM_QRasterizer;
typedef struct { GXM_QHeader h; FNA3D_BlendState state; } GXM_QBlend;
typedef struct { GXM_QHeader h; FNA3D_Color color; } GXM_QColor;
typedef struct
{
	GXM_QHeader h;
	FNA3D_Buffer *buffer;
	int32_t offset, elementCount, elementSize, stride, length;
	FNA3D_SetDataOptions options;
	/* data follows */
} GXM_QData;

/* The original setters these replace (defined above, no lock). */
static void GXM_SetBlendState(FNA3D_Renderer *driverData, FNA3D_BlendState *blendState);
static void GXM_SetBlendFactor(FNA3D_Renderer *driverData, FNA3D_Color *blendFactor);
static void GXM_SetMultiSampleMask(FNA3D_Renderer *driverData, int32_t mask);

/* ------------------------------------------------------------------ worker */

static void GXM_Q_Replay(GXM_Renderer *renderer, GXM_QHeader *h)
{
	FNA3D_Renderer *d = (FNA3D_Renderer*) renderer;
	renderer->qActive = 1;
	renderer->qVert = h->vert;
	renderer->qFrag = h->frag;
	renderer->qUniforms = NULL;
	switch (h->op)
	{
	case GXM_Q_SWAP:
	{
		GXM_QSwap *c = (GXM_QSwap*) h;
		GXM_UNLOCKED_SwapBuffers(d, c->hasSrc ? &c->src : NULL, c->hasDst ? &c->dst : NULL, c->window);
		break;
	}
	case GXM_Q_CLEAR:
	{
		GXM_QClear *c = (GXM_QClear*) h;
		GXM_UNLOCKED_Clear(d, c->options, &c->color, c->depth, c->stencil);
		break;
	}
	case GXM_Q_DRAW_INDEXED:
	case GXM_Q_DRAW_INSTANCED:
	case GXM_Q_DRAW:
	{
		GXM_QDraw *c = (GXM_QDraw*) h;
		renderer->qUniforms = (const float*) (c + 1);
		if (h->op == GXM_Q_DRAW_INDEXED)
			GXM_UNLOCKED_DrawIndexedPrimitives(d, c->type, c->baseVertex, c->minVertexIndex,
				c->numVertices, c->startIndex, c->primitiveCount, c->indices, c->indexSize);
		else if (h->op == GXM_Q_DRAW_INSTANCED)
			GXM_UNLOCKED_DrawInstancedPrimitives(d, c->type, c->baseVertex, c->minVertexIndex,
				c->numVertices, c->startIndex, c->primitiveCount, c->instanceCount, c->indices, c->indexSize);
		else
			GXM_UNLOCKED_DrawPrimitives(d, c->type, c->vertexStart, c->primitiveCount);
		break;
	}
	case GXM_Q_RENDER_TARGETS:
	{
		GXM_QTargets *c = (GXM_QTargets*) h;
		GXM_UNLOCKED_SetRenderTargets(d, c->count > 0 ? (FNA3D_RenderTargetBinding*) (c + 1) : NULL,
			c->count, c->depth, c->depthFormat, c->preserve);
		break;
	}
	case GXM_Q_RESOLVE:
		GXM_UNLOCKED_ResolveTarget(d, &((GXM_QResolve*) h)->target);
		break;
	case GXM_Q_SAMPLER:
	{
		GXM_QSampler *c = (GXM_QSampler*) h;
		GXM_UNLOCKED_VerifySampler(d, c->index, c->texture, &c->sampler);
		break;
	}
	case GXM_Q_VERTEX_SAMPLER:
	{
		GXM_QSampler *c = (GXM_QSampler*) h;
		GXM_UNLOCKED_VerifyVertexSampler(d, c->index, c->texture, &c->sampler);
		break;
	}
	case GXM_Q_VERTEX_BINDINGS:
	{
		GXM_QBindings *c = (GXM_QBindings*) h;
		GXM_UNLOCKED_ApplyVertexBufferBindings(d, (FNA3D_VertexBufferBinding*) (c + 1),
			c->count, c->updated, c->baseVertex);
		break;
	}
	case GXM_Q_INVALIDATE_PROGRAMS:
		renderer->boundVertexProgram = NULL;
		renderer->boundFragmentProgram = NULL;
		renderer->vertexLayoutDirty = 1;
		break;
	case GXM_Q_VIEWPORT:
		GXM_UNLOCKED_SetViewport(d, &((GXM_QViewport*) h)->viewport);
		break;
	case GXM_Q_SCISSOR:
		GXM_UNLOCKED_SetScissorRect(d, &((GXM_QScissor*) h)->rect);
		break;
	case GXM_Q_STENCIL_REF:
		GXM_UNLOCKED_SetReferenceStencil(d, ((GXM_QInt*) h)->value);
		break;
	case GXM_Q_DEPTH_STENCIL:
		GXM_UNLOCKED_SetDepthStencilState(d, &((GXM_QDepthStencil*) h)->state);
		break;
	case GXM_Q_RASTERIZER:
		GXM_UNLOCKED_ApplyRasterizerState(d, &((GXM_QRasterizer*) h)->state);
		break;
	case GXM_Q_BLEND:
		GXM_SetBlendState(d, &((GXM_QBlend*) h)->state);
		break;
	case GXM_Q_BLEND_FACTOR:
		GXM_SetBlendFactor(d, &((GXM_QColor*) h)->color);
		break;
	case GXM_Q_MULTISAMPLE_MASK:
		GXM_SetMultiSampleMask(d, ((GXM_QInt*) h)->value);
		break;
	case GXM_Q_VERTEX_DATA:
	{
		GXM_QData *c = (GXM_QData*) h;
		/* The copy is packed: replay it as elementSize-wide elements. */
		GXM_UNLOCKED_SetVertexBufferData(d, c->buffer, c->offset, c + 1,
			c->elementCount, c->elementSize, c->stride, c->options);
		break;
	}
	case GXM_Q_INDEX_DATA:
	{
		GXM_QData *c = (GXM_QData*) h;
		GXM_UNLOCKED_SetIndexBufferData(d, c->buffer, c->offset, c + 1, c->length, c->options);
		break;
	}
	default:
		break;
	}
	renderer->qActive = 0;
	renderer->qUniforms = NULL;
}

static int GXM_Q_Worker(SceSize args, void *argp)
{
	GXM_Renderer *renderer = *(GXM_Renderer**) argp;
	GXM_Queue *q = renderer->queue;
	q->workerThreadId = sceKernelGetThreadId();
	g_gxmWorkerThread = q->workerThreadId;
	GXM_Q_Barrier();
	while (!q->stop)
	{
		uint64_t start;
		if (q->tail == q->head)
		{
			q->sleeping = 1;
			GXM_Q_Barrier();
			if (q->tail == q->head && !q->stop)
				sceKernelWaitSema(q->wake, 1, NULL);
			q->sleeping = 0;
			continue;
		}
		start = sceKernelGetProcessTimeWide();
		SDL_LockMutex(renderer->contextLock);
		while (q->tail != q->head)
		{
			GXM_QHeader *h;
			GXM_Q_Barrier();
			h = (GXM_QHeader*) (q->ring + (q->tail % GXM_Q_RING));
			if (h->op != GXM_Q_WRAP)
				GXM_Q_Replay(renderer, h);
			if (h->op == GXM_Q_SWAP)
				q->swapsDone += 1;
			GXM_Q_Barrier();
			q->tail += h->size;
		}
		SDL_UnlockMutex(renderer->contextLock);
		q->busyUs += sceKernelGetProcessTimeWide() - start;
	}
	return sceKernelExitDeleteThread(0);
}

/* ------------------------------------------------- queued entry points */

#define GXM_Q_OF(driverData) (((GXM_Renderer*) (driverData))->queue)

static void GXM_Q_Report(GXM_Queue *q);

static void GXM_Q_Shaders(GXM_QHeader *h)
{
	MOJOSHADER_gxmGetBoundShaders(&h->vert, &h->frag);
}

static void GXMQ_SwapBuffers(
	FNA3D_Renderer *driverData,
	FNA3D_Rect *sourceRectangle,
	FNA3D_Rect *destinationRectangle,
	void *overrideWindowHandle
) {
	extern void vita_prof_frame(void) __attribute__((weak));
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QSwap *c;
	uint32_t issued;
	SDL_LockMutex(q->producer);
	c = (GXM_QSwap*) GXM_Q_Reserve(q, GXM_Q_SWAP, sizeof(*c));
	c->hasSrc = sourceRectangle != NULL;
	c->hasDst = destinationRectangle != NULL;
	if (sourceRectangle) c->src = *sourceRectangle;
	if (destinationRectangle) c->dst = *destinationRectangle;
	c->window = overrideWindowHandle;
	issued = q->swapsQueued;
	q->swapsQueued += 1;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
	/* At most one frame in flight on the worker: wait for the previous swap. */
	if ((int32_t) (q->swapsDone - issued) < 0)
	{
		uint64_t t0 = sceKernelGetProcessTimeWide();
		while ((int32_t) (q->swapsDone - issued) < 0)
		{
			if (q->sleeping)
				sceKernelSignalSema(q->wake, 1);
			sceKernelDelayThread(50);
		}
		q->waitUs += sceKernelGetProcessTimeWide() - t0;
	}
	GXM_Q_Report(q);
	GXM_INTERNAL_RunGameThreadHooks();
	if (vita_prof_frame != NULL)
		vita_prof_frame();
}

static void GXMQ_Clear(
	FNA3D_Renderer *driverData,
	FNA3D_ClearOptions options,
	FNA3D_Vec4 *color,
	float depth,
	int32_t stencil
) {
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QClear *c;
	SDL_LockMutex(q->producer);
	c = (GXM_QClear*) GXM_Q_Reserve(q, GXM_Q_CLEAR, sizeof(*c));
	c->options = options;
	if (color != NULL)
		c->color = *color;
	else
		SDL_zero(c->color);
	c->depth = depth;
	c->stencil = stencil;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static GXM_QDraw *GXM_Q_ReserveDraw(GXM_Queue *q, uint32_t op)
{
	MOJOSHADER_gxmShader *v, *p;
	uint32_t floats;
	GXM_QDraw *c;
	MOJOSHADER_gxmGetBoundShaders(&v, &p);
	floats = (uint32_t) MOJOSHADER_gxmUniformSnapshotFloats(v, p);
	c = (GXM_QDraw*) GXM_Q_Reserve(q, op, sizeof(*c) + floats * sizeof(float));
	c->h.vert = v;
	c->h.frag = p;
	c->uniformFloats = floats;
	MOJOSHADER_gxmSnapshotUniforms(v, p, (float*) (c + 1));
	return c;
}

static void GXMQ_DrawIndexedPrimitives(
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
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QDraw *c;
	SDL_LockMutex(q->producer);
	c = GXM_Q_ReserveDraw(q, GXM_Q_DRAW_INDEXED);
	c->type = primitiveType;
	c->baseVertex = baseVertex;
	c->minVertexIndex = minVertexIndex;
	c->numVertices = numVertices;
	c->startIndex = startIndex;
	c->primitiveCount = primitiveCount;
	c->indices = indices;
	c->indexSize = indexElementSize;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXMQ_DrawInstancedPrimitives(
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
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QDraw *c;
	SDL_LockMutex(q->producer);
	c = GXM_Q_ReserveDraw(q, GXM_Q_DRAW_INSTANCED);
	c->type = primitiveType;
	c->baseVertex = baseVertex;
	c->minVertexIndex = minVertexIndex;
	c->numVertices = numVertices;
	c->startIndex = startIndex;
	c->primitiveCount = primitiveCount;
	c->instanceCount = instanceCount;
	c->indices = indices;
	c->indexSize = indexElementSize;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXMQ_DrawPrimitives(
	FNA3D_Renderer *driverData,
	FNA3D_PrimitiveType primitiveType,
	int32_t vertexStart,
	int32_t primitiveCount
) {
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QDraw *c;
	SDL_LockMutex(q->producer);
	c = GXM_Q_ReserveDraw(q, GXM_Q_DRAW);
	c->type = primitiveType;
	c->vertexStart = vertexStart;
	c->primitiveCount = primitiveCount;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXMQ_SetRenderTargets(
	FNA3D_Renderer *driverData,
	FNA3D_RenderTargetBinding *renderTargets,
	int32_t numRenderTargets,
	FNA3D_Renderbuffer *depthStencilBuffer,
	FNA3D_DepthFormat depthFormat,
	uint8_t preserveTargetContents
) {
	GXM_Queue *q = GXM_Q_OF(driverData);
	int32_t n = (renderTargets != NULL && numRenderTargets > 0) ? numRenderTargets : 0;
	GXM_QTargets *c;
	SDL_LockMutex(q->producer);
	c = (GXM_QTargets*) GXM_Q_Reserve(q, GXM_Q_RENDER_TARGETS,
		sizeof(*c) + (uint32_t) n * sizeof(FNA3D_RenderTargetBinding));
	c->count = renderTargets != NULL ? numRenderTargets : 0;
	if (n > 0)
		SDL_memcpy(c + 1, renderTargets, (size_t) n * sizeof(FNA3D_RenderTargetBinding));
	c->depth = depthStencilBuffer;
	c->depthFormat = depthFormat;
	c->preserve = preserveTargetContents;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXMQ_ResolveTarget(FNA3D_Renderer *driverData, FNA3D_RenderTargetBinding *target)
{
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QResolve *c;
	if (target == NULL)
	{
		/* Not something FNA does; keep the original's handling of it. */
		GXM_LOCK(driverData);
		GXM_UNLOCKED_ResolveTarget(driverData, target);
		GXM_UNLOCK(driverData);
		return;
	}
	SDL_LockMutex(q->producer);
	c = (GXM_QResolve*) GXM_Q_Reserve(q, GXM_Q_RESOLVE, sizeof(*c));
	c->target = *target;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXM_Q_Sampler(FNA3D_Renderer *driverData, uint32_t op, int32_t index,
                          FNA3D_Texture *texture, FNA3D_SamplerState *sampler)
{
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QSampler *c;
	SDL_LockMutex(q->producer);
	c = (GXM_QSampler*) GXM_Q_Reserve(q, op, sizeof(*c));
	GXM_Q_Shaders(&c->h);
	c->index = index;
	c->texture = texture;
	c->sampler = *sampler;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXMQ_VerifySampler(FNA3D_Renderer *driverData, int32_t index,
                               FNA3D_Texture *texture, FNA3D_SamplerState *sampler)
{
	GXM_Q_Sampler(driverData, GXM_Q_SAMPLER, index, texture, sampler);
}

static void GXMQ_VerifyVertexSampler(FNA3D_Renderer *driverData, int32_t index,
                                     FNA3D_Texture *texture, FNA3D_SamplerState *sampler)
{
	GXM_Q_Sampler(driverData, GXM_Q_VERTEX_SAMPLER, index, texture, sampler);
}

static void GXMQ_ApplyVertexBufferBindings(
	FNA3D_Renderer *driverData,
	FNA3D_VertexBufferBinding *bindings,
	int32_t numBindings,
	uint8_t bindingsUpdated,
	int32_t baseVertex
) {
	GXM_Queue *q = GXM_Q_OF(driverData);
	uint32_t bytes;
	int32_t i, n = (bindings != NULL && numBindings > 0) ? numBindings : 0;
	GXM_QBindings *c;
	FNA3D_VertexBufferBinding *copy;
	uint8_t *elements;
	bytes = sizeof(*c) + (uint32_t) n * sizeof(FNA3D_VertexBufferBinding);
	for (i = 0; i < n; i += 1)
		bytes += GXM_Q_ALIGN((uint32_t) bindings[i].vertexDeclaration.elementCount * sizeof(FNA3D_VertexElement));
	SDL_LockMutex(q->producer);
	c = (GXM_QBindings*) GXM_Q_Reserve(q, GXM_Q_VERTEX_BINDINGS, bytes);
	GXM_Q_Shaders(&c->h);
	c->count = numBindings;
	c->baseVertex = baseVertex;
	c->updated = bindingsUpdated;
	copy = (FNA3D_VertexBufferBinding*) (c + 1);
	elements = (uint8_t*) (copy + n);
	for (i = 0; i < n; i += 1)
	{
		size_t len = (size_t) bindings[i].vertexDeclaration.elementCount * sizeof(FNA3D_VertexElement);
		copy[i] = bindings[i];
		if (len > 0)
			SDL_memcpy(elements, bindings[i].vertexDeclaration.elements, len);
		copy[i].vertexDeclaration.elements = (FNA3D_VertexElement*) elements;
		elements += GXM_Q_ALIGN((uint32_t) len);
	}
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXM_Q_InvalidatePrograms(GXM_Queue *q)
{
	uint8_t *c;
	SDL_LockMutex(q->producer);
	c = GXM_Q_Reserve(q, GXM_Q_INVALIDATE_PROGRAMS, sizeof(GXM_QHeader));
	GXM_Q_Publish(q, c);
	SDL_UnlockMutex(q->producer);
}

/* GXM_UNLOCKED_ApplyEffect, with the bound-program reset queued instead of
 * done here (the worker owns those fields). Game-thread state only. */
static void GXMQ_ApplyEffect(
	FNA3D_Renderer *driverData,
	FNA3D_Effect *effect,
	uint32_t pass,
	MOJOSHADER_effectStateChanges *stateChanges
) {
	GXM_Renderer *renderer = (GXM_Renderer*) driverData;
	MOJOSHADER_effect *effectData = ((GXM_Effect*) effect)->effect;
	const MOJOSHADER_effectTechnique *technique = effectData->current_technique;
	uint32_t numPasses;
	GXM_Q_InvalidatePrograms(renderer->queue);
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

static void GXMQ_BeginPassRestore(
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

static void GXMQ_EndPassRestore(FNA3D_Renderer *driverData, FNA3D_Effect *effect)
{
	MOJOSHADER_effect *effectData = ((GXM_Effect*) effect)->effect;
	MOJOSHADER_effectEndPass(effectData);
	MOJOSHADER_effectEnd(effectData);
	GXM_Q_InvalidatePrograms(GXM_Q_OF(driverData));
}

#define GXM_Q_STATE(name, op, type, field, argtype) \
	static void GXMQ_##name(FNA3D_Renderer *driverData, argtype *value) \
	{ \
		GXM_Queue *q = GXM_Q_OF(driverData); \
		type *c; \
		SDL_LockMutex(q->producer); \
		c = (type*) GXM_Q_Reserve(q, op, sizeof(*c)); \
		c->field = *value; \
		GXM_Q_Publish(q, (uint8_t*) c); \
		SDL_UnlockMutex(q->producer); \
	}
GXM_Q_STATE(SetViewport, GXM_Q_VIEWPORT, GXM_QViewport, viewport, FNA3D_Viewport)
GXM_Q_STATE(SetScissorRect, GXM_Q_SCISSOR, GXM_QScissor, rect, FNA3D_Rect)
GXM_Q_STATE(SetDepthStencilState, GXM_Q_DEPTH_STENCIL, GXM_QDepthStencil, state, FNA3D_DepthStencilState)
GXM_Q_STATE(ApplyRasterizerState, GXM_Q_RASTERIZER, GXM_QRasterizer, state, FNA3D_RasterizerState)
GXM_Q_STATE(SetBlendState, GXM_Q_BLEND, GXM_QBlend, state, FNA3D_BlendState)
GXM_Q_STATE(SetBlendFactor, GXM_Q_BLEND_FACTOR, GXM_QColor, color, FNA3D_Color)
#undef GXM_Q_STATE

static void GXM_Q_Int(FNA3D_Renderer *driverData, uint32_t op, int32_t value)
{
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QInt *c;
	SDL_LockMutex(q->producer);
	c = (GXM_QInt*) GXM_Q_Reserve(q, op, sizeof(*c));
	c->value = value;
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXMQ_SetReferenceStencil(FNA3D_Renderer *driverData, int32_t ref)
{
	GXM_Q_Int(driverData, GXM_Q_STENCIL_REF, ref);
}

static void GXMQ_SetMultiSampleMask(FNA3D_Renderer *driverData, int32_t mask)
{
	GXM_Q_Int(driverData, GXM_Q_MULTISAMPLE_MASK, mask);
}

static void GXMQ_SetVertexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t elementCount,
	int32_t elementSizeInBytes,
	int32_t vertexStride,
	FNA3D_SetDataOptions options
) {
	GXM_Queue *q = GXM_Q_OF(driverData);
	uint32_t len = (uint32_t) elementCount * (uint32_t) elementSizeInBytes;
	GXM_QData *c;
	if (elementCount < 0 || elementSizeInBytes < 0 || len > GXM_Q_RING / 8)
	{
		GXM_LOCK(driverData);
		GXM_UNLOCKED_SetVertexBufferData(driverData, buffer, offsetInBytes, data,
			elementCount, elementSizeInBytes, vertexStride, options);
		GXM_UNLOCK(driverData);
		return;
	}
	SDL_LockMutex(q->producer);
	c = (GXM_QData*) GXM_Q_Reserve(q, GXM_Q_VERTEX_DATA, sizeof(*c) + len);
	c->buffer = buffer;
	c->offset = offsetInBytes;
	c->elementCount = elementCount;
	c->elementSize = elementSizeInBytes;
	c->stride = vertexStride;
	c->options = options;
	SDL_memcpy(c + 1, data, len);
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

static void GXMQ_SetIndexBufferData(
	FNA3D_Renderer *driverData,
	FNA3D_Buffer *buffer,
	int32_t offsetInBytes,
	void *data,
	int32_t dataLength,
	FNA3D_SetDataOptions options
) {
	GXM_Queue *q = GXM_Q_OF(driverData);
	GXM_QData *c;
	if (dataLength < 0 || (uint32_t) dataLength > GXM_Q_RING / 8)
	{
		GXM_LOCK(driverData);
		GXM_UNLOCKED_SetIndexBufferData(driverData, buffer, offsetInBytes, data, dataLength, options);
		GXM_UNLOCK(driverData);
		return;
	}
	SDL_LockMutex(q->producer);
	c = (GXM_QData*) GXM_Q_Reserve(q, GXM_Q_INDEX_DATA, sizeof(*c) + (uint32_t) dataLength);
	c->buffer = buffer;
	c->offset = offsetInBytes;
	c->length = dataLength;
	c->options = options;
	SDL_memcpy(c + 1, data, (size_t) dataLength);
	GXM_Q_Publish(q, (uint8_t*) c);
	SDL_UnlockMutex(q->producer);
}

/* -------------------------------------- synchronous wrappers for lock-free calls */

static void GXM_GetBlendFactor(FNA3D_Renderer *driverData, FNA3D_Color *blendFactor);
static int32_t GXM_GetMultiSampleMask(FNA3D_Renderer *driverData);
static int32_t GXM_GetReferenceStencil(FNA3D_Renderer *driverData);

static void GXMQ_GetBlendFactor(FNA3D_Renderer *driverData, FNA3D_Color *blendFactor)
{
	GXM_Q_SyncBegin((GXM_Renderer*) driverData);
	GXM_GetBlendFactor(driverData, blendFactor);
	GXM_Q_SyncEnd((GXM_Renderer*) driverData);
}

static int32_t GXMQ_GetMultiSampleMask(FNA3D_Renderer *driverData)
{
	int32_t result;
	GXM_Q_SyncBegin((GXM_Renderer*) driverData);
	result = GXM_GetMultiSampleMask(driverData);
	GXM_Q_SyncEnd((GXM_Renderer*) driverData);
	return result;
}

static int32_t GXMQ_GetReferenceStencil(FNA3D_Renderer *driverData)
{
	int32_t result;
	GXM_Q_SyncBegin((GXM_Renderer*) driverData);
	result = GXM_GetReferenceStencil(driverData);
	GXM_Q_SyncEnd((GXM_Renderer*) driverData);
	return result;
}

/* Entry points the driver leaves without its lock (Celeste uses none of them
 * per frame); with the worker running they still must not overlap it. */
static void GXMQ_ResetBackbuffer(FNA3D_Renderer *driverData, FNA3D_PresentationParameters *presentationParameters)
{
	GXM_Q_SyncBegin((GXM_Renderer*) driverData);
	GXM_ResetBackbuffer(driverData, presentationParameters);
	GXM_Q_SyncEnd((GXM_Renderer*) driverData);
}

static FNA3D_Texture* GXMQ_CreateTexture3D(FNA3D_Renderer *driverData, FNA3D_SurfaceFormat format,
                                           int32_t width, int32_t height, int32_t depth, int32_t levelCount)
{
	FNA3D_Texture *result;
	GXM_Q_SyncBegin((GXM_Renderer*) driverData);
	result = GXM_CreateTexture3D(driverData, format, width, height, depth, levelCount);
	GXM_Q_SyncEnd((GXM_Renderer*) driverData);
	return result;
}

static void GXMQ_SetTextureData3D(FNA3D_Renderer *driverData, FNA3D_Texture *texture, int32_t x, int32_t y,
                                  int32_t z, int32_t w, int32_t h, int32_t d, int32_t level, void *data,
                                  int32_t dataLength)
{
	GXM_Q_SyncBegin((GXM_Renderer*) driverData);
	GXM_SetTextureData3D(driverData, texture, x, y, z, w, h, d, level, data, dataLength);
	GXM_Q_SyncEnd((GXM_Renderer*) driverData);
}

static void GXMQ_GetTextureData3D(FNA3D_Renderer *driverData, FNA3D_Texture *texture, int32_t x, int32_t y,
                                  int32_t z, int32_t w, int32_t h, int32_t d, int32_t level, void *data,
                                  int32_t dataLength)
{
	GXM_Q_SyncBegin((GXM_Renderer*) driverData);
	GXM_GetTextureData3D(driverData, texture, x, y, z, w, h, d, level, data, dataLength);
	GXM_Q_SyncEnd((GXM_Renderer*) driverData);
}

/* Every 2 seconds' worth of swaps: how much reached the worker, how much still
 * ran synchronously, and how busy the worker was. */
static void GXM_Q_Report(GXM_Queue *q)
{
	static uint64_t lastUs;
	static uint32_t frames;
	uint64_t now = sceKernelGetProcessTimeWide();
	frames += 1;
	if (lastUs == 0)
		lastUs = now;
	if (now - lastUs < 2000000)
		return;
	FNA3D_LogInfo("GXM: gxm-thread: per frame %u queued calls, %u synchronous, worker busy %uus, "
	              "game thread waited %uus (%u frames)",
	              (unsigned) (q->asyncCalls / frames), (unsigned) (q->syncCalls / frames),
	              (unsigned) (q->busyUs / frames), (unsigned) (q->waitUs / frames), (unsigned) frames);
	q->asyncCalls = q->syncCalls = 0;
	q->busyUs = q->waitUs = 0;
	frames = 0;
	lastUs = now;
}

/* DestroyDevice: replay what is queued, then stop the worker. */
static void GXM_Q_Stop(GXM_Renderer *renderer)
{
	GXM_Queue *q = renderer->queue;
	if (q == NULL)
		return;
	SDL_LockMutex(q->producer);
	GXM_Q_Drain(q);
	q->stop = 1;
	GXM_Q_Barrier();
	sceKernelSignalSema(q->wake, 1);
	sceKernelWaitThreadEnd(q->thread, NULL, NULL);
	SDL_UnlockMutex(q->producer);
	renderer->queue = NULL;
}
