# src/monovita — the platform layer that lets the Mono runtime run on PS Vita.
#
# This does NOT build Mono. Mono is an autotools cross-build driven by
# scripts/build-mono.sh, because its configure step cannot reasonably be
# reproduced in CMake (see docs/mono-port.md). What this builds is the ~6 files
# that stand in for the parts of Mono's POSIX platform layer that arm-vita-eabi
# cannot provide, plus the launcher's entry point.
#
# The two halves have different include requirements, which is why there are two
# object libraries rather than one:
#
#   monovita_platform  needs Mono's INTERNAL headers and the generated config.h
#                      from the Mono build tree (vita_thread.c implements
#                      mono_threads_* against MonoThreadInfo).
#   monovita_embed     needs only Mono's PUBLIC embedding headers.
#
# Keeping them separate means the second half still builds when the Mono
# cross-build has not been run yet, which matters while this port is in progress.

cmake_minimum_required(VERSION 3.16)

# ---------------------------------------------------------------- locations
# Where scripts/build-mono.sh put things. Overridable so a CI job can point at
# a prebuilt runtime.
set(MONOVITA_MONO_SRC "${CMAKE_SOURCE_DIR}/ext/mono"
    CACHE PATH "Mono source tree (ext/mono)")
set(MONOVITA_MONO_BUILD "${CMAKE_SOURCE_DIR}/work/mono/build"
    CACHE PATH "Mono cross-build tree, where config.h lives")

# config.h only exists after a successful configure. Its presence is the honest
# test for "has the Mono runtime been configured yet".
if(EXISTS "${MONOVITA_MONO_BUILD}/config.h")
  set(MONOVITA_HAVE_MONO TRUE)
else()
  set(MONOVITA_HAVE_MONO FALSE)
  message(STATUS
    "monovita: ${MONOVITA_MONO_BUILD}/config.h not found — the Mono runtime has "
    "not been cross-built yet. Building only the parts that do not need Mono's "
    "internal headers. Run scripts/build-mono.sh, then re-run cmake. "
    "See docs/mono-port.md.")
endif()

# ------------------------------------------------------- P/Invoke table gen
# Other components add native symbols by shipping their own .def and appending
# it to this list from their own CMakeLists, e.g.
#
#   set(MONOVITA_PINVOKE_DEFS ${MONOVITA_PINVOKE_DEFS}
#       ${CMAKE_CURRENT_SOURCE_DIR}/fna3d_gxm.def CACHE INTERNAL "" FORCE)
#
# No C is edited and no merge conflict is created in this directory.
# Format is documented at the top of vita_pinvoke.def.
set(MONOVITA_PINVOKE_DEFS "${CMAKE_CURRENT_SOURCE_DIR}/vita_pinvoke.def"
    CACHE STRING "List of .def files feeding the static P/Invoke table")

# Appended, NOT added to the default above.
#
# That variable is a CACHE STRING, so set() is a no-op once a build directory
# exists -- adding a second default there looks correct, reconfigures without a
# word, and produces a table missing the new symbols. The managed side then fails
# with a missing-entrypoint error that says nothing about a .def file. Appending
# after the cache read works whether or not the cache is stale.
list(APPEND MONOVITA_PINVOKE_DEFS "${CMAKE_CURRENT_SOURCE_DIR}/vita_settings.def")
list(REMOVE_DUPLICATES MONOVITA_PINVOKE_DEFS)

find_package(Python3 COMPONENTS Interpreter REQUIRED)

set(MONOVITA_PINVOKE_INC "${CMAKE_CURRENT_BINARY_DIR}/gen/vita_pinvoke_table.inc")

add_custom_command(
  OUTPUT  "${MONOVITA_PINVOKE_INC}"
  COMMAND ${Python3_EXECUTABLE}
          "${CMAKE_CURRENT_SOURCE_DIR}/gen_pinvoke.py"
          "${MONOVITA_PINVOKE_INC}"
          ${MONOVITA_PINVOKE_DEFS}
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/gen_pinvoke.py" ${MONOVITA_PINVOKE_DEFS}
  COMMENT "monovita: generating static P/Invoke table"
  VERBATIM)

add_custom_target(monovita_pinvoke_table DEPENDS "${MONOVITA_PINVOKE_INC}")

# ------------------------------------------------------------- include sets
# src/monovita/include MUST come first on the include path: it holds our
# <sys/mman.h> shim, which is what lets mono/utils/mono-mmap.c preprocess at
# all. See that file's header comment.
set(MONOVITA_OWN_INCLUDES
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}")

# Mono's public embedding headers live in the source tree; nothing generated is
# needed for them.
set(MONOVITA_MONO_PUBLIC_INCLUDES "${MONOVITA_MONO_SRC}")

# Mono's internal headers additionally need the generated config.h (build tree)
# and eglib's headers, which are split between source and build trees.
set(MONOVITA_MONO_INTERNAL_INCLUDES
    "${MONOVITA_MONO_BUILD}"                 # config.h
    "${MONOVITA_MONO_SRC}"
    "${MONOVITA_MONO_SRC}/mono"
    "${MONOVITA_MONO_SRC}/mono/eglib"
    "${MONOVITA_MONO_BUILD}/mono/eglib")     # eglib's generated config

