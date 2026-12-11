# The real game launcher. It can only be built once the Mono platform layer
# exposes mono_boot.h, so the target is added conditionally: an incomplete
# runtime should not break the build of everything else.

# The launcher is the only target that links the Mono runtime, so it is the
# only one that cannot be built until the runtime archive exists. Everything
# else -- the GXM driver, the FMOD shim, the Mono platform layer, the smoke
# test -- builds and is useful without it.
#
# Guard on the archive rather than on headers: mono_boot.c compiles happily
# against Mono's headers alone and then fails at link with a wall of undefined
# mono_* symbols, which is a much less clear message than this one.
set(CV_MONO_RUNTIME_LIB "${CV_ROOT}/work/mono/build/mono/mini/.libs/libmonosgen-2.0.a"
    CACHE FILEPATH "Cross-built Mono runtime archive")

if(NOT EXISTS "${CV_ROOT}/src/monovita/mono_boot.h")
  message(STATUS "launcher: skipped (src/monovita/mono_boot.h not present yet)")
  return()
endif()

if(NOT EXISTS "${CV_MONO_RUNTIME_LIB}")
  message(STATUS
    "launcher: skipped -- the Mono runtime is not cross-built yet "
    "(looked for ${CV_MONO_RUNTIME_LIB}). Run scripts/build-mono.sh; "
    "see docs/mono-port.md for the current status. Everything else still builds.")
  return()
endif()

add_executable(celeste-vita ${CMAKE_CURRENT_SOURCE_DIR}/main.c ${VITA_VELF_PAD})

if(CV_VENEZIA_AUDIO)
  execute_process(COMMAND "${CMAKE_NM}" --defined-only "${CV_MONO_RUNTIME_LIB}"
    RESULT_VARIABLE CV_MONO_AUDIO_RC OUTPUT_VARIABLE CV_MONO_AUDIO_SYMBOLS
    ERROR_QUIET)
  if(NOT CV_MONO_AUDIO_RC EQUAL 0 OR
     NOT CV_MONO_AUDIO_SYMBOLS MATCHES "00000001 A mono_vita_emission_lock_order_v1")
    message(FATAL_ERROR
      "Venezia audio requires Mono patch 0025 (JIT allocator lock ordering). "
      "Apply the current Mono patches and rebuild the runtime; an older archive can stall during playback.")
  endif()
  if(CV_VNZ_RESERVE_PROBE)
    message(FATAL_ERROR "Select either the regular Venezia runtime or the legacy probes")
  endif()
  add_subdirectory("${CV_ROOT}/src/vitaaudio" "audio")
  target_compile_definitions(celeste-vita PRIVATE CV_VENEZIA_AUDIO=1)
  if(CV_VENEZIA_TEST_APP)
    target_compile_definitions(celeste-vita PRIVATE CV_VENEZIA_TEST_APP=1)
  endif()
  target_link_libraries(celeste-vita celeste_vitaaudio)
endif()

option(CV_VNZ_RESERVE_PROBE "Build a separate decoder-reservation game probe" OFF)
option(CV_VNZ_REPLAY_PROBE "Add a decoded-fixture thread to the reservation probe" OFF)
option(CV_VNZ_BANKS_PROBE "Use original banks in the isolated decoder game probe" OFF)
option(CV_VNZ_AUDIO_CAPTURE_PROBE "Capture the isolated game's music bus in memory" OFF)
option(CV_VNZ_AUTOLOAD_PROBE "Reuse the resident provider across isolated game launches" OFF)
option(CV_VNZ_STREAM_TRACE_PROBE "Buffer file and event timing in the isolated game" OFF)
if(CV_VNZ_STREAM_TRACE_PROBE AND NOT CV_VNZ_BANKS_PROBE)
  message(FATAL_ERROR "Stream tracing requires the isolated bank probe")
endif()
if(CV_VNZ_AUTOLOAD_PROBE AND NOT CV_VNZ_RESERVE_PROBE)
  message(FATAL_ERROR "Automatic provider binding requires the reservation probe")
endif()
if(CV_VNZ_AUDIO_CAPTURE_PROBE AND NOT CV_VNZ_BANKS_PROBE)
  message(FATAL_ERROR "Music capture requires the isolated bank probe")
