/* celeste-vita: HLSL -> Cg translation for the FNA3D GXM backend.
 * See gxm_cg_translate.h for the rationale. Host-testable: tools/cgtest.
 */

#include "gxm_cg_translate.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_MEMBERS 32
#define MAX_UNIFORM_DECLS 8
#define MAX_NAME 64

typedef struct Member
{
	char type[16];      /* "float4" */
	char name[MAX_NAME];/* member name without the "m_" prefix, e.g. "v0" */
	char semantic[32];  /* already mapped to Cg, e.g. "POSITION" */
} Member;

/* ------------------------------------------------------------------ buffer */

typedef struct Buf
{
	char *data;
	size_t len, cap;
	int failed;
} Buf;

static void buf_reserve(Buf *b, size_t extra)
{
	size_t need = b->len + extra + 1;
	char *p;
	if (b->failed || need <= b->cap) return;
	while (b->cap < need) b->cap = b->cap ? b->cap * 2 : 4096;
	p = (char *) realloc(b->data, b->cap);
	if (!p) { b->failed = 1; return; }
	b->data = p;
}

static void buf_append(Buf *b, const char *s, size_t n)
{
	buf_reserve(b, n);
	if (b->failed) return;
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

static void buf_puts(Buf *b, const char *s) { buf_append(b, s, strlen(s)); }

/* ------------------------------------------------------------------ helpers */

static int fail(char *err, size_t errLen, const char *fmt, const char *arg)
{
	if (err && errLen) snprintf(err, errLen, fmt, arg ? arg : "");
	return 0;
}

static const char *skip_ws(const char *p)
{
	while (*p == ' ' || *p == '\t') p += 1;
	return p;
}

static int starts_with(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

/* Copies the line at `p` (up to but excluding '\n') into out. */
static void copy_line(const char *p, const char *end, char *out, size_t outLen)
{
	size_t n = (size_t) (end - p);
	if (n >= outLen) n = outLen - 1;
	memcpy(out, p, n);
	out[n] = '\0';
}

/* Maps a D3D/HLSL semantic to its Cg (GXM) equivalent.
 * Returns 0 if the semantic is not something GXM can express. */
static int map_semantic(const char *hlslSem, char *out, size_t outLen)
{
	/* Vertex-stage system semantics become plain Cg binding semantics. */
	if (strcmp(hlslSem, "SV_Position") == 0) { snprintf(out, outLen, "POSITION"); return 1; }
	if (starts_with(hlslSem, "SV_Target"))
	{
		/* GXM fragment shaders have a single colour output. */
		if (strcmp(hlslSem, "SV_Target0") != 0 && strcmp(hlslSem, "SV_Target") != 0) return 0;
		snprintf(out, outLen, "COLOR");
		return 1;
	}
	if (strcmp(hlslSem, "SV_Depth") == 0) { snprintf(out, outLen, "DEPTH"); return 1; }

	/* POSITION0 -> POSITION, NORMAL0 -> NORMAL: Cg wants no index on the
	 * semantics that only ever have one slot, but keeps it on COLOR/TEXCOORD. */
	if (strcmp(hlslSem, "POSITION0") == 0)     { snprintf(out, outLen, "POSITION"); return 1; }
	if (strcmp(hlslSem, "NORMAL0") == 0)       { snprintf(out, outLen, "NORMAL"); return 1; }
	if (strcmp(hlslSem, "BINORMAL0") == 0)     { snprintf(out, outLen, "BINORMAL"); return 1; }
	if (strcmp(hlslSem, "TANGENT0") == 0)      { snprintf(out, outLen, "TANGENT"); return 1; }
	if (strcmp(hlslSem, "BLENDWEIGHT0") == 0)  { snprintf(out, outLen, "BLENDWEIGHT"); return 1; }
	if (strcmp(hlslSem, "BLENDINDICES0") == 0) { snprintf(out, outLen, "BLENDINDICES"); return 1; }
	if (strcmp(hlslSem, "PSIZE0") == 0)        { snprintf(out, outLen, "PSIZE"); return 1; }
	if (strcmp(hlslSem, "FOG0") == 0)          { snprintf(out, outLen, "FOG"); return 1; }

	/* COLOR0/1, TEXCOORD0..N pass through unchanged. */
	if (starts_with(hlslSem, "COLOR") || starts_with(hlslSem, "TEXCOORD"))
	{
		/* Bounded explicitly: a semantic longer than the destination is
		 * malformed input, and a truncated one must not silently become a
		 * different valid semantic. */
		if (strlen(hlslSem) >= outLen) return 0;
		snprintf(out, outLen, "%s", hlslSem);
		return 1;
	}
	return 0;
}

/* Parses `float4 m_v0 : COLOR0;` (leading whitespace already skipped). */
static int parse_member(const char *line, Member *m, char *err, size_t errLen)
{
	const char *p = skip_ws(line);
	const char *q;
	char rawSem[64];
	size_t n;

	q = p;
	while (*q && *q != ' ' && *q != '\t') q += 1;
	n = (size_t) (q - p);
	if (n == 0 || n >= sizeof(m->type)) return fail(err, errLen, "bad member type in '%s'", line);
	memcpy(m->type, p, n); m->type[n] = '\0';

	p = skip_ws(q);
	q = p;
	while (*q && *q != ' ' && *q != '\t' && *q != ':') q += 1;
	n = (size_t) (q - p);
	if (n == 0 || n >= MAX_NAME) return fail(err, errLen, "bad member name in '%s'", line);
	/* Members are always emitted as m_<name>; strip the prefix so the name
	 * matches the register alias the body uses (m_v0 -> v0). */
	if (n > 2 && p[0] == 'm' && p[1] == '_') { p += 2; n -= 2; }
	memcpy(m->name, p, n); m->name[n] = '\0';

	p = skip_ws(q);
	if (*p != ':') return fail(err, errLen, "member without semantic: '%s'", line);
	p = skip_ws(p + 1);
	q = p;
	while (*q && *q != ';' && *q != ' ' && *q != '\t') q += 1;
	n = (size_t) (q - p);
	if (n == 0 || n >= sizeof(rawSem)) return fail(err, errLen, "bad semantic in '%s'", line);
	memcpy(rawSem, p, n); rawSem[n] = '\0';

	if (!map_semantic(rawSem, m->semantic, sizeof(m->semantic)))
		return fail(err, errLen, "semantic '%s' has no GXM equivalent", rawSem);
	return 1;
}

/* Rewrites `<sampler>_texture.Sample` into the matching Cg texture intrinsic.
 * The argument list is left alone: HLSL's Texture2D.Sample(s, uv) and Cg's
 * tex2D(s, uv) take the same arguments in the same order. */
static int rewrite_samples(
	Buf *out,
	const char *line,
	const GXM_CgSampler *samplers,
	int samplerCount,
	char *err,
	size_t errLen
) {
	const char *p = line;
	while (*p)
	{
		const char *hit = strstr(p, "_texture.");
		const char *nameStart;
		const char *method;
		int i, matched = 0;

		if (!hit) { buf_puts(out, p); return 1; }

		/* Walk back over the sampler identifier. */
		nameStart = hit;
		while (nameStart > p &&
		       (((nameStart[-1] >= 'a') && (nameStart[-1] <= 'z')) ||
		        ((nameStart[-1] >= 'A') && (nameStart[-1] <= 'Z')) ||
		        ((nameStart[-1] >= '0') && (nameStart[-1] <= '9')) ||
		        (nameStart[-1] == '_')))
			nameStart -= 1;

		buf_append(out, p, (size_t) (nameStart - p));

		method = hit + strlen("_texture.");
		if (!starts_with(method, "Sample("))
		{
			char m[32];
			copy_line(method, method + strcspn(method, "("), m, sizeof(m));
			return fail(err, errLen,
			            "unsupported texture method '%s' (only Sample is mapped)", m);
		}

		for (i = 0; i < samplerCount; i += 1)
		{
			size_t nlen = strlen(samplers[i].name);
			if ((size_t) (hit - nameStart) != nlen) continue;
			if (memcmp(nameStart, samplers[i].name, nlen) != 0) continue;
			switch (samplers[i].type)
			{
			case GXM_CG_SAMPLER_2D:     buf_puts(out, "tex2D"); break;
			case GXM_CG_SAMPLER_CUBE:   buf_puts(out, "texCUBE"); break;
			case GXM_CG_SAMPLER_VOLUME: buf_puts(out, "tex3D"); break;
			}
			matched = 1;
			break;
		}
		if (!matched)
		{
			char nm[MAX_NAME];
			copy_line(nameStart, hit, nm, sizeof(nm));
			return fail(err, errLen, "sample from undeclared sampler '%s'", nm);
		}
		p = method + strlen("Sample");
	}
	return 1;
}

/* Emits a zero literal for `type` with every component spelled out.
 * Cg is not guaranteed to accept HLSL's scalar-broadcast form float4(0.0). */
static void emit_zero(Buf *b, const char *type)
{
	size_t n = strlen(type);
	int components = 1;
	int i;
	if (n > 0 && type[n - 1] >= '2' && type[n - 1] <= '4') components = type[n - 1] - '0';
	buf_puts(b, type);
	buf_puts(b, "(");
	for (i = 0; i < components; i += 1)
	{
		if (i) buf_puts(b, ", ");
		buf_puts(b, (strncmp(type, "int", 3) == 0 || strncmp(type, "bool", 4) == 0) ? "0" : "0.0");
	}
	buf_puts(b, ")");
}

/* ------------------------------------------------------------- translation */

char *GXM_TranslateToCg(
	const char *hlsl,
	int isVertex,
	const GXM_CgSampler *samplers,
	int samplerCount,
	char *err,
	size_t errLen
) {
	Member inputs[MAX_MEMBERS], outputs[MAX_MEMBERS];
	int inputCount = 0, outputCount = 0;
	char uniformDecls[MAX_UNIFORM_DECLS][96];
	int uniformDeclCount = 0;
	Buf body, out;
	const char *p = hlsl;
	char line[1024];
	int inCbuffer = 0, inStructIn = 0, inStructOut = 0, inFunc = 0, funcDepth = 0;
	int sawFunc = 0;
	int i;

	memset(&body, 0, sizeof(body));
	memset(&out, 0, sizeof(out));
	if (err && errLen) err[0] = '\0';

	while (*p)
	{
		const char *eol = strchr(p, '\n');
		const char *trimmed;
		if (!eol) eol = p + strlen(p);
		copy_line(p, eol, line, sizeof(line));
		p = (*eol == '\n') ? eol + 1 : eol;
		trimmed = skip_ws(line);

		/* --- uniform block ------------------------------------------- */
		if (inCbuffer)
		{
			if (trimmed[0] == '}') { inCbuffer = 0; continue; }
			if (trimmed[0] == '{' || trimmed[0] == '\0') continue;
			if (uniformDeclCount >= MAX_UNIFORM_DECLS)
			{
				fail(err, errLen, "too many uniform arrays%s", "");
				goto failed;
			}
			if (strlen(trimmed) >= sizeof(uniformDecls[0]))
			{
				fail(err, errLen, "uniform declaration too long: '%s'", trimmed);
				goto failed;
			}
			snprintf(uniformDecls[uniformDeclCount], sizeof(uniformDecls[0]), "%s", trimmed);
			uniformDeclCount += 1;
			continue;
		}
		if (starts_with(trimmed, "cbuffer ")) { inCbuffer = 1; continue; }

		/* --- resource declarations we re-emit ourselves --------------- */
		if (starts_with(trimmed, "Texture1D ") || starts_with(trimmed, "Texture2D ") ||
		    starts_with(trimmed, "Texture3D ") || starts_with(trimmed, "TextureCube ") ||
		    starts_with(trimmed, "SamplerState "))
			continue;

		/* --- I/O structs --------------------------------------------- */
		if (inStructIn || inStructOut)
		{
			Member *slot;
			int *count;
			if (trimmed[0] == '}') { inStructIn = inStructOut = 0; continue; }
			if (trimmed[0] == '{' || trimmed[0] == '\0') continue;
			if (starts_with(trimmed, "//")) continue;

			count = inStructIn ? &inputCount : &outputCount;
			slot  = inStructIn ? inputs : outputs;
			if (*count >= MAX_MEMBERS)
			{
				fail(err, errLen, "too many shader I/O members%s", "");
				goto failed;
			}
			if (!parse_member(trimmed, &slot[*count], err, errLen)) goto failed;
			*count += 1;
			continue;
		}
		if (starts_with(trimmed, "struct ") && strstr(trimmed, "_Input")) { inStructIn = 1; continue; }
		if (starts_with(trimmed, "struct ") && strstr(trimmed, "_Output")) { inStructOut = 1; continue; }

		/* --- function ------------------------------------------------ */
		if (!inFunc && strstr(trimmed, "_Output ") && strstr(trimmed, "_Input input)"))
		{
			inFunc = 1;
			sawFunc = 1;
			continue;
		}
		if (inFunc)
		{
			/* Track real brace depth rather than treating any line starting
			 * with '}' as the end of the function. MojoShader's HLSL emitter
			 * puts braces on their own lines for IFC/ELSE/ENDIF, REP/ENDREP and
			 * const-array initialisers, so depth-blind matching silently
			 * truncates the body of any shader containing a branch, a loop or a
			 * constant array. No shader in Celeste or FNA's stock effects hits
			 * that today, which is exactly why it needs to be structural. */
			int delta = 0;
			const char *scan;
			for (scan = trimmed; *scan; scan += 1)
			{
				if (*scan == '{') delta += 1;
				else if (*scan == '}') delta -= 1;
			}

			/* The entry point's own opening brace, alone on its line. */
			if (funcDepth == 0 && trimmed[0] == '{') { funcDepth = delta; continue; }
			/* The line that returns depth to zero closes the entry point.
			 * Requiring funcDepth > 0 stops a brace-free line in the window
			 * between the signature and the '{' from ending it early. */
			if (funcDepth > 0 && (funcDepth + delta) == 0)
			{
				funcDepth = 0;
				inFunc = 0;
				continue;
			}
			/* Updated before the drops and rewrites below so a dropped line can
			 * never desynchronise the depth. */
			funcDepth += delta;

			/* Drop HLSL-only boilerplate. The `(T) 0` struct cast has no Cg
			 * equivalent; we reproduce its effect by zeroing each output
			 * explicitly when we emit the function prologue. */
			if (strstr(trimmed, "_Output output = (")) continue;
			if (starts_with(trimmed, "return output;")) continue;

			/* Retarget the register aliases at our own parameter names. */
			if (starts_with(trimmed, "#define ") && strstr(trimmed, " input.m_"))
			{
				char name[MAX_NAME];
				const char *n = trimmed + strlen("#define ");
				copy_line(n, n + strcspn(n, " \t"), name, sizeof(name));
				buf_puts(&body, "\t#define ");
				buf_puts(&body, name);
				buf_puts(&body, " in_");
				buf_puts(&body, name);
				buf_puts(&body, "\n");
				continue;
			}
			if (starts_with(trimmed, "#define ") && strstr(trimmed, " output.m_"))
			{
				char name[MAX_NAME];
				const char *n = trimmed + strlen("#define ");
				copy_line(n, n + strcspn(n, " \t"), name, sizeof(name));
				buf_puts(&body, "\t#define ");
				buf_puts(&body, name);
				buf_puts(&body, " out_");
				buf_puts(&body, name);
				buf_puts(&body, "\n");
				continue;
			}

			buf_puts(&body, "\t");
			if (!rewrite_samples(&body, trimmed, samplers, samplerCount, err, errLen)) goto failed;
			buf_puts(&body, "\n");
			continue;
		}

		/* Anything else at top level (blank lines, stray comments) is noise. */
	}

	if (!sawFunc) { fail(err, errLen, "no shader entry point found%s", ""); goto failed; }
	if (body.failed) { fail(err, errLen, "out of memory%s", ""); goto failed; }

	/* ---------------------------------------------------------- emit */

	buf_puts(&out, "/* Generated by celeste-vita from MojoShader HLSL. */\n");

	for (i = 0; i < uniformDeclCount; i += 1)
	{
		buf_puts(&out, "uniform ");
		buf_puts(&out, uniformDecls[i]);
		buf_puts(&out, "\n");
	}
	for (i = 0; i < samplerCount; i += 1)
	{
		switch (samplers[i].type)
		{
		case GXM_CG_SAMPLER_2D:     buf_puts(&out, "uniform sampler2D "); break;
		case GXM_CG_SAMPLER_CUBE:   buf_puts(&out, "uniform samplerCUBE "); break;
		case GXM_CG_SAMPLER_VOLUME: buf_puts(&out, "uniform sampler3D "); break;
		}
		buf_puts(&out, samplers[i].name);
		buf_puts(&out, ";\n");
	}
	buf_puts(&out, "\n");

	if (isVertex)
	{
		buf_puts(&out, "void main(\n");
	}
	else
	{
		/* A GXM fragment program returns its colour; using an out parameter
		 * with a COLOR semantic is legal Cg but the return form is what
		 * SceShaccCg is happiest with. */
		if (outputCount != 1)
		{
			fail(err, errLen, "fragment shader must have exactly one output%s", "");
			goto failed;
		}
		buf_puts(&out, "float4 main(\n");
	}

	for (i = 0; i < inputCount; i += 1)
	{
		buf_puts(&out, "\t");
		buf_puts(&out, inputs[i].type);
		buf_puts(&out, " in_");
		buf_puts(&out, inputs[i].name);
		buf_puts(&out, " : ");
		buf_puts(&out, inputs[i].semantic);
		if (isVertex || (i + 1) < inputCount) buf_puts(&out, ",");
		buf_puts(&out, "\n");
	}
	if (isVertex)
	{
		for (i = 0; i < outputCount; i += 1)
		{
			buf_puts(&out, "\tout ");
			buf_puts(&out, outputs[i].type);
			buf_puts(&out, " out_");
			buf_puts(&out, outputs[i].name);
			buf_puts(&out, " : ");
			buf_puts(&out, outputs[i].semantic);
			if ((i + 1) < outputCount) buf_puts(&out, ",");
			buf_puts(&out, "\n");
		}
	}
	buf_puts(&out, ")\n{\n");

	if (isVertex)
	{
		/* Reproduce `output = (T) 0`. MojoShader relies on it: a shader may
		 * write only .xy of an output and leave .zw at zero. */
		for (i = 0; i < outputCount; i += 1)
		{
			buf_puts(&out, "\tout_");
			buf_puts(&out, outputs[i].name);
			buf_puts(&out, " = ");
			emit_zero(&out, outputs[i].type);
			buf_puts(&out, ";\n");
		}
	}
	else
	{
		buf_puts(&out, "\t");
		buf_puts(&out, outputs[0].type);
		buf_puts(&out, " out_");
		buf_puts(&out, outputs[0].name);
		buf_puts(&out, " = ");
		emit_zero(&out, outputs[0].type);
		buf_puts(&out, ";\n");
	}

	buf_puts(&out, body.data ? body.data : "");

	if (!isVertex)
	{
		buf_puts(&out, "\treturn out_");
		buf_puts(&out, outputs[0].name);
		buf_puts(&out, ";\n");
	}
	buf_puts(&out, "}\n");

	free(body.data);
	if (out.failed) { fail(err, errLen, "out of memory%s", ""); free(out.data); return NULL; }
	return out.data;

failed:
	free(body.data);
	free(out.data);
	return NULL;
}
