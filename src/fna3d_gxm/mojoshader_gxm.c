#include "mojoshader_gxm.h"
#include "gxm_cg_translate.h"

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <vitashark.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Defined in FNA3D.c, part of the same library. Declared here rather than by
 * including FNA3D_Driver.h, which would drag the whole device vtable in. */
extern void FNA3D_LogInfo(const char *fmt, ...);
extern void FNA3D_LogWarn(const char *fmt, ...);
extern void FNA3D_LogError(const char *fmt, ...);

/* MojoShader's shader model 3 register file limits. The effect layer indexes
 * these by raw register number, so they must be addressable in full even
 * though any one shader touches a handful. */
#define MAX_REG_FILE_F 8192
#define MAX_REG_FILE_I 2047
#define MAX_REG_FILE_B 2047

#define SHADER_CACHE_MAGIC   0x58475643 /* 'CVGX' */
#define SHADER_CACHE_VERSION 2

typedef struct AttribBinding
{
	MOJOSHADER_usage usage;
	int index;
	int reg;         /* GXM vertex attribute register index */
} AttribBinding;

struct MOJOSHADER_gxmShader
{
	const MOJOSHADER_parseData *parseData;
	uint32_t refcount;

	SceGxmProgram *program;      /* malloc'd by vitaShaRK or the cache loader */
	uint32_t programSize;
	SceGxmShaderPatcherId patcherId;

	/* Uniform reflection. Cg declares up to three packed arrays. */
	const SceGxmProgramParameter *paramFloat4;
	const SceGxmProgramParameter *paramInt4;
	const SceGxmProgramParameter *paramBool;
	int float4Count, int4Count, boolCount;

	/* Packed staging buffers, in the order the Cg arrays expect. */
	float *packedFloat;
	float *packedInt;    /* GXM has no integer uniform upload; see upload path */
	float *packedBool;

	AttribBinding *attribs;
	int attribCount;

	int samplerRegs[16];
	int samplerCount;
};

/* A shader whose refcount hit zero, held until device teardown.
 *
 * The driver's vertex/fragment program caches key on the patcher id and hold
 * SceGxmVertexProgram/SceGxmFragmentProgram objects created from the registered
 * program. Unregistering and freeing at delete time would leave those cache
 * entries pointing at a released registration and a freed SceGxmProgram, and
 * would also let a later registration reuse the id and collide with the stale
 * cache key. Retiring instead keeps ids unique for the device's lifetime and
 * lets GXM_DestroyDevice, which already releases the cached programs first,
 * reclaim everything in the correct order.
 *
 * Bounded in practice: Celeste's effect set is fixed, so this holds at most the
 * ~93 shader blobs that are resident anyway. */
typedef struct RetiredProgram
{
	SceGxmShaderPatcherId patcherId;
	SceGxmProgram *program;
	struct RetiredProgram *next;
} RetiredProgram;

struct MOJOSHADER_gxmContext
{
	SceGxmShaderPatcher *patcher;
	RetiredProgram *retiredPrograms;
	char cacheDir[128];
	char shaccPath[128];
	int cacheEnabled;
	int sharkReady;
	int compiledThisRun;
	int shaderOpt;             /* 0 default, 1 O3, 2 fragment precision, 3 fragment Ofast */

	MOJOSHADER_gxmShader *vertexShader;
	MOJOSHADER_gxmShader *pixelShader;

	float *vs_reg_file_f;
	int   *vs_reg_file_i;
	uint8_t *vs_reg_file_b;
	float *ps_reg_file_f;
	int   *ps_reg_file_i;
	uint8_t *ps_reg_file_b;

	char error[512];
};

static MOJOSHADER_gxmContext *ctx = NULL;

static void set_error(const char *fmt, const char *a, const char *b)
{
	if (!ctx) return;
	snprintf(ctx->error, sizeof(ctx->error), fmt, a ? a : "", b ? b : "");
}

/* Creates every missing component of a path. Returns 0 on success.
 * The drive prefix ("ux0:") must be kept intact: it is not a directory. */
static int mkdir_p(const char *path)
{
	char partial[192];
	size_t i;
	const char *start;

	snprintf(partial, sizeof(partial), "%s", path);

	start = strchr(partial, ':');
	i = start ? (size_t) (start - partial) + 1 : 0;
	/* Skip any separator immediately after the drive. */
	while (partial[i] == '/') i += 1;

	for (; partial[i] != '\0'; i += 1)
	{
		if (partial[i] != '/') continue;
		partial[i] = '\0';
		sceIoMkdir(partial, 0777);   /* an existing directory is not an error */
		partial[i] = '/';
	}
	sceIoMkdir(partial, 0777);

	/* Verify rather than trusting the return codes, which differ between
	 * "already exists" and real failures across firmware versions. */
	{
		SceIoStat st;
		memset(&st, 0, sizeof(st));
		return (sceIoGetstat(path, &st) >= 0) ? 0 : -1;
	}
}

/* ---------------------------------------------------------------- caching */

static uint32_t fnv1a(const void *data, size_t len, uint32_t seed)
{
	const uint8_t *p = (const uint8_t *) data;
	uint32_t hash = seed;
	size_t i;
	for (i = 0; i < len; i += 1)
	{
		hash ^= p[i];
		hash *= 16777619u;
	}
	return hash;
}

