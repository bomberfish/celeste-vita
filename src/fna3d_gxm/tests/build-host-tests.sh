#!/usr/bin/env bash
# Builds the host-side GXM backend tests (translator + effect dumper).
# These never run on the Vita; they exist so shader translation can be
# validated on a laptop against the real shader corpus.
set -euo pipefail
cd "$(dirname "$0")/../../.."
MS=ext/FNA3D/MojoShader
OUT=work/host
mkdir -p "$OUT"

# -fgnu89-inline: MojoShader relies on GNU89 inline semantics for the helpers
# shared between profile backends; C99 inline leaves them undefined at link.
COMMON=(-O1 -w -fgnu89-inline -I"$MS" -I"$MS/profiles" -DMOJOSHADER_EFFECT_SUPPORT=1)
SRCS=("$MS/mojoshader.c" "$MS/mojoshader_common.c" "$MS/mojoshader_effects.c"
      "$MS/mojoshader_preprocessor.c" "$MS/mojoshader_lexer.c"
      "$MS/profiles/mojoshader_profile_common.c" "$MS/profiles/mojoshader_profile_glsl.c"
      "$MS/profiles/mojoshader_profile_hlsl.c" "$MS/profiles/mojoshader_profile_d3d.c"
      "$MS/profiles/mojoshader_profile_bytecode.c" "$MS/profiles/mojoshader_profile_arb1.c"
      "$MS/profiles/mojoshader_profile_metal.c" "$MS/profiles/mojoshader_profile_spirv.c")

cc "${COMMON[@]}" -o "$OUT/fxdump" src/fna3d_gxm/tests/fxdump.c "${SRCS[@]}"
cc "${COMMON[@]}" -o "$OUT/cgtest" src/fna3d_gxm/tests/cgtest.c \
   src/fna3d_gxm/gxm_cg_translate.c "${SRCS[@]}"
# Synthetic cases need no MojoShader: they feed hand-written HLSL straight in.
cc -O1 -Wall -o "$OUT/cgtest_synth" src/fna3d_gxm/tests/cgtest_synth.c \
   src/fna3d_gxm/gxm_cg_translate.c
echo "built $OUT/fxdump $OUT/cgtest $OUT/cgtest_synth"
