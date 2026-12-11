# Small overrides of platform functions whose stock answers are wrong for this
# port's layout. See each source file for why.
#
# A static library the launcher whole-archives: the P/Invoke table references
# these weakly, and a weak reference does not pull a member out of an archive.
add_library(platformshims STATIC sdl_basepath.c scripted_input.c vita_lifecycle.c vita_pathfinder.c)
set_source_files_properties(vita_pathfinder.c PROPERTIES
    COMPILE_OPTIONS "-fno-fast-math;-ffp-contract=off")
target_include_directories(platformshims PRIVATE "${VITASDK}/arm-vita-eabi/include/SDL2")
target_compile_options(platformshims PRIVATE -Wall -Wextra)

option(CV_AUDIO_LIFECYCLE_TEST "Observe LiveArea suspension in the private audio test app" OFF)
if(CV_AUDIO_LIFECYCLE_TEST)
  if(NOT CV_VENEZIA_TEST_APP OR NOT CV_AUDIO_CAPTURE)
    message(FATAL_ERROR "The lifecycle observer requires the private audio capture app")
  endif()
  target_sources(platformshims PRIVATE "${CV_ROOT}/tools/vita-audio-test/lifecycle.c")
  target_compile_definitions(platformshims PRIVATE CV_AUDIO_LIFECYCLE_TEST=1)
endif()