/* Keep compiler experiments in separate cache entries. Removing the marker
 * restores the existing default cache byte-for-byte; a warm cache must never
 * silently turn an optimized-shader measurement back into the control. */
static uint32_t compiler_hash(uint32_t hash)
{
	const char *key;
	if (ctx->shaderOpt == 0) return hash;
	key = ctx->shaderOpt == 3 ? "compiler-O3-fragment-Ofast-fastint-v1" :
	      ctx->shaderOpt == 1 ? "compiler-O3-v1" : "compiler-O3-fragment-fastprecision-v1";
	return fnv1a(key, strlen(key), hash);
}

static SceGxmProgram *compile_cg(const char *source, uint32_t *size, shark_type type)
{
	int relaxedFragment = ctx->shaderOpt >= 2 && type == SHARK_FRAGMENT_SHADER;
	int aggressiveFragment = ctx->shaderOpt == 3 && type == SHARK_FRAGMENT_SHADER;
	/* Keep vertex math at the existing O3 settings in every experimental mode. */
	return shark_compile_shader_extended(source, size, type,
		aggressiveFragment ? SHARK_OPT_UNSAFE :
		ctx->shaderOpt ? SHARK_OPT_FAST : SHARK_OPT_DEFAULT,
		relaxedFragment, relaxedFragment, aggressiveFragment);
}

static void cache_path(char *out, size_t outLen, uint32_t hash)
{
	snprintf(out, outLen, "%s/%08x.gxp", ctx->cacheDir, (unsigned int) hash);
}

/* Writes the Cg that SceShaccCg refused, next to the shader cache. Reading the
 * compiler's line numbers against the actual source it saw beats guessing. */
static void dump_failed_cg(const char *source, const char *label)
{
	char path[224];
	SceUID fd;

	if (!ctx->cacheEnabled) return;

	snprintf(path, sizeof(path), "%s/failed-%s.cg", ctx->cacheDir,
	         label ? label : "shader");
	fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
	if (fd < 0) return;
	sceIoWrite(fd, source, strlen(source));
	sceIoClose(fd);
	FNA3D_LogError("GXM: the rejected Cg was written to %s", path);
}

static SceGxmProgram *cache_load(uint32_t hash, uint32_t *outSize)
{
	char path[192];
	SceUID fd;
	uint32_t header[4];
	SceGxmProgram *program;

	if (!ctx->cacheEnabled) return NULL;

	cache_path(path, sizeof(path), hash);
	fd = sceIoOpen(path, SCE_O_RDONLY, 0777);
	if (fd < 0) return NULL;

	if (sceIoRead(fd, header, sizeof(header)) != (int) sizeof(header) ||
	    header[0] != SHADER_CACHE_MAGIC ||
	    header[1] != SHADER_CACHE_VERSION ||
	    header[2] == 0 || header[2] > (16 * 1024 * 1024))
	{
		sceIoClose(fd);
		return NULL;
	}

	program = (SceGxmProgram *) malloc(header[2]);
	if (!program) { sceIoClose(fd); return NULL; }

	if (sceIoRead(fd, program, header[2]) != (int) header[2])
	{
		free(program);
		sceIoClose(fd);
		return NULL;
	}
	sceIoClose(fd);
	*outSize = header[2];
	return program;
}

static void cache_store(uint32_t hash, const SceGxmProgram *program, uint32_t size)
{
	char path[192];
	SceUID fd;
	uint32_t header[4];

	if (!ctx->cacheEnabled) return;

	cache_path(path, sizeof(path), hash);
	fd = sceIoOpen(path, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0777);
	if (fd < 0) return;

	header[0] = SHADER_CACHE_MAGIC;
	header[1] = SHADER_CACHE_VERSION;
	header[2] = size;
	header[3] = hash;
	sceIoWrite(fd, header, sizeof(header));
	sceIoWrite(fd, program, size);
	sceIoClose(fd);
}

/* -------------------------------------------------------------- reflection */

/* Counts how many packed slots each uniform array needs, matching the
 * "pack these down" scheme MojoShader's HLSL emitter uses: slots are assigned
 * in encounter order per register type, skipping literal constants. */
static void count_uniform_slots(const MOJOSHADER_parseData *pd,
                                int *f4, int *i4, int *b)
{
	int i;
	*f4 = *i4 = *b = 0;
	for (i = 0; i < pd->uniform_count; i += 1)
	{
		int slots = pd->uniforms[i].array_count ? pd->uniforms[i].array_count : 1;
		if (pd->uniforms[i].constant) continue;
		switch (pd->uniforms[i].type)
		{
		case MOJOSHADER_UNIFORM_FLOAT: *f4 += slots; break;
		case MOJOSHADER_UNIFORM_INT:   *i4 += slots; break;
		case MOJOSHADER_UNIFORM_BOOL:  *b  += slots; break;
		default: break;
		}
	}
}

