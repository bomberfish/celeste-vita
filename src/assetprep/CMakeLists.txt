cmake_minimum_required(VERSION 3.16)
if(CV_PREP_HOST)
  project(celeste_assetprep_host C CXX)
  get_filename_component(CV_ROOT "../.." ABSOLUTE)
  set(CV_EXT "${CV_ROOT}/ext")
endif()

execute_process(COMMAND python3 "${CV_ROOT}/tools/assetprep-deps.py" RESULT_VARIABLE deps_rc)
if(NOT deps_rc EQUAL 0)
  message(FATAL_ERROR "Could not fetch verified asset preparation dependencies")
endif()
set(DEPS "${CV_EXT}/assetprep")
set(LAME "${DEPS}/lame-3.100")
set(LAME_NAMES VbrTag bitstream encoder fft gain_analysis id3tag lame newmdct
  presets psymodel quantize quantize_pvt reservoir set_get tables takehiro util
  vbrquantize version mpglib_interface)
set(LAME_SOURCES)
foreach(name ${LAME_NAMES})
  list(APPEND LAME_SOURCES "${LAME}/libmp3lame/${name}.c")
endforeach()
# Portable C encoder, no frontend/decoder, NASM, host executable, or configure
# emulation. Exactly the sources in upstream libmp3lame/Makefile.am.
add_library(assetprep_lame STATIC ${LAME_SOURCES})
target_include_directories(assetprep_lame PUBLIC "${LAME}/include" PRIVATE
  "${LAME}/libmp3lame" "${LAME}/libmp3lame/vector" "${LAME}/mpglib")
target_compile_definitions(assetprep_lame PRIVATE STDC_HEADERS=1 HAVE_STDINT_H=1
  HAVE_INTTYPES_H=1 HAVE_ERRNO_H=1 HAVE_FCNTL_H=1 HAVE_LIMITS_H=1 HAVE_STRCHR=1
  HAVE_MEMCPY=1 HAVE_STRERROR=1 USE_FAST_LOG=1 ieee754_float32_t=float ieee754_float64_t=double)
target_compile_options(assetprep_lame PRIVATE -O2 -Wno-unused-function -Wno-unused-parameter)
target_link_libraries(assetprep_lame PUBLIC m)

add_library(assetprep_core STATIC files.cpp texture.cpp portraits.cpp assembly.cpp
  fadpcm.cpp bank.cpp bank_stream.cpp pipeline.cpp "${DEPS}/tinyxml2/tinyxml2.cpp")
# Keep DXT endpoint choices identical on hosts with FMA and the Vita's VFPv3.
set_source_files_properties(texture.cpp PROPERTIES COMPILE_OPTIONS "-ffp-contract=off")
target_compile_features(assetprep_core PUBLIC cxx_std_17)
target_compile_options(assetprep_core PRIVATE -O2 -Wall -Wextra -fexceptions -frtti)
target_include_directories(assetprep_core PRIVATE "${DEPS}/tinyxml2")
target_link_libraries(assetprep_core PUBLIC assetprep_lame z)
if(CV_VENEZIA_AUDIO)
  target_compile_definitions(assetprep_core PUBLIC CV_VENEZIA_AUDIO=1)
endif()

if(CV_PREP_HOST)
  set(FMOD "${CV_ROOT}/src/fmodvita")
  find_path(VORBIS_INCLUDE vorbis/codec.h HINTS /opt/homebrew/include /usr/local/include REQUIRED)
  find_library(VORBIS_LIBRARY vorbis HINTS /opt/homebrew/lib /usr/local/lib REQUIRED)
  find_library(OGG_LIBRARY ogg HINTS /opt/homebrew/lib /usr/local/lib REQUIRED)
  add_library(assetprep_vorbis STATIC "${FMOD}/src/fsb5.c" "${FMOD}/src/vorbis_setup.c" "${FMOD}/src/util.c")
  target_include_directories(assetprep_vorbis PUBLIC "${FMOD}/include" "${FMOD}/src" PRIVATE
    "${VORBIS_INCLUDE}" "${CV_ROOT}/tools/fsbextract/shim")
  target_link_libraries(assetprep_vorbis PUBLIC "${VORBIS_LIBRARY}" "${OGG_LIBRARY}")
  add_executable(assetprep-host host.cpp audio_host.cpp)
  target_link_libraries(assetprep-host PRIVATE assetprep_core assetprep_vorbis)
  add_executable(assetprep-file-tests tests.cpp)
  target_link_libraries(assetprep-file-tests PRIVATE assetprep_core)
else()
  execute_process(COMMAND python3 "${CV_ROOT}/tools/assetprep-stubs.py" "${CMAKE_CURRENT_BINARY_DIR}" "${VITASDK}" RESULT_VARIABLE stub_rc)
  if(NOT stub_rc EQUAL 0)
    message(FATAL_ERROR "Could not generate asset preparation FMOD imports")
  endif()
  file(GLOB PREP_STUBS "${CMAKE_CURRENT_BINARY_DIR}/stubs/*.S")
  add_executable(celeste-prepare main.cpp audio_vita.cpp ${PREP_STUBS} ${VITA_VELF_PAD})
  target_compile_options(celeste-prepare PRIVATE -fexceptions -frtti -fno-short-enums)
  target_compile_definitions(celeste-prepare PRIVATE GEN_WEAK_EXPORTS=1)
  target_include_directories(celeste-prepare PRIVATE "${CV_ROOT}/src/fmodvita/include")
  target_link_libraries(celeste-prepare PRIVATE assetprep_core vita2d
    SceDisplay_stub SceGxm_stub SceSysmodule_stub SceCtrl_stub ScePgf_stub SceCommonDialog_stub
    SceIofilemgr_stub SceLibKernel_stub ScePower_stub SceAppMgr_stub SceRegistryMgr_stub
    -Wl,-z,max-page-size=0x10000)
  vita_create_self(celeste-prepare.self celeste-prepare UNSAFE)
  option(CV_PREP_BUILD_TEST "Build isolated on-device setup test helper" OFF)
  if(CV_PREP_BUILD_TEST)
    set(CV_PREP_TEST_ROOT "ux0:/data/CelestePrepTest" CACHE STRING "Isolated setup fixture directory")
    add_executable(celeste-prepare-test main.cpp audio_vita.cpp ${PREP_STUBS} ${VITA_VELF_PAD})
    target_compile_options(celeste-prepare-test PRIVATE -fexceptions -frtti -fno-short-enums)
    target_compile_definitions(celeste-prepare-test PRIVATE GEN_WEAK_EXPORTS=1 CV_PREP_TEST=1
      CV_PREP_ROOT="${CV_PREP_TEST_ROOT}")
    target_include_directories(celeste-prepare-test PRIVATE "${CV_ROOT}/src/fmodvita/include")
    get_target_property(PREP_LINKS celeste-prepare LINK_LIBRARIES)
    target_link_libraries(celeste-prepare-test PRIVATE ${PREP_LINKS})
    vita_create_self(celeste-prepare-test.self celeste-prepare-test UNSAFE)
  endif()
endif()
