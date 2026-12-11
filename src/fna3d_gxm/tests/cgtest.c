/* cgtest - host-side test for the GXM backend's HLSL->Cg translator.
 *
 * Runs GXM_TranslateToCg over every shader in every effect handed to it, so a
 * translation regression shows up on a laptop instead of on hardware. Usage:
 *
 *   cgtest [-q] <file.xnb|file.fxb> ...
 *
 * -q prints only the pass/fail summary. Exit status is nonzero if any shader
 * failed to translate.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mojoshader.h"
#include "../gxm_cg_translate.h"

static int g_quiet = 0;
static int g_pass = 0, g_fail = 0;
static const char *g_file = "";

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

static unsigned int read7bit(const unsigned char **p)
{
	unsigned int result = 0, shift = 0, b;
	do { b = *(*p)++; result |= (b & 0x7F) << shift; shift += 7; } while (b & 0x80);
	return result;
}

static const unsigned char *xnb_effect_blob(const unsigned char *xnb, long len, unsigned int *outLen)
{
	const unsigned char *p = xnb;
	unsigned int readerCount, i, nameLen, dataLen;
	if (len < 14 || memcmp(p, "XNB", 3) != 0) return NULL;
	if (p[5] & 0xC0) { fprintf(stderr, "%s: compressed XNB unsupported\n", g_file); return NULL; }
	p += 6 + 4;
	readerCount = read7bit(&p);
	for (i = 0; i < readerCount; i += 1) { nameLen = read7bit(&p); p += nameLen + 4; }
	read7bit(&p);
	read7bit(&p);
	dataLen = (unsigned int) (p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24));
	p += 4;
	if ((unsigned long) ((p - xnb) + dataLen) > (unsigned long) len) return NULL;
	*outLen = dataLen;
	return p;
}

static void *MOJOSHADERCALL compileShader(
	const char *mainfn,
	const unsigned char *tokenbuf,
	const unsigned int bufsize,
	const MOJOSHADER_swizzle *swiz,
	const unsigned int swizcount,
	const MOJOSHADER_samplerMap *smap,
	const unsigned int smapcount
) {
	GXM_CgSampler samplers[16];
	char err[256];
	char *cg;
	int i, isVertex;
	const MOJOSHADER_parseData *pd = MOJOSHADER_parse(
		MOJOSHADER_PROFILE_HLSL, mainfn, tokenbuf, bufsize,
		swiz, swizcount, smap, smapcount, NULL, NULL, NULL
	);

	if (pd->error_count > 0)
	{
		printf("!! %s: MojoShader error: %s\n", g_file, pd->errors[0].error);
		g_fail += 1;
		return (void *) pd;
	}

	isVertex = (pd->shader_type == MOJOSHADER_TYPE_VERTEX);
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

	cg = GXM_TranslateToCg(pd->output, isVertex, samplers,
	                       pd->sampler_count > 16 ? 16 : pd->sampler_count,
	                       err, sizeof(err));
	if (!cg)
	{
		printf("!! %s: %s shader '%s' FAILED: %s\n", g_file,
		       isVertex ? "vertex" : "fragment", mainfn, err);
		g_fail += 1;
		return (void *) pd;
	}

	g_pass += 1;
	if (!g_quiet)
	{
		printf("\n/* ===== %s: %s '%s' ===== */\n", g_file,
		       isVertex ? "VERTEX" : "FRAGMENT", mainfn);
		fputs(cg, stdout);
	}
	free(cg);
	return (void *) pd;
}

static MOJOSHADER_parseData * MOJOSHADERCALL getParseData(void *s) { return (MOJOSHADER_parseData *) s; }
static void MOJOSHADERCALL shaderAddRef(void *s) { (void) s; }
static void MOJOSHADERCALL deleteShader(void *s) { (void) s; }
static void MOJOSHADERCALL bindShaders(void *v, void *p) { (void) v; (void) p; }
static void MOJOSHADERCALL getBoundShaders(void **v, void **p) { *v = NULL; *p = NULL; }
static void MOJOSHADERCALL mapUBO(
	float **vsf, int **vsi, unsigned char **vsb,
	float **psf, int **psi, unsigned char **psb
) { *vsf = NULL; *vsi = NULL; *vsb = NULL; *psf = NULL; *psi = NULL; *psb = NULL; }
static void MOJOSHADERCALL unmapUBO(void) {}
static const char * MOJOSHADERCALL getError(void) { return ""; }

int main(int argc, char **argv)
{
	MOJOSHADER_effectShaderContext ctx;
	int a;

	memset(&ctx, 0, sizeof(ctx));
	ctx.compileShader = compileShader;
	ctx.shaderAddRef = shaderAddRef;
	ctx.deleteShader = deleteShader;
	ctx.getParseData = getParseData;
	ctx.bindShaders = bindShaders;
	ctx.getBoundShaders = getBoundShaders;
	ctx.mapUniformBufferMemory = mapUBO;
	ctx.unmapUniformBufferMemory = unmapUBO;
	ctx.getError = getError;

	for (a = 1; a < argc; a += 1)
	{
		const unsigned char *blob;
		unsigned char *raw;
		unsigned int blobLen;
		long len;

		if (strcmp(argv[a], "-q") == 0) { g_quiet = 1; continue; }

		g_file = strrchr(argv[a], '/') ? strrchr(argv[a], '/') + 1 : argv[a];
		raw = slurp(argv[a], &len);
		if (!raw) { g_fail += 1; continue; }

		if (memcmp(raw, "XNB", 3) == 0)
		{
			blob = xnb_effect_blob(raw, len, &blobLen);
			if (!blob) { printf("!! %s: not a parsable XNB effect\n", g_file); g_fail += 1; continue; }
		}
		else { blob = raw; blobLen = (unsigned int) len; }

		if (!MOJOSHADER_compileEffect(blob, blobLen, NULL, 0, NULL, 0, &ctx))
		{
			printf("!! %s: compileEffect failed\n", g_file);
			g_fail += 1;
		}
	}

	printf("\ncgtest: %d shader(s) translated, %d failed\n", g_pass, g_fail);
	return g_fail ? 1 : 0;
}
