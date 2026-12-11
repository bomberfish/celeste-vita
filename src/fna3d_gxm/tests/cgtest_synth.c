/* Synthetic tests for GXM_TranslateToCg.
 *
 * cgtest covers the real corpus (Celeste's effects plus FNA's stock effects),
 * but that corpus only ever exercises float4 uniforms and 2D samplers. These
 * cases cover the branches it misses -- integer and boolean uniform arrays,
 * cube samplers, and the paths that must REJECT input rather than silently
 * mistranslate it.
 *
 * The inputs are written in the exact shape MojoShader's HLSL emitter produces
 * (see ext/FNA3D/MojoShader/profiles/mojoshader_profile_hlsl.c).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../gxm_cg_translate.h"

static int failures = 0;
static int checks = 0;

static void expect_ok(const char *name, const char *hlsl, int isVertex,
                      const GXM_CgSampler *samplers, int samplerCount,
                      const char *mustContain, const char *mustNotContain)
{
	char err[256];
	char *cg;

	checks += 1;
	cg = GXM_TranslateToCg(hlsl, isVertex, samplers, samplerCount, err, sizeof(err));
	if (cg == NULL)
	{
		printf("FAIL %-32s expected success, got: %s\n", name, err);
		failures += 1;
		return;
	}
	if (mustContain != NULL && strstr(cg, mustContain) == NULL)
	{
		printf("FAIL %-32s output is missing '%s'\n----\n%s\n----\n", name, mustContain, cg);
		failures += 1;
		free(cg);
		return;
	}
	if (mustNotContain != NULL && strstr(cg, mustNotContain) != NULL)
	{
		printf("FAIL %-32s output still contains '%s'\n----\n%s\n----\n",
		       name, mustNotContain, cg);
		failures += 1;
		free(cg);
		return;
	}
	printf("ok   %-32s\n", name);
	free(cg);
}

static void expect_reject(const char *name, const char *hlsl, int isVertex,
                          const GXM_CgSampler *samplers, int samplerCount)
{
	char err[256];
	char *cg;

	checks += 1;
	cg = GXM_TranslateToCg(hlsl, isVertex, samplers, samplerCount, err, sizeof(err));
	if (cg != NULL)
	{
		printf("FAIL %-32s expected rejection, but it translated\n----\n%s\n----\n", name, cg);
		failures += 1;
		free(cg);
		return;
	}
	printf("ok   %-32s (rejected: %s)\n", name, err);
}

/* --- fixtures --- */

static const char *INT_BOOL_UNIFORMS =
	"cbuffer ShaderFunction1_Uniforms : register(b0)\n"
	"{\n"
	"\tfloat4 uniforms_float4[2];\n"
	"\tint4 uniforms_int4[3];\n"
	"\tbool uniforms_bool[4];\n"
	"};\n"
	"\n"
	"struct ShaderFunction1_Input\n"
	"{\n"
	"\tfloat4 m_v0 : POSITION0;\n"
	"};\n"
	"\n"
	"struct ShaderFunction1_Output\n"
	"{\n"
	"\tfloat4 m_o0 : SV_Position;\n"
	"};\n"
	"\n"
	"ShaderFunction1_Output ShaderFunction1(ShaderFunction1_Input input)\n"
	"{\n"
	"\tShaderFunction1_Output output = (ShaderFunction1_Output) 0;\n"
	"\t#define c0 uniforms_float4[0]\n"
	"\t#define i0 uniforms_int4[0]\n"
	"\t#define b0 uniforms_bool[0]\n"
	"\t#define v0 input.m_v0\n"
	"\t#define o0 output.m_o0\n"
	"\to0 = v0 + c0;\n"
	"\t#undef c0\n"
	"\t#undef v0\n"
	"\t#undef o0\n"
	"\treturn output;\n"
	"}\n";

