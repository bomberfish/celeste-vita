/* celeste-vita: MojoShader backend for PS Vita / sceGxm.
 *
 * Mirrors the role mojoshader_opengl.c and mojoshader_metal.c play for their
 * respective drivers: it owns shader compilation, the uniform register files
 * that MojoShader's effect layer writes into, and the currently bound shader
 * pair. FNA3D_Driver_GXM.c plugs these functions into a
 * MOJOSHADER_effectShaderContext.
 *
 * Compilation path for one shader:
 *   DX9 bytecode -> MOJOSHADER_parse(profile "hlsl") -> GXM_TranslateToCg
 *   -> SceShaccCg (via vitaShaRK) -> sceGxmShaderPatcherRegisterProgram
 *
 * Compiling Cg on-device is slow (tens of ms per shader), so every result is
 * cached on disk keyed by a hash of the input bytecode. First launch pays for
 * the ~93 shaders in Celeste; later launches load the cache.
 */
#ifndef MOJOSHADER_GXM_H
#define MOJOSHADER_GXM_H

#include <psp2/gxm.h>
#include "mojoshader.h"

typedef struct MOJOSHADER_gxmShader MOJOSHADER_gxmShader;
typedef struct MOJOSHADER_gxmContext MOJOSHADER_gxmContext;

/* `shaderCacheDir` is created if absent; pass NULL to disable caching.
 * `shaccCgPath` is the location of libshacccg.suprx (the runtime Cg compiler,
 * which the user must have installed); NULL uses ur0:/data/libshacccg.suprx. */
MOJOSHADER_gxmContext *MOJOSHADER_gxmCreateContext(
	SceGxmShaderPatcher *patcher,
	const char *shaderCacheDir,
	const char *shaccCgPath
);
void MOJOSHADER_gxmDestroyContext(MOJOSHADER_gxmContext *ctx);
void MOJOSHADER_gxmMakeContextCurrent(MOJOSHADER_gxmContext *ctx);

/* --- MOJOSHADER_effectShaderContext entry points --- */

void *MOJOSHADER_gxmCompileShader(
	const char *mainfn,
	const unsigned char *tokenbuf,
	const unsigned int bufsize,
	const MOJOSHADER_swizzle *swiz,
	const unsigned int swizcount,
	const MOJOSHADER_samplerMap *smap,
	const unsigned int smapcount
);
void MOJOSHADER_gxmShaderAddRef(MOJOSHADER_gxmShader *shader);
void MOJOSHADER_gxmDeleteShader(MOJOSHADER_gxmShader *shader);
MOJOSHADER_parseData *MOJOSHADER_gxmGetShaderParseData(MOJOSHADER_gxmShader *shader);
void MOJOSHADER_gxmBindShaders(MOJOSHADER_gxmShader *v, MOJOSHADER_gxmShader *p);
void MOJOSHADER_gxmGetBoundShaders(MOJOSHADER_gxmShader **v, MOJOSHADER_gxmShader **p);
void MOJOSHADER_gxmMapUniformBufferMemory(
	float **vsf, int **vsi, unsigned char **vsb,
	float **psf, int **psi, unsigned char **psb
);
void MOJOSHADER_gxmUnmapUniformBufferMemory(void);
const char *MOJOSHADER_gxmGetError(void);

/* --- driver-facing accessors --- */

/* The patcher id and program of a compiled shader, for building the
 * vertex/fragment program variants the pipeline cache keys on. */
SceGxmShaderPatcherId MOJOSHADER_gxmGetPatcherId(MOJOSHADER_gxmShader *shader);
const SceGxmProgram *MOJOSHADER_gxmGetProgram(MOJOSHADER_gxmShader *shader);

/* GXM binds vertex attributes by shader register index, so a vertex element's
 * (usage, index) pair has to be resolved through MojoShader's attribute list
 * and then through the compiled program's parameters.
 * Returns -1 when the shader does not consume that attribute. */
int MOJOSHADER_gxmGetVertexAttribRegister(
	MOJOSHADER_gxmShader *shader,
	MOJOSHADER_usage usage,
	int index
);

/* Texture unit a given sampler index resolves to, or -1. */
int MOJOSHADER_gxmGetSamplerRegister(MOJOSHADER_gxmShader *shader, int samplerIndex);

/* Pushes the staged uniform values of the bound shaders into GXM's default
 * uniform buffers. Must be called inside a scene, before the draw. */
void MOJOSHADER_gxmUploadUniforms(SceGxmContext *gxm);

/* Compiles hand-written Cg source. The driver needs this for its internal
 * clear shaders, which have no DX9 bytecode to translate from. Results are
 * cached on disk alongside the translated ones. Caller frees with free(). */
SceGxmProgram *MOJOSHADER_gxmCompileCgSource(
	const char *source,
	int isVertex,
	uint32_t *outSize
);

/* Bring-up helper: compiles a ladder of trivial shaders through the context's
 * own compiler session and logs which ones SceShaccCg accepts. Use it when
 * shader compilation fails for reasons the error text does not explain -- if
 * even a passthrough vertex shader is rejected, the problem is the compiler
 * setup, not the shader. Runs inside the existing session, so it neither
 * re-initialises nor shuts down the compiler. */
void MOJOSHADER_gxmProbeCompiler(void);

/* True once at least one shader had to be compiled rather than loaded from
 * cache, so the caller can report the one-time cost to the player. */
int MOJOSHADER_gxmCompiledThisRun(void);

/* gxm-thread.txt: per-draw uniform snapshots (see mojoshader_gxm.c). */
size_t MOJOSHADER_gxmUniformSnapshotFloats(MOJOSHADER_gxmShader *v, MOJOSHADER_gxmShader *p);
void MOJOSHADER_gxmSnapshotUniforms(MOJOSHADER_gxmShader *v, MOJOSHADER_gxmShader *p, float *dst);
void MOJOSHADER_gxmUploadUniformSnapshot(SceGxmContext *gxm, MOJOSHADER_gxmShader *v,
                                         MOJOSHADER_gxmShader *p, const float *src);

#endif /* MOJOSHADER_GXM_H */