static int resolve_reflection(MOJOSHADER_gxmShader *shader)
{
	const MOJOSHADER_parseData *pd = shader->parseData;
	char name[80];
	int i;

	count_uniform_slots(pd, &shader->float4Count, &shader->int4Count, &shader->boolCount);

	if (shader->float4Count)
	{
		shader->paramFloat4 = sceGxmProgramFindParameterByName(shader->program, "uniforms_float4");
		shader->packedFloat = (float *) calloc((size_t) shader->float4Count * 4, sizeof(float));
		if (!shader->paramFloat4 || !shader->packedFloat)
		{
			set_error("shader '%s': could not bind uniforms_float4%s", pd->mainfn, "");
			return 0;
		}
	}
	if (shader->int4Count)
	{
		shader->paramInt4 = sceGxmProgramFindParameterByName(shader->program, "uniforms_int4");
		shader->packedInt = (float *) calloc((size_t) shader->int4Count * 4, sizeof(float));
		if (!shader->paramInt4 || !shader->packedInt)
		{
			set_error("shader '%s': could not bind uniforms_int4%s", pd->mainfn, "");
			return 0;
		}
	}
	if (shader->boolCount)
	{
		shader->paramBool = sceGxmProgramFindParameterByName(shader->program, "uniforms_bool");
		shader->packedBool = (float *) calloc((size_t) shader->boolCount, sizeof(float));
		if (!shader->paramBool || !shader->packedBool)
		{
			set_error("shader '%s': could not bind uniforms_bool%s", pd->mainfn, "");
			return 0;
		}
	}

	/* Vertex attribute registers. The translator names inputs in_<attr>. */
	if (pd->shader_type == MOJOSHADER_TYPE_VERTEX && pd->attribute_count > 0)
	{
		shader->attribs = (AttribBinding *) calloc(
			(size_t) pd->attribute_count, sizeof(AttribBinding)
		);
		if (!shader->attribs) return 0;
		for (i = 0; i < pd->attribute_count; i += 1)
		{
			const SceGxmProgramParameter *param;
			snprintf(name, sizeof(name), "in_%s", pd->attributes[i].name);
			param = sceGxmProgramFindParameterByName(shader->program, name);
			shader->attribs[i].usage = pd->attributes[i].usage;
			shader->attribs[i].index = pd->attributes[i].index;
			/* An attribute the Cg compiler optimised away has no parameter;
			 * that is legal, the driver simply will not bind a stream to it. */
			shader->attribs[i].reg = param
				? (int) sceGxmProgramParameterGetResourceIndex(param)
				: -1;
		}
		shader->attribCount = pd->attribute_count;
	}

	/* Sampler texture units. */
	shader->samplerCount = pd->sampler_count > 16 ? 16 : pd->sampler_count;
	for (i = 0; i < shader->samplerCount; i += 1)
	{
		const SceGxmProgramParameter *param =
			sceGxmProgramFindParameterByName(shader->program, pd->samplers[i].name);
		shader->samplerRegs[i] = param
			? (int) sceGxmProgramParameterGetResourceIndex(param)
			: -1;
	}
	return 1;
}

/* -------------------------------------------------------------- compilation */

/* Where libshacccg.suprx is found in practice. ur0:data is the canonical
 * location, but ShaRKF00D -- the tool most people use to extract it -- leaves
 * it at the memory-card root, and plenty of guides say ux0:data. Trying all
 * three removes an entire class of "black screen, file in the wrong place"
 * failures, at the cost of two extra failed loads on a broken install. */
static const char *SHACCCG_SEARCH_PATHS[] = {
	"ur0:/data/libshacccg.suprx",
	"ux0:/data/libshacccg.suprx",
	"ux0:/libshacccg.suprx",
	NULL
};

/* Without this, a rejected shader reports only "SceShaccCg rejected the
 * translated Cg" and the compiler's actual complaint -- the only thing that
 * says WHY -- is discarded. */
static void shark_log_forward(const char *msg, shark_log_level level, int line)
{
	switch (level)
	{
	case SHARK_LOG_ERROR:
		FNA3D_LogError("Cg[%d]: %s", line, msg ? msg : "");
		break;
	case SHARK_LOG_WARNING:
		FNA3D_LogWarn("Cg[%d]: %s", line, msg ? msg : "");
		break;
	default:
		FNA3D_LogInfo("Cg[%d]: %s", line, msg ? msg : "");
		break;
	}
}

static int ensure_shark(void)
{
	int i;

	if (ctx->sharkReady) return 1;

	/* vitaShaRK does not install allocators of its own, and SceShaccCg fails
	 * its first internal allocation without them -- which presents as
	 * "fatal internal error" with line -1 on EVERY shader, including a trivial
	 * passthrough, and says nothing about the source. This must happen before
	 * shark_init. (vitaGL's start_shader_compiler() does the same thing; that
	 * is where this was finally traced from.) */
	shark_set_allocators(malloc, free);

	/* An explicitly configured path wins outright: if the caller named a file,
	 * silently using a different one would be worse than failing. */
	if (ctx->shaccPath[0] != '\0')
	{
		if (shark_init(ctx->shaccPath) >= 0)
		{
			shark_install_log_cb(shark_log_forward);
			shark_set_warnings_level(SHARK_WARN_MEDIUM);
			ctx->sharkReady = 1;
			FNA3D_LogInfo("GXM: Cg compiler loaded from %s", ctx->shaccPath);
			return 1;
		}
	}

	for (i = 0; SHACCCG_SEARCH_PATHS[i] != NULL; i += 1)
	{
		if (strcmp(SHACCCG_SEARCH_PATHS[i], ctx->shaccPath) == 0)
		{
			continue; /* already tried above */
		}
		if (shark_init(SHACCCG_SEARCH_PATHS[i]) >= 0)
		{
			shark_install_log_cb(shark_log_forward);
			shark_set_warnings_level(SHARK_WARN_MEDIUM);
			ctx->sharkReady = 1;
			snprintf(ctx->shaccPath, sizeof(ctx->shaccPath), "%s",
			         SHACCCG_SEARCH_PATHS[i]);
			FNA3D_LogInfo("GXM: Cg compiler loaded from %s",
			              SHACCCG_SEARCH_PATHS[i]);
			return 1;
		}
	}

	set_error(
		"could not start the runtime Cg compiler. libshacccg.suprx was not "
		"loadable from ur0:/data/, ux0:/data/ or ux0:/ -- extract it with "
		"ShaRKF00D and place it in one of those.%s%s",
		"", ""
	);
	return 0;
}