endif()
if(CV_VNZ_REPLAY_PROBE AND NOT CV_VNZ_RESERVE_PROBE)
  message(FATAL_ERROR "The game replay requires CV_VNZ_RESERVE_PROBE")
endif()
if(CV_VNZ_BANKS_PROBE AND (NOT CV_VNZ_RESERVE_PROBE OR CV_VNZ_REPLAY_PROBE))
  message(FATAL_ERROR "Original-bank playback requires reservation without fixture replay")
endif()
if(CV_VNZ_RESERVE_PROBE)
  # Keep the experimental executable in its own app, including packaged builds.
  set(CV_TITLEID "VNZG00001")
  set(CV_APPNAME "Celeste decoder probe")
  if(CV_VNZ_AUTOLOAD_PROBE)
    target_sources(celeste-vita PRIVATE "${CV_ROOT}/src/venezia-vorbis/vita/modules.c")
    target_compile_definitions(celeste-vita PRIVATE VV_WORKER_AUTOLOAD=1)
  endif()
  target_sources(celeste-vita PRIVATE
    "${CV_ROOT}/tools/vita-venezia-probe/game_reserve.c"
    "${CV_ROOT}/tools/vita-venezia-probe/worker_client.c"
    "${CV_ROOT}/src/venezia-vorbis/vita/client.c"
  )
  target_include_directories(celeste-vita PRIVATE
    "${CV_ROOT}/tools/vita-venezia-probe"
    "${CV_ROOT}/src/venezia-vorbis/include"
    "${CV_ROOT}/src/venezia-vorbis/vita"
  )
  target_link_options(celeste-vita PRIVATE
    -Wl,--wrap=SDL_Init -Wl,--wrap=sceKernelExitProcess
  )
  if(CV_VNZ_REPLAY_PROBE)
    target_sources(celeste-vita PRIVATE
      "${CV_ROOT}/tools/vita-venezia-probe/game_replay.c"
      "${CV_ROOT}/tools/vita-venezia-probe/game_replay_link.c"
      "${CV_ROOT}/tools/venezia-vorbis/bounded_fixture.c"
    )
    target_link_options(celeste-vita PRIVATE
      -Wl,--wrap=vnz_probe_mailbox_start -Wl,--wrap=vnz_probe_mailbox_stop
    )
  endif()
  if(CV_VNZ_BANKS_PROBE)
    if(CV_VNZ_STREAM_TRACE_PROBE)
      target_sources(celeste-vita PRIVATE "${CV_ROOT}/tools/vita-venezia-probe/game_stream_trace.c")
      target_compile_definitions(celeste-vita PRIVATE VV_GAME_STREAM_TRACE=1)
      target_link_options(celeste-vita PRIVATE -Wl,--wrap=fmodreal_FMOD_Studio_EventInstance_Start)
    endif()
    if(CV_VNZ_AUDIO_CAPTURE_PROBE)
      target_sources(celeste-vita PRIVATE "${CV_ROOT}/tools/vita-venezia-probe/game_audio.c")
      target_compile_definitions(celeste-vita PRIVATE VV_GAME_AUDIO_CAPTURE=1)
    endif()
    target_compile_definitions(fna3d_gxm PRIVATE CV_GXM_CAPTURE_REPEAT=1)
    set(VV_FSB_PCM_WINDOWS "2" CACHE STRING "Original-bank PCM cache windows" FORCE)
    add_subdirectory("${CV_ROOT}/src/venezia-vorbis" "packet-decoder" EXCLUDE_FROM_ALL)
    target_sources(celeste-vita PRIVATE
      "${CV_ROOT}/tools/vita-venezia-probe/game_banks.c"
      "${CV_ROOT}/tools/venezia-vorbis/bank_files.c"
      "${CV_ROOT}/src/venezia-vorbis/vita/setups.c"
    )
    target_compile_definitions(celeste-vita PRIVATE VV_NATIVE_FMOD=1)
    target_link_libraries(celeste-vita vnz_vorbis_fsb vnz_vorbis)
    target_link_options(celeste-vita PRIVATE
      -Wl,--wrap=fmodreal_FMOD_Studio_System_Initialize
      -Wl,--wrap=fmodreal_FMOD_Studio_System_Update
      -Wl,--wrap=fmodreal_FMOD_Studio_System_LoadBankFile
      -Wl,--wrap=fmodreal_FMOD_Studio_System_Release
      -Wl,--wrap=vnz_probe_mailbox_stop
    )
  endif()