# --------------------------------------------------- half 1: no Mono needed
# vita_mmap.c, vita_codeman.c and vita_termios.c talk only to the kernel and to
# each other.
# vita_dl.c needs mono/utils/mono-dl-fallback.h, which is a public header that
# includes only mono-publib.h and compiles standalone (verified), so it belongs
# here too and is buildable before Mono is configured.

# ------------------------------------------------------------ official FMOD ----
#
# A stub for the user-supplied libfmodstudio.suprx, with every C symbol renamed to
# fmodreal_*. src/fmodvita defines the unprefixed FMOD_* names as the fallback and
# both have to coexist in one binary; a Vita import resolves by NID rather than by
# name, so relabelling the stub costs nothing. See tools/build-fmod-stub.sh.
#
# The imports are WEAK: a console without the modules still loads the app, every
# entry is NULL, and vita_dl's resolver keeps handing out the fallback.
set(CV_FMOD_STUB_DIR "${CMAKE_CURRENT_BINARY_DIR}/fmodstub")
set(CV_FMOD_STUB     "${CV_FMOD_STUB_DIR}/libfmodreal_stub.a")
set(CV_FMOD_DISPATCH "${CMAKE_CURRENT_BINARY_DIR}/gen/vita_fmod_official.c")

add_custom_command(
  OUTPUT "${CV_FMOD_STUB}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CV_FMOD_STUB_DIR}"
  COMMAND bash "${CV_ROOT}/tools/build-fmod-stub.sh" "${CV_FMOD_STUB_DIR}"
  DEPENDS "${CV_ROOT}/tools/build-fmod-stub.sh" "${CV_ROOT}/tools/fmod/fmod_studio.yml"
  COMMENT "Building the official-FMOD stub (renamed weak imports)"
  VERBATIM)

add_custom_command(
  OUTPUT "${CV_FMOD_DISPATCH}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/gen"
  COMMAND "${Python3_EXECUTABLE}" "${CV_ROOT}/tools/gen-fmod-nids.py" --dispatch
          > "${CV_FMOD_DISPATCH}"
  DEPENDS "${CV_ROOT}/tools/gen-fmod-nids.py"
  COMMENT "Generating the official-FMOD dispatch table"
  VERBATIM)

add_custom_target(monovita_fmod_stub DEPENDS "${CV_FMOD_STUB}" "${CV_FMOD_DISPATCH}")

# Exported so the launcher can link the stub archive.
set(MONOVITA_FMOD_STUB "${CV_FMOD_STUB}" CACHE INTERNAL "official FMOD weak stub")

add_library(monovita_platform_base OBJECT
  vita_mmap.c
  vita_codeman.c
  vita_termios.c
  vita_mono_platform.c
  vita_prof.c
  vita_managed_prof.c
  vita_sprite_vertices.c
  vita_sprite_hook.c
  vita_sprite_inline.c
  vita_sprite_fast.c
  vita_tile_fast.c
  vita_microbench.c
  vita_aot_loader.c
  vita_settings.c
  vita_fmod_dispatch.c
  vita_fmod_error_limit.c
  vita_fmod_trace.c
  vita_fmod_samples.c
  vita_fmod_at9probe.c
  "${CMAKE_CURRENT_BINARY_DIR}/gen/vita_fmod_official.c"
  vita_dl.c)

add_dependencies(monovita_platform_base monovita_pinvoke_table monovita_fmod_stub)

target_include_directories(monovita_platform_base PRIVATE
  ${MONOVITA_OWN_INCLUDES}
  ${MONOVITA_MONO_PUBLIC_INCLUDES})

# vita_dl.c #includes MONOVITA_PINVOKE_TABLE, so the generated path is passed as
# a macro rather than hardcoded — that keeps generated output in the build tree.
target_compile_definitions(monovita_platform_base PRIVATE
  "MONOVITA_PINVOKE_TABLE=\"${MONOVITA_PINVOKE_INC}\"")

target_compile_options(monovita_platform_base PRIVATE -Wall -Wextra)