void *MOJOSHADER_gxmCompileShader(
	const char *mainfn,
	const unsigned char *tokenbuf,
	const unsigned int bufsize,
	const MOJOSHADER_swizzle *swiz,
	const unsigned int swizcount,
	const MOJOSHADER_samplerMap *smap,
	const unsigned int smapcount
) {
	MOJOSHADER_gxmShader *shader;
	const MOJOSHADER_parseData *pd;
	GXM_CgSampler samplers[16];
	char translateErr[256];
	char *cg = NULL;
	uint32_t hash;
	int isVertex, i;

	if (!ctx) return NULL;

	pd = MOJOSHADER_parse(
		MOJOSHADER_PROFILE_HLSL, mainfn, tokenbuf, bufsize,
		swiz, swizcount, smap, smapcount, NULL, NULL, NULL
	);
	if (!pd) { set_error("MojoShader returned no parse data%s%s", "", ""); return NULL; }
	if (pd->error_count > 0)
	{
		set_error("MojoShader: %s%s", pd->errors[0].error, "");
		MOJOSHADER_freeParseData(pd);
		return NULL;
	}

	shader = (MOJOSHADER_gxmShader *) calloc(1, sizeof(MOJOSHADER_gxmShader));
	if (!shader) { MOJOSHADER_freeParseData(pd); return NULL; }
	shader->parseData = pd;
	shader->refcount = 1;

	isVertex = (pd->shader_type == MOJOSHADER_TYPE_VERTEX);

	/* The cache key covers the bytecode and the entry point, plus a version so
	 * a translator change invalidates every stale entry. */
	hash = fnv1a(tokenbuf, bufsize, 2166136261u);
	hash = fnv1a(mainfn, strlen(mainfn), hash);
	{
		const uint32_t version = SHADER_CACHE_VERSION;
		hash = fnv1a(&version, sizeof(version), hash);
	}

	hash = compiler_hash(hash);
	shader->program = cache_load(hash, &shader->programSize);

	if (!shader->program)
	{
		for (i = 0; i < pd->sampler_count && i < 16; i += 1)
		{
			samplers[i].name = pd->samplers[i].name;
			switch (pd->samplers[i].type)
			{
			case MOJOSHADER_SAMPLER_CUBE:   samplers[i].type = GXM_CG_SAMPLER_CUBE; break;
			case MOJOSHADER_SAMPLER_VOLUME: samplers[i].type = GXM_CG_SAMPLER_VOLUME; break;
			default:                        samplers[i].type = GXM_CG_SAMPLER_2D; break;
			}
		}

		cg = GXM_TranslateToCg(
			pd->output, isVertex, samplers,
			pd->sampler_count > 16 ? 16 : pd->sampler_count,
			translateErr, sizeof(translateErr)
		);
		if (!cg)
		{
			set_error("shader '%s': Cg translation failed: %s", mainfn, translateErr);
			goto failed;
		}

		if (!ensure_shark()) { free(cg); goto failed; }

		{
			/* vitaShaRK's `size` argument is IN/OUT and the header does not say so: on the
 * way in it must hold the SOURCE length, and on the way out it receives the
 * compiled program size. Passing 0 hands SceShaccCg a zero-length source, which
 * it reports as "fatal internal error" at line -1 for every shader regardless
 * of content -- indistinguishable from a broken compiler. vitaGL sets it to
 * strlen(src) at every call site; that is how this was found. */
			/* The buffer shark returns belongs to shark: shark_clear_output()
			 * frees it. So take a copy and never free the original. Getting
			 * this wrong is a use-after-free that survives long enough to
			 * look like a shader bug. */
			SceGxmProgram *compiled;
			shader->programSize = (uint32_t) strlen(cg);
			compiled = compile_cg(
				cg, &shader->programSize,
				isVertex ? SHARK_VERTEX_SHADER : SHARK_FRAGMENT_SHADER
			);
			if (compiled != NULL && shader->programSize > 0)
			{
				shader->program = (SceGxmProgram *) malloc(shader->programSize);
				if (shader->program != NULL)
				{
					memcpy(shader->program, compiled, shader->programSize);
				}
			}
			shark_clear_output();
		}

		/* cg is freed on both paths below, but only after dump_failed_cg has
		 * had a chance to read it. */
		if (!shader->program)
		{
			set_error("shader '%s': SceShaccCg rejected the translated Cg%s", mainfn, "");
			dump_failed_cg(cg, mainfn);
			free(cg);
			goto failed;
		}
		free(cg);

		ctx->compiledThisRun = 1;
		cache_store(hash, shader->program, shader->programSize);
	}

	if (sceGxmShaderPatcherRegisterProgram(
		ctx->patcher, shader->program, &shader->patcherId) < 0)
	{
		set_error("shader '%s': sceGxmShaderPatcherRegisterProgram failed%s", mainfn, "");
		goto failed;
	}

	if (!resolve_reflection(shader)) goto failed;

	return shader;

failed:
	if (shader->program) free(shader->program);
	free(shader->attribs);
	free(shader->packedFloat);
	free(shader->packedInt);
	free(shader->packedBool);
	MOJOSHADER_freeParseData(shader->parseData);
	free(shader);
	return NULL;
}