static const char *CUBE_SAMPLER =
	"TextureCube s0_texture : register(t0);\n"
	"SamplerState s0 : register(s0);\n"
	"\n"
	"struct ShaderFunction2_Input\n"
	"{\n"
	"\tfloat4 m_t0 : TEXCOORD0;\n"
	"};\n"
	"\n"
	"struct ShaderFunction2_Output\n"
	"{\n"
	"\tfloat4 m_oC0 : SV_Target0;\n"
	"};\n"
	"\n"
	"ShaderFunction2_Output ShaderFunction2(ShaderFunction2_Input input)\n"
	"{\n"
	"\tShaderFunction2_Output output = (ShaderFunction2_Output) 0;\n"
	"\t#define t0 input.m_t0\n"
	"\t#define oC0 output.m_oC0\n"
	"\toC0 = s0_texture.Sample(s0, t0.xyz);\n"
	"\t#undef t0\n"
	"\t#undef oC0\n"
	"\treturn output;\n"
	"}\n";

/* Multiple render targets: GXM fragment programs have one colour output. */
static const char *TWO_COLOR_OUTPUTS =
	"struct ShaderFunction3_Input\n"
	"{\n"
	"\tfloat4 m_t0 : TEXCOORD0;\n"
	"};\n"
	"\n"
	"struct ShaderFunction3_Output\n"
	"{\n"
	"\tfloat4 m_oC0 : SV_Target0;\n"
	"\tfloat4 m_oC1 : SV_Target1;\n"
	"};\n"
	"\n"
	"ShaderFunction3_Output ShaderFunction3(ShaderFunction3_Input input)\n"
	"{\n"
	"\tShaderFunction3_Output output = (ShaderFunction3_Output) 0;\n"
	"\t#define t0 input.m_t0\n"
	"\t#define oC0 output.m_oC0\n"
	"\toC0 = t0;\n"
	"\t#undef t0\n"
	"\t#undef oC0\n"
	"\treturn output;\n"
	"}\n";

/* A texture method with different argument semantics than tex2D. */
static const char *SAMPLE_LEVEL =
	"Texture2D s0_texture : register(t0);\n"
	"SamplerState s0 : register(s0);\n"
	"\n"
	"struct ShaderFunction4_Input\n"
	"{\n"
	"\tfloat4 m_t0 : TEXCOORD0;\n"
	"};\n"
	"\n"
	"struct ShaderFunction4_Output\n"
	"{\n"
	"\tfloat4 m_oC0 : SV_Target0;\n"
	"};\n"
	"\n"
	"ShaderFunction4_Output ShaderFunction4(ShaderFunction4_Input input)\n"
	"{\n"
	"\tShaderFunction4_Output output = (ShaderFunction4_Output) 0;\n"
	"\t#define t0 input.m_t0\n"
	"\t#define oC0 output.m_oC0\n"
	"\toC0 = s0_texture.SampleLevel(s0, t0.xy, 0.0);\n"
	"\t#undef t0\n"
	"\t#undef oC0\n"
	"\treturn output;\n"
	"}\n";

/* A semantic with no GXM equivalent must not be silently dropped. */
static const char *UNKNOWN_SEMANTIC =
	"struct ShaderFunction5_Input\n"
	"{\n"
	"\tfloat4 m_v0 : SV_InstanceID;\n"
	"};\n"
	"\n"
	"struct ShaderFunction5_Output\n"
	"{\n"
	"\tfloat4 m_o0 : SV_Position;\n"
	"};\n"
	"\n"
	"ShaderFunction5_Output ShaderFunction5(ShaderFunction5_Input input)\n"
	"{\n"
	"\tShaderFunction5_Output output = (ShaderFunction5_Output) 0;\n"
	"\t#define v0 input.m_v0\n"
	"\t#define o0 output.m_o0\n"
	"\to0 = v0;\n"
	"\t#undef v0\n"
	"\t#undef o0\n"
	"\treturn output;\n"
	"}\n";

/* MojoShader emits braces on their own lines for IFC/ELSE/ENDIF, REP/ENDREP and
 * const-array initialisers. A depth-blind body parser truncates here, and --
 * crucially -- still returns success, so a test that only checks "did it
 * translate" cannot see the bug. These cases assert on the tail of the body. */
