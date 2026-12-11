# celeste-vita — native PS Vita port of Celeste (2018)
#
# Build with:
#   cmake -B build -DCMAKE_TOOLCHAIN_FILE=$VITASDK/share/vita.toolchain.cmake -G Ninja
#   cmake --build build
#
# Nothing here contains game code or assets. The build produces a runtime
# (eboot.bin) that loads the user's own Celeste files at boot; tools/package.py
# stages those files from a local Celeste installation.

cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake"
        CACHE FILEPATH "vitasdk toolchain")
  else()
    message(FATAL_ERROR "VITASDK is not set and no toolchain file was given.")
  endif()
endif()

project(celeste-vita C CXX ASM)

include("${VITASDK}/share/vita.cmake" REQUIRED)
include(cmake/vita.cmake)

set(CV_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CV_EXT  "${CV_ROOT}/ext")

# --- Third-party source trees, pinned by scripts/fetch-deps.sh ------------
# FNA3D + MojoShader are pinned to the exact commit that Celeste's shipped
# FNA.dll (21.03.05) was built against, so the P/Invoke ABI matches the
# user's own managed assembly. Do not bump these casually.
set(FNA3D_DIR      "${CV_EXT}/FNA3D")
set(MOJOSHADER_DIR "${CV_EXT}/FNA3D/MojoShader")

if(NOT EXISTS "${FNA3D_DIR}/src/FNA3D_Driver.h")
  message(FATAL_ERROR "ext/FNA3D missing. Run scripts/fetch-deps.sh first.")
endif()

# Title ID for the VPK. CELE00001 is unused by any retail title.
set(CV_TITLEID "CELE00001")
set(CV_APPNAME "Celeste")
set(CV_VERSION "00.01")

# Opt in while the original-bank runtime finishes hardware validation.
option(CV_VENEZIA_AUDIO "Play original audio banks with the Venezia decoder" OFF)
option(CV_VENEZIA_TEST_APP "Package the audio integration as the isolated VNZG00001 app" OFF)
if(CV_VENEZIA_TEST_APP AND NOT CV_VENEZIA_AUDIO)
  message(FATAL_ERROR "The audio integration test app requires CV_VENEZIA_AUDIO")
endif()
if(CV_VENEZIA_TEST_APP)
  set(CV_TITLEID "VNZG00001")
  set(CV_APPNAME "Celeste original audio")
endif()

# Mono's embedding header is mono/jit/jit.h once installed, but the cross-build
# never installs. compat/ maps the documented public path onto the source tree so
# embedders can include what the Mono docs say to include. Harmless when the Mono
# tree is absent: nothing includes it until monovita is buildable.
include_directories("${CV_ROOT}/compat/mono-embed-include")

add_subdirectory(src/fna3d_gxm)
add_subdirectory(src/fmodvita)
add_subdirectory(src/faudiostub)
add_subdirectory(src/platformshims)
add_subdirectory(src/monovita)
add_subdirectory(src/assetprep)
add_subdirectory(src/launcher)
add_subdirectory(src/smoketest)