void MOJOSHADER_gxmProbeCompiler(void)
{
	/* Deliberately minimal shaders: if these fail, nothing about the source is
	 * at fault. Ordered so the simplest possible case is first. */
	static const struct { const char *name; int isVertex; const char *src; } cases[] = {
		{ "vs passthrough", 1,
		  "void main(float4 aPos : POSITION, out float4 vPos : POSITION)\n"
		  "{ vPos = aPos; }\n" },
		{ "fs constant, no inputs", 0,
		  "float4 main() : COLOR { return float4(1.0, 0.0, 0.0, 1.0); }\n" },
		{ "fs one varying in", 0,
		  "float4 main(float4 vColor : COLOR0) : COLOR { return vColor; }\n" },
		{ "fs out-param form", 0,
		  "void main(float4 vColor : COLOR0, out float4 oColor : COLOR)\n"
		  "{ oColor = vColor; }\n" },
		{ "vs float2 in + uniforms", 1,
		  "uniform float4 uColor;\n"
		  "void main(float2 aPos : POSITION, out float4 vPos : POSITION,\n"
		  "          out float4 vCol : COLOR0)\n"
		  "{ vPos = float4(aPos.x, aPos.y, 0.0, 1.0); vCol = uColor; }\n" },
	};
	unsigned int i;

	if (!ctx) return;

	FNA3D_LogInfo("GXM: --- Cg compiler probe ---");
	if (!ensure_shark())
	{
		FNA3D_LogError("GXM: probe: %s", ctx->error);
		return;
	}

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i += 1)
	{
		uint32_t size = (uint32_t) strlen(cases[i].src);  /* in/out, see above */
		SceGxmProgram *compiled = compile_cg(
			cases[i].src, &size,
			cases[i].isVertex ? SHARK_VERTEX_SHADER : SHARK_FRAGMENT_SHADER
		);
		FNA3D_LogInfo("GXM: probe %-26s %s (%u bytes)",
		              cases[i].name,
		              compiled ? "COMPILED" : "REJECTED",
		              (unsigned int) size);
		/* shark owns the buffer; clear_output releases it. Never free it here. */
		shark_clear_output();
	}
	FNA3D_LogInfo("GXM: --- end probe ---");
}

SceGxmProgram *MOJOSHADER_gxmCompileCgSource(
	const char *source,
	int isVertex,
	uint32_t *outSize
) {
	SceGxmProgram *program;
	uint32_t hash;

	if (!ctx) return NULL;

	hash = fnv1a(source, strlen(source), 2166136261u);
	hash = fnv1a(isVertex ? "vs" : "fs", 2, hash);
	hash = compiler_hash(hash);

	program = cache_load(hash, outSize);
	if (program) return program;

	if (!ensure_shark()) return NULL;

	{
		/* Same ownership rule as above: copy before shark_clear_output(). */
		SceGxmProgram *compiled;
		*outSize = (uint32_t) strlen(source);   /* in: source length, out: program size */
		compiled = compile_cg(
			source, outSize,
			isVertex ? SHARK_VERTEX_SHADER : SHARK_FRAGMENT_SHADER
		);
		program = NULL;
		if (compiled != NULL && *outSize > 0)
		{
			program = (SceGxmProgram *) malloc(*outSize);
			if (program != NULL)
			{
				memcpy(program, compiled, *outSize);
			}
		}
		shark_clear_output();
	}
	if (!program)
	{
		set_error("SceShaccCg rejected an internal %s shader",
		          isVertex ? "vertex" : "fragment", "");
		dump_failed_cg(source, isVertex ? "clear-vertex" : "clear-fragment");
		return NULL;
	}
	ctx->compiledThisRun = 1;
	cache_store(hash, program, *outSize);
	return program;
}

void MOJOSHADER_gxmShaderAddRef(MOJOSHADER_gxmShader *shader)
{
	if (shader) shader->refcount += 1;
}