static const char *BRANCHY =
	"struct ShaderFunction6_Input\n"
	"{\n"
	"\tfloat4 m_t0 : TEXCOORD0;\n"
	"};\n"
	"\n"
	"struct ShaderFunction6_Output\n"
	"{\n"
	"\tfloat4 m_oC0 : SV_Target0;\n"
	"};\n"
	"\n"
	"ShaderFunction6_Output ShaderFunction6(ShaderFunction6_Input input)\n"
	"{\n"
	"\tShaderFunction6_Output output = (ShaderFunction6_Output) 0;\n"
	"\tfloat4 r0;\n"
	"\t#define t0 input.m_t0\n"
	"\t#define oC0 output.m_oC0\n"
	"\tr0 = t0;\n"
	"\tif (r0.x > 0.0) {\n"
	"\t\tr0.y = 1.0;\n"
	"\t} else {\n"
	"\t\tr0.y = 0.0;\n"
	"\t}\n"
	"\tfor (int i = 0; i < 4; i++) {\n"
	"\t\tr0.z = r0.z + 1.0;\n"
	"\t}\n"
	"\toC0 = r0;\n"
	"\t#undef t0\n"
	"\t#undef oC0\n"
	"\treturn output;\n"
	"}\n";

int main(void)
{
	GXM_CgSampler tex2d = { "s0", GXM_CG_SAMPLER_2D };
	GXM_CgSampler cube  = { "s0", GXM_CG_SAMPLER_CUBE };

	/* Integer and boolean uniform arrays have to survive as declarations,
	 * because mojoshader_gxm.c looks them up by those exact names. */
	expect_ok("int/bool uniform arrays", INT_BOOL_UNIFORMS, 1, NULL, 0,
	          "uniform int4 uniforms_int4[3];", "cbuffer");
	expect_ok("int/bool arrays keep bool decl", INT_BOOL_UNIFORMS, 1, NULL, 0,
	          "uniform bool uniforms_bool[4];", NULL);
	/* An int4 output must be zero-initialised with integer literals. */
	expect_ok("vertex zero-init spelled out", INT_BOOL_UNIFORMS, 1, NULL, 0,
	          "out_o0 = float4(0.0, 0.0, 0.0, 0.0);", "float4(0.0)");

	expect_ok("cube sampler -> texCUBE", CUBE_SAMPLER, 0, &cube, 1,
	          "texCUBE(s0, t0.xyz)", "_texture");
	expect_ok("cube sampler declaration", CUBE_SAMPLER, 0, &cube, 1,
	          "uniform samplerCUBE s0;", "SamplerState");

	expect_reject("two colour outputs", TWO_COLOR_OUTPUTS, 0, &tex2d, 1);
	expect_reject("SampleLevel", SAMPLE_LEVEL, 0, &tex2d, 1);
	expect_reject("unmappable semantic", UNKNOWN_SEMANTIC, 1, NULL, 0);

	/* Sampling from a sampler the caller never declared would otherwise emit a
	 * call to a nonexistent function. */
	expect_reject("undeclared sampler", CUBE_SAMPLER, 0, NULL, 0);

	/* Each of these is a statement that only survives if the whole body was
	 * carried through: the else branch, the loop, and the final assignment
	 * after both. */
	expect_ok("branch body survives", BRANCHY, 0, NULL, 0,
	          "} else {", NULL);
	expect_ok("loop body survives", BRANCHY, 0, NULL, 0,
	          "for (int i = 0; i < 4; i++) {", NULL);
	expect_ok("statements after braces survive", BRANCHY, 0, NULL, 0,
	          "oC0 = r0;", NULL);
	/* And the HLSL-only boilerplate must still be gone, not merely skipped
	 * along with everything else. */
	expect_ok("branchy shader drops HLSL cast", BRANCHY, 0, NULL, 0,
	          "return out_oC0;", "(ShaderFunction6_Output) 0");

	printf("\ncgtest_synth: %d checks, %d failed\n", checks, failures);
	return failures ? 1 : 0;
}
