# Native graphics smoke test: no game files required.
# Produces build/src/smoketest/celeste-vita-smoketest.vpk

add_executable(smoketest ${CMAKE_CURRENT_SOURCE_DIR}/main.c ${VITA_VELF_PAD})

target_include_directories(smoketest PRIVATE
  "${VITASDK}/arm-vita-eabi/include/SDL2"
  "${MOJOSHADER_DIR}"
)
# Needed for mojoshader_effects.h to expose the effect structures.
target_compile_definitions(smoketest PRIVATE MOJOSHADER_EFFECT_SUPPORT=1)

target_link_libraries(smoketest fna3d_gxm ${VITA_COMMON_LIBS})

vita_create_self(smoketest.self smoketest UNSAFE)
vita_create_vpk(celeste-vita-smoketest.vpk "CVSM00001" smoketest.self
  VERSION "01.00"
  NAME "celeste-vita smoketest"
)

# -fno-short-enums, and it must match src/fna3d_gxm.
#
# FNA3D_PresentationParameters and the other FNA3D structs this target fills carry
# enum fields (backBufferFormat, depthStencilFormat, ...). The driver is compiled
# with 4-byte enums because FNA reads those structs from managed code, where they
# are 4 bytes; the ARM EABI default of -fshort-enums would make them 1 byte here
# and lay the same struct out differently on each side of the call. The linker
# warns about exactly this ("uses 32-bit enums yet the output is to use
# variable-size enums").
#
# Deliberately NOT applied to src/monovita: it shares structs with the prebuilt
# Mono runtime, which its own build system compiled with the EABI default, so
# changing the width there would break that boundary instead.
target_compile_options(smoketest PRIVATE -fno-short-enums)