void MOJOSHADER_gxmDeleteShader(MOJOSHADER_gxmShader *shader)
{
	if (!shader) return;
	shader->refcount -= 1;
	if (shader->refcount > 0) return;

	if (ctx && ctx->vertexShader == shader) ctx->vertexShader = NULL;
	if (ctx && ctx->pixelShader == shader) ctx->pixelShader = NULL;

	if (ctx)
	{
		RetiredProgram *retired = (RetiredProgram *) malloc(sizeof(RetiredProgram));
		if (retired)
		{
			retired->patcherId = shader->patcherId;
			retired->program = shader->program;
			retired->next = ctx->retiredPrograms;
			ctx->retiredPrograms = retired;
			shader->program = NULL; /* reclaimed at teardown, not here */
		}
		/* If the bookkeeping allocation failed, leaking is still preferable to
		 * freeing memory the program caches are pointing at. */
		else
		{
			shader->program = NULL;
		}
	}
	free(shader->program);
	free(shader->attribs);
	free(shader->packedFloat);
	free(shader->packedInt);
	free(shader->packedBool);
	MOJOSHADER_freeParseData(shader->parseData);
	free(shader);
}

MOJOSHADER_parseData *MOJOSHADER_gxmGetShaderParseData(MOJOSHADER_gxmShader *shader)
{
	return shader ? (MOJOSHADER_parseData *) shader->parseData : NULL;
}

void MOJOSHADER_gxmBindShaders(MOJOSHADER_gxmShader *v, MOJOSHADER_gxmShader *p)
{
	if (!ctx) return;
	ctx->vertexShader = v;
	ctx->pixelShader = p;
}

void MOJOSHADER_gxmGetBoundShaders(MOJOSHADER_gxmShader **v, MOJOSHADER_gxmShader **p)
{
	if (!ctx) { *v = NULL; *p = NULL; return; }
	*v = ctx->vertexShader;
	*p = ctx->pixelShader;
}

void MOJOSHADER_gxmMapUniformBufferMemory(
	float **vsf, int **vsi, unsigned char **vsb,
	float **psf, int **psi, unsigned char **psb
) {
	*vsf = ctx->vs_reg_file_f;
	*vsi = ctx->vs_reg_file_i;
	*vsb = ctx->vs_reg_file_b;
	*psf = ctx->ps_reg_file_f;
	*psi = ctx->ps_reg_file_i;
	*psb = ctx->ps_reg_file_b;
}

/* Packs the register file down into the layout the compiled Cg expects.
 * Despite the name this is where uniform values actually get staged, matching
 * the contract MojoShader's other backends follow. */
static void pack_uniforms(MOJOSHADER_gxmShader *shader,
                          const float *regF, const int *regI, const uint8_t *regB)
{
	const MOJOSHADER_parseData *pd;
	int i, fOff = 0, iOff = 0, bOff = 0;

	if (!shader || !shader->parseData) return;
	pd = shader->parseData;

	for (i = 0; i < pd->uniform_count; i += 1)
	{
		int idx = pd->uniforms[i].index;
		int slots = pd->uniforms[i].array_count ? pd->uniforms[i].array_count : 1;
		int j;

		if (pd->uniforms[i].constant) continue;

		switch (pd->uniforms[i].type)
		{
		case MOJOSHADER_UNIFORM_FLOAT:
			if (shader->packedFloat && (fOff + slots) <= shader->float4Count)
				memcpy(shader->packedFloat + (fOff * 4), regF + (idx * 4),
				       (size_t) slots * 4 * sizeof(float));
			fOff += slots;
			break;
		case MOJOSHADER_UNIFORM_INT:
			/* GXM only uploads float components, and Cg lowers integer
			 * uniforms onto float registers, so convert on the way out. */
			if (shader->packedInt && (iOff + slots) <= shader->int4Count)
				for (j = 0; j < slots * 4; j += 1)
					shader->packedInt[(iOff * 4) + j] = (float) regI[(idx * 4) + j];
			iOff += slots;
			break;
		case MOJOSHADER_UNIFORM_BOOL:
			if (shader->packedBool && (bOff + slots) <= shader->boolCount)
				for (j = 0; j < slots; j += 1)
					shader->packedBool[bOff + j] = regB[idx + j] ? 1.0f : 0.0f;
			bOff += slots;
			break;
		default:
			break;
		}
	}
}

void MOJOSHADER_gxmUnmapUniformBufferMemory(void)
{
	if (!ctx) return;
	pack_uniforms(ctx->vertexShader, ctx->vs_reg_file_f, ctx->vs_reg_file_i, ctx->vs_reg_file_b);
	pack_uniforms(ctx->pixelShader, ctx->ps_reg_file_f, ctx->ps_reg_file_i, ctx->ps_reg_file_b);
}