endif()

target_include_directories(celeste-vita PRIVATE
  "${VITASDK}/arm-vita-eabi/include/SDL2"
  "${CV_ROOT}/src/monovita"
  # Only for fmodvita_log.h: the launcher owns the log and points the audio
  # layer at it. Nothing else here uses the FMOD ABI.
  "${CV_ROOT}/src/fmodvita/include"
)

# eglib is archived by scripts/build-mono.sh -- see the note there about it
# being a libtool convenience library whose objects are otherwise never packaged.
set(CV_MONO_EGLIB_LIB "${CV_ROOT}/work/mono/build/mono/eglib/libeglib.a"
    CACHE FILEPATH "Archived eglib objects")

target_link_libraries(celeste-vita
  # One group: Mono, eglib and the platform layer all reference each other, and
  # monovita deliberately supplies symbols Mono expects from mini-posix.c.
  -Wl,--start-group
  monovita
  # fna3d_gxm and fmodvita are NOT here: they are whole-archived below, and
  # listing a static library in both places defines every symbol in it twice.
  "${CV_MONO_RUNTIME_LIB}"
  "${CV_MONO_EGLIB_LIB}"
  -Wl,--end-group
  # Mono inflates compressed metadata with zlib.
  z

  # SDL2 whole, not as-needed.
  #
  # The P/Invoke table takes the address of each symbol as a WEAK reference (see
  # vita_dl.h), and a weak reference does not cause the linker to pull a member
  # out of a static archive. So every SDL entry point that nothing else in the
  # port happens to call strongly was left unresolved -- 176 of them -- and the
  # managed side got EntryPointNotFoundException for functions that were sitting
  # in libSDL2.a the whole time. SDL_GetPrefPath, reached from Monocle.ErrorLog's
  # static constructor before the game even starts, was the first casualty.
  #
  # Whole-archive is the fix: FNA calls into SDL from managed code, so which
  # entry points are needed is not knowable from the native link graph.
  # Everything the managed side reaches by name, linked whole.
  #
  # The P/Invoke table references each symbol WEAKLY (see vita_dl.h), and a weak
  # reference never pulls a member out of a static archive. Anything the game
  # calls only from managed code therefore has to be forced in: FNA calls SDL and
  # FNA3D, Celeste calls FMOD, and the BCL calls System.Native. None of those
  # appear in the native link graph at all, so the linker has no other reason to
  # include them -- which showed up as EntryPointNotFoundException and
  # "declared in a .def but the native library is not linked into this build".
  -Wl,--whole-archive
  SDL2
  fna3d_gxm
  fmodvita
  faudiostub
  platformshims
  $<$<TARGET_EXISTS:monovita_system_native>:monovita_system_native>
  -Wl,--no-whole-archive

  # The official-FMOD stub: the IMPORTS are weak (see tools/build-fmod-stub.sh), so
  # linking this does not make the modules mandatory for the app to load.
  #
  # --whole-archive IS REQUIRED, and the previous comment here had the reason exactly
  # backwards. It claimed the generated dispatch table "takes the address of every one
  # of these symbols, which is reason enough for the linker to keep them". It is not:
  # the dispatch table declares each one `extern ... __attribute__((weak))`, and a
  # WEAK undefined reference never pulls a member out of a static archive -- the same
  # rule that already forces SDL2/fna3d_gxm/fmodvita above to be whole-archived.
  #
  # So the linker discarded all 478 stubs. The binary had no
  # .vitalink.fstubs.libfmodstudio section at all, every g_fmod_official[].addr was
  # NULL, and the runtime check read that as "the official module is not loaded" --
  # which is also why dropping --whole-archive appeared to fix the SCE-data overflow
  # below. It fixed it by linking nothing.
  -Wl,--whole-archive
  "${MONOVITA_FMOD_STUB}"
  -Wl,--no-whole-archive

  # 64 KiB segment alignment, REQUIRED once the FMOD stub is actually linked.
  #
  # vita-elf-create appends the SCE import and export tables to the end of the first
  # segment, so the gap between segment 0's end and segment 1's start has to hold
  # them. 478 more imports push that to ~8816 bytes.
  #
  # Alignment alone is NOT a guarantee -- the gap is
  # (round_up(segment0_end, 64K) - segment0_end), i.e. anywhere from 0 to 65535
  # depending on where the code happens to end. src/common/velf_pad.c is what makes
  # it deterministic by pushing segment 0's end past a boundary, and
  # scripts/check-velf-gap.py verifies the result so an unlucky code size reports
  # itself in plain words instead of aborting inside vita-elf-create.
  -Wl,-z,max-page-size=0x10000

  ${VITA_COMMON_LIBS}
)