# ------------------------------------------- half 2: Mono internals needed
if(MONOVITA_HAVE_MONO)
  # vita_thread.c implements mono_threads_platform_* / mono_native_thread_* and
  # therefore must see MonoThreadInfo, gboolean, MonoNativeThreadId and the
  # USE_POSIX_BACKEND selection from patches/mono/0002. That means config.h.
  add_library(monovita_platform_threads OBJECT vita_thread.c vita_jit_policy.c)

  target_include_directories(monovita_platform_threads PRIVATE
    ${MONOVITA_OWN_INCLUDES}
    ${MONOVITA_MONO_INTERNAL_INCLUDES})

  # Mono 6.12 is 2020-era C and GCC 15 defaults to gnu23. Its internal headers
  # do not survive that, so this half is compiled with the same language level
  # the Mono build itself uses (kept in step with scripts/build-mono.sh's
  # COMPAT_FLAGS).
  target_compile_options(monovita_platform_threads PRIVATE
    -std=gnu11 -Wall
    -Wno-implicit-function-declaration
    -Wno-builtin-declaration-mismatch)

  # mono_boot.c uses only public embedding headers (mono/jit/jit.h and
  # mono/metadata/*). It is grouped here rather than with half 1 because it
  # calls into vita_thread.h, and because a monovita library without the
  # threading layer could not link a working runtime anyway.
  add_library(monovita_embed OBJECT mono_boot.c)

  target_include_directories(monovita_embed PRIVATE
    ${MONOVITA_OWN_INCLUDES}
    ${MONOVITA_MONO_PUBLIC_INCLUDES})

  target_compile_options(monovita_embed PRIVATE -Wall -Wextra)

  # ------------------------------------------------------- the real library
  add_library(monovita STATIC
    $<TARGET_OBJECTS:monovita_platform_base>
    $<TARGET_OBJECTS:monovita_platform_threads>
    $<TARGET_OBJECTS:monovita_embed>)

  # Consumers (the launcher) include mono_boot.h and nothing else.
  target_include_directories(monovita PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

  # The Mono archives produced by scripts/build-mono.sh. Listed explicitly, and
  # in this order, because the runtime, the GC and eglib have circular
  # references that a single pass cannot resolve; the linker group makes the
  # order irrelevant.
  set(MONOVITA_MONO_LIBS "")
  foreach(lib
      "${MONOVITA_MONO_BUILD}/mono/mini/.libs/libmonosgen-2.0.a"
      "${MONOVITA_MONO_BUILD}/mono/eglib/.libs/libeglib.a")
    if(EXISTS "${lib}")
      list(APPEND MONOVITA_MONO_LIBS "${lib}")
    endif()
  endforeach()

  if(MONOVITA_MONO_LIBS)
    target_link_libraries(monovita INTERFACE
      -Wl,--start-group ${MONOVITA_MONO_LIBS} -Wl,--end-group
      pthread m c)
  else()
    message(STATUS
      "monovita: Mono was configured but no libmonosgen-2.0.a / libeglib.a found "
      "under ${MONOVITA_MONO_BUILD}. The runtime compiles but does not yet link; "
      "docs/mono-port.md records the current blocker.")
  endif()

else()
  # Without Mono, expose only what genuinely builds. Deliberately NOT a stub
  # `monovita` target that links: a launcher that links against an empty
  # monovita would build and then do nothing at run time, which is precisely
  # the false green checkmark this port must not produce.
  add_library(monovita_partial STATIC
    $<TARGET_OBJECTS:monovita_platform_base>)
  target_include_directories(monovita_partial PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# ------------------------------------------------- corefx System.Native
# Mono 6.12's BCL routes File.Exists (and the rest of System.IO.FileSystem)
# through Interop.Sys, so System.Native is required for any managed code to run
# at all -- it is not an optional shim. See docs/mono-port.md.
#
# Mono's own build cannot produce it here: configure leaves MONO_NATIVE_CC empty
# for this target, and mono/native/Makefile then invokes libtool with no
# compiler. The sources are present all the same, so they are compiled directly,
# with a hand-written pal_config.h in src/monovita/include standing in for the
# feature detection corefx's CMake would normally do against a host.
set(CV_COREFX_NATIVE "${MONOVITA_MONO_SRC}/external/corefx/src/Native")
if(EXISTS "${CV_COREFX_NATIVE}/Unix/System.Native/pal_io.c")
  add_library(monovita_system_native STATIC
    "${CV_COREFX_NATIVE}/Unix/System.Native/pal_io.c"
    "${CV_COREFX_NATIVE}/Unix/System.Native/pal_errno.c"
    "${CV_COREFX_NATIVE}/Unix/System.Native/pal_string.c"
    "${CV_COREFX_NATIVE}/Unix/System.Native/pal_memory.c"
    "${CV_COREFX_NATIVE}/Unix/System.Native/pal_time.c"
    "${CV_COREFX_NATIVE}/Unix/System.Native/pal_random.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/vita_system_native.c")

  target_include_directories(monovita_system_native PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"     # pal_config.h, poll.h, syslog.h
    "${CV_COREFX_NATIVE}/Unix/System.Native"
    "${CV_COREFX_NATIVE}/Unix/Common")

  # getline is declared by our prelude rather than by patching upstream.
  target_compile_options(monovita_system_native PRIVATE
    -include "${CMAKE_CURRENT_SOURCE_DIR}/include/vita_pal_prelude.h")

  # A separate library, on purpose. The P/Invoke table references every symbol
  # WEAKLY (see vita_dl.h), and a weak reference never pulls a member out of a
  # static archive -- the same trap that left 176 SDL entry points unlinked. So
  # the launcher whole-archives this one, which is only affordable because it is
  # small and contains nothing else.
  set_target_properties(monovita_system_native PROPERTIES
    POSITION_INDEPENDENT_CODE OFF)
else()
  message(WARNING
    "monovita: corefx System.Native sources not found under ${CV_COREFX_NATIVE}; "
    "the runtime will fail with DllNotFoundException: System.Native")
endif()