void MOJOSHADER_gxmUploadUniforms(SceGxmContext *gxm)
{
	void *buffer;

	if (!ctx) return;

	if (ctx->vertexShader &&
	    (ctx->vertexShader->float4Count || ctx->vertexShader->int4Count ||
	     ctx->vertexShader->boolCount))
	{
		if (sceGxmReserveVertexDefaultUniformBuffer(gxm, &buffer) == 0)
		{
			MOJOSHADER_gxmShader *s = ctx->vertexShader;
			if (s->paramFloat4)
				sceGxmSetUniformDataF(buffer, s->paramFloat4, 0,
				                      (unsigned int) s->float4Count * 4, s->packedFloat);
			if (s->paramInt4)
				sceGxmSetUniformDataF(buffer, s->paramInt4, 0,
				                      (unsigned int) s->int4Count * 4, s->packedInt);
			if (s->paramBool)
				sceGxmSetUniformDataF(buffer, s->paramBool, 0,
				                      (unsigned int) s->boolCount, s->packedBool);
		}
	}

	if (ctx->pixelShader &&
	    (ctx->pixelShader->float4Count || ctx->pixelShader->int4Count ||
	     ctx->pixelShader->boolCount))
	{
		if (sceGxmReserveFragmentDefaultUniformBuffer(gxm, &buffer) == 0)
		{
			MOJOSHADER_gxmShader *s = ctx->pixelShader;
			if (s->paramFloat4)
				sceGxmSetUniformDataF(buffer, s->paramFloat4, 0,
				                      (unsigned int) s->float4Count * 4, s->packedFloat);
			if (s->paramInt4)
				sceGxmSetUniformDataF(buffer, s->paramInt4, 0,
				                      (unsigned int) s->int4Count * 4, s->packedInt);
			if (s->paramBool)
				sceGxmSetUniformDataF(buffer, s->paramBool, 0,
				                      (unsigned int) s->boolCount, s->packedBool);
		}
	}
}

/* gxm-thread.txt: the GXM context is driven from a worker thread, so a draw
 * cannot read the shaders' packed uniforms when it executes -- by then the game
 * thread may have committed the next effect pass. The game thread snapshots
 * them when it queues the draw; the worker uploads from the snapshot exactly as
 * MOJOSHADER_gxmUploadUniforms would have from the live arrays. */
static size_t shader_snapshot_floats(const MOJOSHADER_gxmShader *s)
{
	if (!s || !(s->float4Count || s->int4Count || s->boolCount)) return 0;
	return (size_t) (s->paramFloat4 ? s->float4Count * 4 : 0) +
	       (size_t) (s->paramInt4 ? s->int4Count * 4 : 0) +
	       (size_t) (s->paramBool ? s->boolCount : 0);
}

size_t MOJOSHADER_gxmUniformSnapshotFloats(MOJOSHADER_gxmShader *v, MOJOSHADER_gxmShader *p)
{
	return shader_snapshot_floats(v) + shader_snapshot_floats(p);
}

static float *snapshot_shader(const MOJOSHADER_gxmShader *s, float *dst)
{
	if (!shader_snapshot_floats(s)) return dst;
	if (s->paramFloat4)
	{
		memcpy(dst, s->packedFloat, (size_t) s->float4Count * 4 * sizeof(float));
		dst += s->float4Count * 4;
	}
	if (s->paramInt4)
	{
		memcpy(dst, s->packedInt, (size_t) s->int4Count * 4 * sizeof(float));
		dst += s->int4Count * 4;
	}
	if (s->paramBool)
	{
		memcpy(dst, s->packedBool, (size_t) s->boolCount * sizeof(float));
		dst += s->boolCount;
	}
	return dst;
}

void MOJOSHADER_gxmSnapshotUniforms(MOJOSHADER_gxmShader *v, MOJOSHADER_gxmShader *p, float *dst)
{
	dst = snapshot_shader(v, dst);
	snapshot_shader(p, dst);
}

static const float *upload_shader(const MOJOSHADER_gxmShader *s, void *buffer, const float *src)
{
	if (s->paramFloat4)
	{
		sceGxmSetUniformDataF(buffer, s->paramFloat4, 0, (unsigned int) s->float4Count * 4, src);
		src += s->float4Count * 4;
	}
	if (s->paramInt4)
	{
		sceGxmSetUniformDataF(buffer, s->paramInt4, 0, (unsigned int) s->int4Count * 4, src);
		src += s->int4Count * 4;
	}
	if (s->paramBool)
	{
		sceGxmSetUniformDataF(buffer, s->paramBool, 0, (unsigned int) s->boolCount, src);
		src += s->boolCount;
	}
	return src;
}

void MOJOSHADER_gxmUploadUniformSnapshot(SceGxmContext *gxm, MOJOSHADER_gxmShader *v,
                                         MOJOSHADER_gxmShader *p, const float *src)
{
	/* Same conditions as MOJOSHADER_gxmUploadUniforms: a buffer is reserved
	 * whenever the shader declares uniforms. */
	void *buffer;
	if (v && (v->float4Count || v->int4Count || v->boolCount))
	{
		if (sceGxmReserveVertexDefaultUniformBuffer(gxm, &buffer) == 0)
			src = upload_shader(v, buffer, src);
		else
			src += shader_snapshot_floats(v);
	}
	if (p && (p->float4Count || p->int4Count || p->boolCount))
	{
		if (sceGxmReserveFragmentDefaultUniformBuffer(gxm, &buffer) == 0)
			upload_shader(p, buffer, src);
	}
}

const char *MOJOSHADER_gxmGetError(void)
{
	return ctx ? ctx->error : "no GXM shader context";
}

SceGxmShaderPatcherId MOJOSHADER_gxmGetPatcherId(MOJOSHADER_gxmShader *shader)
{
	return shader->patcherId;
}

const SceGxmProgram *MOJOSHADER_gxmGetProgram(MOJOSHADER_gxmShader *shader)
{
	return shader ? shader->program : NULL;
}

