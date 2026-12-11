/* celeste-vita: HLSL(SM4-ish) -> Cg translation for the FNA3D GXM backend.
 *
 * MojoShader translates Celeste's DX9 shader bytecode into HLSL. The Vita's
 * only shader compiler (SceShaccCg, reached through vitaShaRK) consumes Cg.
 * The two languages are close enough that a targeted source-to-source pass
 * covers the whole corpus MojoShader can emit for a DX9 shader.
 *
 * This file is deliberately free of GXM and MojoShader dependencies so the
 * exact same code can be exercised on a host machine by tools/cgtest, which
 * runs it over every effect in Celeste plus FNA's stock effects.
 */
#ifndef GXM_CG_TRANSLATE_H
#define GXM_CG_TRANSLATE_H

#include <stddef.h>

typedef enum GXM_CgSamplerType
{
	GXM_CG_SAMPLER_2D,
	GXM_CG_SAMPLER_CUBE,
	GXM_CG_SAMPLER_VOLUME
} GXM_CgSamplerType;

typedef struct GXM_CgSampler
{
	const char *name;         /* e.g. "s0" */
	GXM_CgSamplerType type;
} GXM_CgSampler;

/* Translates `hlsl` (as emitted by MojoShader's "hlsl" profile) into Cg.
 *
 * isVertex   - nonzero for a vertex shader, zero for a fragment shader.
 * samplers   - sampler declarations from MOJOSHADER_parseData, may be NULL.
 * err/errLen - filled with a human-readable reason when translation fails.
 *
 * Returns a malloc'd NUL-terminated Cg source string that the caller frees,
 * or NULL on failure. Never returns partially translated source: an
 * unrecognised construct is a hard error, because silently passing HLSL
 * through to the Cg compiler produces unreadable downstream errors.
 */
char *GXM_TranslateToCg(
	const char *hlsl,
	int isVertex,
	const GXM_CgSampler *samplers,
	int samplerCount,
	char *err,
	size_t errLen
);

#endif /* GXM_CG_TRANSLATE_H */
