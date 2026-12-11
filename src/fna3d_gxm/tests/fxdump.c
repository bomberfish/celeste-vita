/* fxdump - host-side tool: dump MojoShader output for an XNA .xnb Effect.
 *
 * Used during development of the GXM backend to see exactly what MojoShader
 * emits for Celeste's shaders, so the GLSL->Cg translator is written against
 * real input instead of guesswork. Not part of the Vita build.
 *
 *   cc -O2 -o fxdump fxdump.c <mojoshader objs> && ./fxdump Distort.xnb glsl120
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mojoshader.h"

static unsigned char *slurp(const char *path, long *outLen)
{
	FILE *f = fopen(path, "rb");
	unsigned char *buf;
	long len;
	if (!f) { perror(path); return NULL; }
	fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
	buf = malloc(len);
	if (fread(buf, 1, len, f) != (size_t) len) { fclose(f); free(buf); return NULL; }
	fclose(f);
	*outLen = len;
	return buf;
}

/* XNB 7-bit encoded length prefix */
static unsigned int read7bit(const unsigned char **p)
{
	unsigned int result = 0, shift = 0, b;
	do { b = *(*p)++; result |= (b & 0x7F) << shift; shift += 7; } while (b & 0x80);
	return result;
}

/* Returns a pointer into `xnb` at the raw Effect bytecode, or NULL. */
static const unsigned char *xnb_effect_blob(const unsigned char *xnb, long len, unsigned int *outLen)
{
	const unsigned char *p = xnb;
	unsigned int readerCount, i, nameLen, dataLen;

	if (len < 14 || memcmp(p, "XNB", 3) != 0) { fprintf(stderr, "not an XNB\n"); return NULL; }
	if (p[5] & 0xC0) { fprintf(stderr, "compressed XNB unsupported by fxdump\n"); return NULL; }
	p += 6;              /* magic(3) platform(1) version(1) flags(1) */
	p += 4;              /* uint32 total file size */

	readerCount = read7bit(&p);
	for (i = 0; i < readerCount; i += 1)
	{
		nameLen = read7bit(&p);
		p += nameLen;    /* reader type name */
		p += 4;          /* reader version */
	}
	read7bit(&p);        /* shared resource count */
	read7bit(&p);        /* type id of the root object (1 == first reader) */

	dataLen = (unsigned int) (p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
	p += 4;
	if ((p - xnb) + dataLen > (unsigned long) len)
	{
		fprintf(stderr, "effect blob overruns file\n");
		return NULL;
	}
	*outLen = dataLen;
	return p;
}

static const char *g_profile = "glsl120";
static int g_shaderIndex = 0;

static void *MOJOSHADERCALL compileShader(
	const char *mainfn,
	const unsigned char *tokenbuf,
	const unsigned int bufsize,
	const MOJOSHADER_swizzle *swiz,
	const unsigned int swizcount,
	const MOJOSHADER_samplerMap *smap,
	const unsigned int smapcount
) {
	int i;
	const MOJOSHADER_parseData *pd = MOJOSHADER_parse(
		g_profile, mainfn, tokenbuf, bufsize,
		swiz, swizcount, smap, smapcount, NULL, NULL, NULL
	);

	printf("\n/* ===== shader object %d: %s, sm%d.%d, %d instructions ===== */\n",
	       g_shaderIndex++,
	       pd->shader_type == MOJOSHADER_TYPE_VERTEX ? "VERTEX" : "PIXEL",
	       pd->major_ver, pd->minor_ver, pd->instruction_count);

	for (i = 0; i < pd->error_count; i += 1)
		printf("/* ERROR: %s */\n", pd->errors[i].error);

	printf("/* attributes (%d): ", pd->attribute_count);
	for (i = 0; i < pd->attribute_count; i += 1)
		printf("[usage=%d index=%d name=%s] ", pd->attributes[i].usage,
		       pd->attributes[i].index, pd->attributes[i].name ? pd->attributes[i].name : "?");
	printf("*/\n/* outputs (%d): ", pd->output_count);
	for (i = 0; i < pd->output_count; i += 1)
		printf("[usage=%d index=%d] ", pd->outputs[i].usage, pd->outputs[i].index);
	printf("*/\n/* uniforms (%d): ", pd->uniform_count);
	for (i = 0; i < pd->uniform_count; i += 1)
		printf("[type=%d idx=%d count=%d const=%d name=%s] ",
		       pd->uniforms[i].type, pd->uniforms[i].index, pd->uniforms[i].array_count,
		       pd->uniforms[i].constant, pd->uniforms[i].name ? pd->uniforms[i].name : "?");
	printf("*/\n/* samplers (%d): ", pd->sampler_count);
	for (i = 0; i < pd->sampler_count; i += 1)
		printf("[type=%d idx=%d name=%s] ", pd->samplers[i].type,
		       pd->samplers[i].index, pd->samplers[i].name ? pd->samplers[i].name : "?");
	printf("*/\n%s\n", pd->output ? pd->output : "(no output)");

	return (void *) pd;
}

static MOJOSHADER_parseData * MOJOSHADERCALL getParseData(void *shader) { return (MOJOSHADER_parseData *) shader; }
static void MOJOSHADERCALL shaderAddRef(void *shader) { (void) shader; }
static void MOJOSHADERCALL deleteShader(void *shader) { (void) shader; }
static void MOJOSHADERCALL bindShaders(void *v, void *p) { (void) v; (void) p; }
static void MOJOSHADERCALL getBoundShaders(void **v, void **p) { *v = NULL; *p = NULL; }
static void MOJOSHADERCALL mapUniformBufferMemory(
	float **vsf, int **vsi, unsigned char **vsb,
	float **psf, int **psi, unsigned char **psb
) { *vsf = NULL; *vsi = NULL; *vsb = NULL; *psf = NULL; *psi = NULL; *psb = NULL; }
static void MOJOSHADERCALL unmapUniformBufferMemory(void) {}
static const char * MOJOSHADERCALL getError(void) { return ""; }

int main(int argc, char **argv)
{
	MOJOSHADER_effectShaderContext ctx;
	const MOJOSHADER_effect *effect;
	const unsigned char *blob;
	unsigned char *xnb;
	unsigned int blobLen;
	long len;
	int i, j;

	if (argc < 2)
	{
		fprintf(stderr, "usage: %s <file.xnb|file.fxb> [profile]\n", argv[0]);
		return 1;
	}
	if (argc > 2) g_profile = argv[2];

	xnb = slurp(argv[1], &len);
	if (!xnb) return 1;

	if (memcmp(xnb, "XNB", 3) == 0)
	{
		blob = xnb_effect_blob(xnb, len, &blobLen);
		if (!blob) return 1;
	}
	else { blob = xnb; blobLen = (unsigned int) len; }

	printf("/* %s: effect blob %u bytes, profile %s */\n", argv[1], blobLen, g_profile);

	memset(&ctx, 0, sizeof(ctx));
	ctx.compileShader = compileShader;
	ctx.shaderAddRef = shaderAddRef;
	ctx.deleteShader = deleteShader;
	ctx.getParseData = getParseData;
	ctx.bindShaders = bindShaders;
	ctx.getBoundShaders = getBoundShaders;
	ctx.mapUniformBufferMemory = mapUniformBufferMemory;
	ctx.unmapUniformBufferMemory = unmapUniformBufferMemory;
	ctx.getError = getError;

	effect = MOJOSHADER_compileEffect(blob, blobLen, NULL, 0, NULL, 0, &ctx);
	if (!effect) { fprintf(stderr, "compileEffect returned NULL\n"); return 1; }

	for (i = 0; i < effect->error_count; i += 1)
		printf("/* EFFECT ERROR: %s */\n", effect->errors[i].error);

	printf("\n/* --- %d techniques, %d params, %d objects --- */\n",
	       effect->technique_count, effect->param_count, effect->object_count);
	for (i = 0; i < effect->technique_count; i += 1)
	{
		printf("/* technique '%s': %u passes */\n",
		       effect->techniques[i].name, effect->techniques[i].pass_count);
		for (j = 0; (unsigned int) j < effect->techniques[i].pass_count; j += 1)
			printf("/*   pass '%s' */\n", effect->techniques[i].passes[j].name);
	}
	for (i = 0; i < effect->param_count; i += 1)
		printf("/* param '%s' */\n", effect->params[i].value.name ? effect->params[i].value.name : "?");

	return 0;
}