vita_create_self(celeste-vita.self celeste-vita UNSAFE)

# The runtime's own managed files ship inside the VPK, never in the player's
# data directory: the Mono BCL because the runtime must be paired with a corlib
# it agrees with, and the Steamworks stub because it is our code, not the
# game's. Both are produced by scripts/ before this point.
#
#   app0:mono/4.5/*.dll   the BCL closure Celeste needs (see scripts/stage-bcl.py)
#   app0:managed/*.dll    the Steamworks.NET stub (see src/steamstub/)
set(CV_VPK_FILES)
if(CV_VENEZIA_AUDIO)
  list(APPEND CV_VPK_FILES
    FILE "${CV_AUDIO_MODULE_DIR}/worker-provider.skprx" "audio/worker-provider.skprx"
    FILE "${CV_AUDIO_MODULE_DIR}/worker-client.suprx" "audio/worker-client.suprx"
    FILE "${CV_ROOT}/src/venezia-vorbis/vendor/tremor/COPYING" "licenses/Tremor.txt"
    FILE "${CV_ROOT}/src/venezia-vorbis/vendor/ogg/COPYING" "licenses/libogg.txt")
endif()
file(GLOB CV_BCL_FILES "${CV_ROOT}/dist/bcl/*")
foreach(f ${CV_BCL_FILES})
  get_filename_component(n "${f}" NAME)
  list(APPEND CV_VPK_FILES FILE "${f}" "mono/4.5/${n}")
endforeach()
# NOTE: this glob is evaluated at CONFIGURE time, so a newly built assembly is
# not packaged until CMake is re-run. Adding CelesteVitaContent.dll silently
# produced a VPK without it, and the runtime would then report the hook as
# missing rather than as broken. Re-run `cmake -S . -B build` after adding one.
file(GLOB CV_MANAGED_FILES "${CV_ROOT}/dist/managed/*.dll")
foreach(f ${CV_MANAGED_FILES})
  get_filename_component(n "${f}" NAME)
  list(APPEND CV_VPK_FILES FILE "${f}" "managed/${n}")
endforeach()
# Precompiled images that contain no game code (scripts/build-aot.sh --ship):
# the port's hook assembly and its compiled hooks. The loader also looks in
# app0:aot/ when ux0:data/Celeste/aot/ has no image. Same configure-time caveat.
file(GLOB CV_AOT_FILES "${CV_ROOT}/dist/aot/*")
foreach(f ${CV_AOT_FILES})
  get_filename_component(n "${f}" NAME)
  list(APPEND CV_VPK_FILES FILE "${f}" "aot/${n}")
endforeach()

list(LENGTH CV_BCL_FILES CV_BCL_COUNT)
if(CV_BCL_COUNT EQUAL 0)
  message(WARNING
    "launcher: dist/bcl is empty -- run scripts/stage-bcl.py, or the VPK will "
    "ship without a Mono class library and the runtime will not start.")
endif()

# Ask the system for the extra memory budget.
#
# ATTRIBUTE2 in param.sfo selects the application memory layout, and value 12 is
# the one homebrew uses to get roughly 26 MiB more usable RAM. This port is
# memory-starved in a way that is documented throughout docs/mono-port.md -- the
# managed heap, the C heap, the Mono BCL, the audio banks and every render target
# not in CDRAM all come out of one USER_RW partition that has been measured down
# to 13 MiB free -- so this is not a speculative nicety.
#
# VERIFY, DO NOT ASSUME: the launcher already logs "free USER_RW" every ten
# seconds, so the effect is directly observable. If that number does not move,
# the attribute did not take and the flag should come back out rather than sit
# here looking like it works.
set(VITA_MKSFOEX_FLAGS "${VITA_MKSFOEX_FLAGS} -d ATTRIBUTE2=12")

