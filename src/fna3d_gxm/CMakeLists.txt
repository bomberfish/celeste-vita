# FNA3D with a PS Vita / sceGxm backend.
#
# Builds upstream FNA3D (pinned to the commit Celeste's FNA.dll 21.03.05 was
# released against) with only the GXM driver enabled, plus MojoShader with only
# the HLSL profile — that is the one our Cg translator consumes, and dropping
# the rest keeps a meaningful amount of code out of a 512MB console.

set(FNA3D_SRC "${FNA3D_DIR}/src")
set(MS "${MOJOSHADER_DIR}")

add_library(fna3d_gxm STATIC
  # --- upstream FNA3D ---
  "${FNA3D_SRC}/FNA3D.c"
  "${FNA3D_SRC}/FNA3D_Image.c"
  "${FNA3D_SRC}/FNA3D_PipelineCache.c"
  "${FNA3D_SRC}/FNA3D_Tracing.c"

  # --- MojoShader (parser + effects + HLSL emitter) ---
  "${MS}/mojoshader.c"
  "${MS}/mojoshader_common.c"
  "${MS}/mojoshader_effects.c"
  "${MS}/mojoshader_preprocessor.c"
  "${MS}/mojoshader_lexer.c"
  "${MS}/profiles/mojoshader_profile_common.c"
  "${MS}/profiles/mojoshader_profile_hlsl.c"

  # --- our backend ---
  "${CMAKE_CURRENT_SOURCE_DIR}/FNA3D_Driver_GXM.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/mojoshader_gxm.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/gxm_cg_translate.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/gxm_swizzle.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/gxm_mem.c"
  "${CMAKE_CURRENT_SOURCE_DIR}/gxm_suballoc.c"
)

target_include_directories(fna3d_gxm PUBLIC
  "${FNA3D_DIR}/include"
  "${CMAKE_CURRENT_SOURCE_DIR}"
PRIVATE
  "${FNA3D_SRC}"
  "${MS}"
  "${MS}/profiles"
  "${VITASDK}/arm-vita-eabi/include/SDL2"
)

target_compile_definitions(fna3d_gxm PRIVATE
  FNA3D_DRIVER_GXM=1
  MOJOSHADER_EFFECT_SUPPORT=1
  MOJOSHADER_NO_VERSION_INCLUDE=0
  # Every profile except HLSL is dead weight for this driver.
  SUPPORT_PROFILE_D3D=0
  SUPPORT_PROFILE_BYTECODE=0
  SUPPORT_PROFILE_GLSL=0
  SUPPORT_PROFILE_GLSL120=0
  SUPPORT_PROFILE_GLSLES=0
  SUPPORT_PROFILE_ARB1=0
  SUPPORT_PROFILE_ARB1_NV=0
  SUPPORT_PROFILE_METAL=0
  SUPPORT_PROFILE_SPIRV=0
  SUPPORT_PROFILE_GLSPIRV=0
  SUPPORT_PROFILE_HLSL=1
)

# MojoShader shares helpers between profile backends using GNU89 inline
# semantics; C99's rules would leave them undefined at link time.
target_compile_options(fna3d_gxm PRIVATE -fgnu89-inline)

target_link_libraries(fna3d_gxm PUBLIC
  SDL2
  vitashark
  SceShaccCg_stub
  SceShaccCgExt
  SceGxm_stub
  SceDisplay_stub
  SceSysmodule_stub
  SceIofilemgr_stub
  SceKernelDmacMgr_stub
  m
)

# ------------------------------------------------------------ enum width
# -fno-short-enums, because FNA reads these structs from managed code.
#
# The ARM EABI defaults to -fshort-enums: GCC packs each C enum into the smallest
# type that holds its values, so MOJOSHADER_symbolClass and MOJOSHADER_symbolType
# became ONE BYTE each. FNA's [StructLayout(Sequential)] mirrors declare them as
# 4-byte enums, so it read parameter_class as a 32-bit value spanning both fields
# plus padding, got nonsense, and indexed its 6-entry XNAClass[] table out of
# bounds -- an IndexOutOfRangeException inside INTERNAL_parseEffectStruct, with
# nothing to suggest the cause was an ABI default.
#
# This affects every enum in every struct shared with managed code, not just that
# one, so it is set for the whole target rather than worked around per field.
#
# Safe against the vitasdk boundary: its structs use explicit uint8_t/uint32_t
# fields and bitfields rather than enums (see SceGxmBlendInfo), and it
# static-asserts their sizes, so a mismatch would fail the build rather than go
# unnoticed. Enums passed as function arguments are promoted to int under AAPCS
# either way.
target_compile_options(fna3d_gxm PRIVATE -fno-short-enums)