int MOJOSHADER_gxmGetVertexAttribRegister(
	MOJOSHADER_gxmShader *shader,
	MOJOSHADER_usage usage,
	int index
) {
	int i;
	if (!shader) return -1;
	for (i = 0; i < shader->attribCount; i += 1)
		if (shader->attribs[i].usage == usage && shader->attribs[i].index == index)
			return shader->attribs[i].reg;
	return -1;
}

int MOJOSHADER_gxmGetSamplerRegister(MOJOSHADER_gxmShader *shader, int samplerIndex)
{
	if (!shader || samplerIndex < 0 || samplerIndex >= shader->samplerCount) return -1;
	return shader->samplerRegs[samplerIndex];
}

int MOJOSHADER_gxmCompiledThisRun(void)
{
	return ctx ? ctx->compiledThisRun : 0;
}

/* ------------------------------------------------------------------ context */

MOJOSHADER_gxmContext *MOJOSHADER_gxmCreateContext(
	SceGxmShaderPatcher *patcher,
	const char *shaderCacheDir,
	const char *shaccCgPath
) {
	MOJOSHADER_gxmContext *result =
		(MOJOSHADER_gxmContext *) calloc(1, sizeof(MOJOSHADER_gxmContext));
	if (!result) return NULL;

	result->patcher = patcher;
	result->vs_reg_file_f = (float *) calloc(MAX_REG_FILE_F * 4, sizeof(float));
	result->vs_reg_file_i = (int *) calloc(MAX_REG_FILE_I * 4, sizeof(int));
	result->vs_reg_file_b = (uint8_t *) calloc(MAX_REG_FILE_B, sizeof(uint8_t));
	result->ps_reg_file_f = (float *) calloc(MAX_REG_FILE_F * 4, sizeof(float));
	result->ps_reg_file_i = (int *) calloc(MAX_REG_FILE_I * 4, sizeof(int));
	result->ps_reg_file_b = (uint8_t *) calloc(MAX_REG_FILE_B, sizeof(uint8_t));

	if (!result->vs_reg_file_f || !result->vs_reg_file_i || !result->vs_reg_file_b ||
	    !result->ps_reg_file_f || !result->ps_reg_file_i || !result->ps_reg_file_b)
	{
		free(result->vs_reg_file_f); free(result->vs_reg_file_i); free(result->vs_reg_file_b);
		free(result->ps_reg_file_f); free(result->ps_reg_file_i); free(result->ps_reg_file_b);
		free(result);
		return NULL;
	}

	/* Empty means "search the known locations"; a caller-supplied path is
	 * honoured exactly. */
	snprintf(result->shaccPath, sizeof(result->shaccPath), "%s",
	         shaccCgPath ? shaccCgPath : "");

	{
		SceUID fd = sceIoOpen("ux0:data/Celeste/shader-opt.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0)
		{
			char spec[32];
			int n = sceIoRead(fd, spec, sizeof(spec) - 1);
			sceIoClose(fd);
			if (n > 0)
			{
				spec[n] = '\0';
				spec[strcspn(spec, "\r\n")] = '\0';
				if (strcmp(spec, "fast") == 0) result->shaderOpt = 1;
				else if (strcmp(spec, "precision") == 0) result->shaderOpt = 2;
				else if (strcmp(spec, "aggressive") == 0) result->shaderOpt = 3;
				else FNA3D_LogWarn("GXM: unknown shader-opt '%s'; using default", spec);
			}
		}
		FNA3D_LogInfo("GXM: shader-opt = %s",
			result->shaderOpt == 3 ? "aggressive" :
			result->shaderOpt == 2 ? "precision" : result->shaderOpt == 1 ? "fast" : "default");
	}

	if (shaderCacheDir)
	{
		snprintf(result->cacheDir, sizeof(result->cacheDir), "%s", shaderCacheDir);
		/* sceIoMkdir does not create parents, so "ux0:data/Celeste/shadercache"
		 * silently failed whenever ux0:data/Celeste did not already exist --
		 * which meant the shader cache never worked at all and nothing was
		 * written, with no error anywhere. Walk the path instead. */
		if (mkdir_p(result->cacheDir) == 0)
		{
			result->cacheEnabled = 1;
		}
		else
		{
			FNA3D_LogWarn(
				"GXM: could not create the shader cache directory '%s'; "
				"shaders will be recompiled every launch",
				result->cacheDir
			);
		}
	}

	return result;
}

void MOJOSHADER_gxmMakeContextCurrent(MOJOSHADER_gxmContext *c)
{
	ctx = c;
}

void MOJOSHADER_gxmDestroyContext(MOJOSHADER_gxmContext *c)
{
	RetiredProgram *retired, *next;

	if (!c) return;

	/* Safe here: the driver releases every cached vertex/fragment program
	 * before destroying this context, so these registrations have no
	 * dependents left. */
	for (retired = c->retiredPrograms; retired != NULL; retired = next)
	{
		next = retired->next;
		sceGxmShaderPatcherUnregisterProgram(c->patcher, retired->patcherId);
		free(retired->program);
		free(retired);
	}

	if (c->sharkReady) shark_end();
	free(c->vs_reg_file_f); free(c->vs_reg_file_i); free(c->vs_reg_file_b);
	free(c->ps_reg_file_f); free(c->ps_reg_file_i); free(c->ps_reg_file_b);
	if (ctx == c) ctx = NULL;
	free(c);
}
