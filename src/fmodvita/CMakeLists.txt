# src/fmodvita — a native, ABI-compatible reimplementation of the subset of the
# FMOD Core + FMOD Studio C API that Celeste calls.
#
# Celeste's audio is 100% FMOD Studio and no FMOD build exists for Vita
# homebrew, so the P/Invoke surface its compiled-in C# bindings expect has to be
# provided natively. The contract this implements — every entry point, every
# struct layout, every enum value, and which of them the game actually calls —
# is docs/fmod-abi.md, derived from the user's own Celeste.exe. No FMOD header,
# library or data is used or redistributed.
#
# Layering (see the header comment of each file):
#   fsb5.c          FSB5 container + headerless-Vorbis streaming decode
#   vorbis_setup.c  the Vorbis setup-packet sidecar FSB5 needs (docs 6.5)
#   bank.c          .bank (RIFF 'FEV ') container, string table, event graph
#   mixer.c         sceAudioOut voice mixer on its own pthread
#   core_api.c      the `fmod` exports      (all 320; none is reachable)
#   studio_api.c    the `fmodstudio` exports (all 161 + 8 IsValid + 2 extensions)
#
# The archive exports 534 T symbols, not 491: the 43 internal helpers that cross a
# translation unit cannot be static. They all carry an `fv_`/`fsb5_` prefix, and
# test/audit-symbols.sh fails if an unprefixed one ever appears.
#
# The parent project supplies the architecture flags via cmake/vita.cmake, so
# nothing arch-specific is set here.

cmake_minimum_required(VERSION 3.16)

add_library(fmodvita STATIC
  ${CMAKE_CURRENT_SOURCE_DIR}/src/util.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/fsb5.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/vorbis_setup.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/bank.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/mixer.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/core_api.c
  ${CMAKE_CURRENT_SOURCE_DIR}/src/studio_api.c
)

# include/ is PUBLIC: whatever loads these symbols into the Mono runtime needs
# fmod.h / fmod_studio.h to declare them. src/ is PRIVATE — bank.h, fsb5.h and
# mixer.h are internal layering, not part of the published ABI.
#
# Note these headers are NOT drop-in replacements for FMOD's own: every out-handle
# parameter is `void **` rather than a typed handle pointer. Irrelevant to the
# P/Invoke ABI Celeste uses (it marshals all of them as IntPtr), but a C consumer
# needs casts. See the comment at the top of include/fmod_studio.h.
target_include_directories(fmodvita
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

# Warnings are errors here specifically: this library's whole job is to match a
# binary ABI exactly, and an implicit declaration or a mismatched pointer type
# is how that silently stops being true.
target_compile_options(fmodvita PRIVATE -Wall -Wextra)

# vorbis before ogg: libvorbis calls into libogg's bitpacker, not the reverse.
# vorbisfile is deliberately NOT linked — FSB5 Vorbis is headerless and has no
# Ogg framing at all, so fsb5.c drives libvorbis's low-level vorbis_synthesis
# API directly (docs/fmod-abi.md 6.5).
#
# These are PUBLIC rather than PRIVATE because fmodvita is a STATIC library:
# the archive records no dependencies of its own, so the final executable link
# is where libvorbis, libogg and the Sce stubs actually have to appear.
#
# pthread must come before SceKernelThreadMgr_stub: vitasdk's libpthread is a
# real implementation layered on sceKernelCreateThread, not a stub pair.
target_link_libraries(fmodvita PUBLIC
  vorbis
  ogg
  m                        # sqrtf in the pan law (studio_api.c)
  pthread                  # the mixer runs on its own thread (mixer.c)
  SceKernelThreadMgr_stub  # what vitasdk's libpthread is built on
  SceAudio_stub            # sceAudioOut* (mixer.c)
  SceIofilemgr_stub        # open/read/lseek/close (util.c)
)
