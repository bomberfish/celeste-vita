# The portable decoder and Vita transport remain independently buildable.
set(VV_BUILD_TESTS OFF CACHE BOOL "Build standalone decoder tests" FORCE)
set(VV_JOB_STREAMS 32 CACHE STRING "Packet decoder contexts" FORCE)
set(VV_FSB_PCM_WINDOWS 1 CACHE STRING "Decoder windows" FORCE)
set(VV_FSB_PCM_BYTES 65536 CACHE STRING "Decoded window bytes" FORCE)
set(VV_FSB_READ_BYTES 65536 CACHE STRING "Compressed read cache bytes" FORCE)
add_subdirectory("${CV_ROOT}/src/venezia-vorbis" "decoder")
add_subdirectory("${CV_ROOT}/src/venezia-vorbis/vita" "vita")
target_compile_definitions(vnz_vorbis_fsb PRIVATE VV_FSB_OPEN_DIAGNOSTICS=1)

add_library(celeste_vitaaudio STATIC runtime.c lifecycle.c worker.c
  codec_observer.c codec_prefetch.c codec_files.c codec_timing.c
  codec_admission.c codec_seekpoints.c codec_extent.c
  "${CV_ROOT}/src/venezia-vorbis/vita/setups.c")
target_compile_features(celeste_vitaaudio PRIVATE c_std_11)
set_target_properties(celeste_vitaaudio PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES)
target_compile_options(celeste_vitaaudio PRIVATE -Wall -Wextra -fno-short-enums)
target_include_directories(celeste_vitaaudio PRIVATE
  "${CV_ROOT}/src/fmodvita/include" "${VITASDK}/arm-vita-eabi/include/SDL2")
target_link_libraries(celeste_vitaaudio PUBLIC
  vnz_vorbis_fsb vnz_vorbis vnz_vorbis_pcm_cache vnz_vita_client)
target_compile_definitions(celeste_vitaaudio PRIVATE CV_VENEZIA_AUDIO=1)
option(CV_AUDIO_CAPTURE "Record bounded validation audio in the isolated app" OFF)
if(CV_AUDIO_CAPTURE)
  if(NOT CV_VENEZIA_TEST_APP)
    message(FATAL_ERROR "Audio capture is only available in the isolated integration app")
  endif()
  target_sources(celeste_vitaaudio PRIVATE
    "${CV_ROOT}/tools/vita-audio-test/game_audio.c"
    "${CV_ROOT}/tools/vita-audio-test/game_output_audit.c"
    "${CV_ROOT}/tools/vita-audio-test/game_cpu.c"
    "${CV_ROOT}/tools/vita-audio-test/control.c")
  target_include_directories(celeste_vitaaudio PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_compile_definitions(celeste_vitaaudio PRIVATE CV_AUDIO_CAPTURE=1)
  target_compile_definitions(fna3d_gxm PRIVATE CV_GXM_CAPTURE_REPEAT=1)
  target_link_options(celeste_vitaaudio INTERFACE
    -Wl,--wrap=fmodreal_FMOD_Studio_System_Update)
endif()
if(CV_VENEZIA_TEST_APP)
  target_compile_definitions(celeste_vitaaudio PRIVATE CV_VENEZIA_TEST_APP=1)
endif()

target_link_options(celeste_vitaaudio INTERFACE
  -Wl,--wrap=SDL_Init -Wl,--wrap=sceKernelExitProcess
  -Wl,--wrap=fmodreal_FMOD_Memory_Initialize
  -Wl,--wrap=fmodreal_FMOD_Studio_System_Initialize
  -Wl,--wrap=fmodreal_FMOD_Studio_System_Release)
if(CV_VENEZIA_TEST_APP)
  target_link_options(celeste_vitaaudio INTERFACE
    -Wl,--wrap=fmodreal_FMOD_Studio_System_LoadBankFile)
endif()

set(CV_AUDIO_MODULE_DIR "${CMAKE_CURRENT_BINARY_DIR}/vita" PARENT_SCOPE)