# LiveArea assets: the bubble icon, background and template.
#
# COMMITTED, not staged from the player's install. An earlier version generated
# these at package time to keep game artwork out of the VPK, on the reading that
# the port must ship "runtime only". That was the wrong trade twice over: it made
# a homescreen icon depend on having a Celeste install and an image resizer
# present, and the project's position -- from the person who worked on the WASM
# port, where UI images were likewise redistributed with the developers'
# knowledge -- is that bundling interface chrome is fine.
#
# The distinction that does still hold: game CONTENT (atlases, audio banks, maps)
# is converted from the player's own install by tools/package.py, because it is
# large, it is the game, and only the toolchain can do that conversion. UI chrome
# is a few kilobytes and ships here.
set(CV_SCESYS_FILES)
file(GLOB_RECURSE CV_SCESYS "${CV_ROOT}/assets/sce_sys/*")
# The directory carries its own README (the indexed-PNG requirement is not
# guessable), and documentation has no business inside the installed app.
list(FILTER CV_SCESYS EXCLUDE REGEX "\\.md$")
# Nor do the editor and Finder droppings that appear in an art directory somebody is
# actually working in: a .DS_Store had already found its way into sce_sys/livearea/,
# and a GLOB_RECURSE happily ships whatever is sitting there.
list(FILTER CV_SCESYS EXCLUDE REGEX "(^|/)\\.[^/]*$")
foreach(f ${CV_SCESYS})
  file(RELATIVE_PATH rel "${CV_ROOT}/assets/sce_sys" "${f}")
  list(APPEND CV_SCESYS_FILES FILE "${f}" "sce_sys/${rel}")
endforeach()
# Fail the build rather than the install.
#
# A LiveArea PNG that is not 8-bit indexed is rejected by the Vita installer with
# 0x8010113D, an error that says nothing about the format, on images that look
# correct everywhere else. Checking here turns a puzzling install failure into a
# build failure that names the file and the fix.
execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env python3
          "${CV_ROOT}/tools/check-livearea.py" "${CV_ROOT}/assets/sce_sys"
  RESULT_VARIABLE CV_LIVEAREA_RC
  OUTPUT_VARIABLE CV_LIVEAREA_OUT
  ERROR_VARIABLE  CV_LIVEAREA_OUT)
if(NOT CV_LIVEAREA_RC EQUAL 0)
  message(FATAL_ERROR "LiveArea assets would be rejected by the installer:\n${CV_LIVEAREA_OUT}")
endif()
message(STATUS "${CV_LIVEAREA_OUT}")

list(LENGTH CV_SCESYS CV_SCESYS_COUNT)
if(CV_SCESYS_COUNT EQUAL 0)
  message(WARNING
    "launcher: assets/sce_sys is empty -- the VPK will ship with no icon or "
    "LiveArea and the system will draw a default bubble.")
endif()

vita_create_vpk(celeste-vita.vpk "${CV_TITLEID}" celeste-vita.self
  VERSION "${CV_VERSION}"
  NAME "${CV_APPNAME}"
  FILE "${CMAKE_BINARY_DIR}/src/assetprep/celeste-prepare.self" "celeste-prepare.self"
  FILE "${CV_EXT}/assetprep/lame-3.100/COPYING" "licenses/LAME.txt"
  FILE "${CV_EXT}/assetprep/tinyxml2/LICENSE.txt" "licenses/tinyxml2.txt"
  ${CV_VPK_FILES}
  ${CV_SCESYS_FILES}
)
add_dependencies(celeste-vita.vpk-vpk celeste-prepare.self-self)
if(CV_VENEZIA_AUDIO)
  add_dependencies(celeste-vita.vpk-vpk worker-provider.skprx-self worker-client.suprx-self)
endif()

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
target_compile_options(celeste-vita PRIVATE -fno-short-enums)
