# Shared compile settings for every Vita target in this project.
#
# Cortex-A9: armv7-a + VFPv3-D16 + NEON, hard-float ABI (vitasdk default).
# -mword-relocations is required: vita-elf-create cannot handle movw/movt
# relocation pairs against absolute symbols, and the SCE ELF format needs
# plain word relocs for its relocation table.
set(VITA_ARCH_FLAGS "-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard -mword-relocations -fno-optimize-sibling-calls")

# Every Vita executable links this: it pads the read-only segment so
# vita-elf-create has room for its SCE metadata. See src/common/velf_pad.c.
set(VITA_VELF_PAD "${CMAKE_CURRENT_LIST_DIR}/../src/common/velf_pad.c")

set(CMAKE_C_FLAGS   "${CMAKE_C_FLAGS} ${VITA_ARCH_FLAGS} -Wall -Wno-unused-variable -Wno-unused-but-set-variable")
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} ${VITA_ARCH_FLAGS} -fno-exceptions -fno-rtti")

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(CMAKE_C_FLAGS_RELEASE "-O2 -g")
set(CMAKE_CXX_FLAGS_RELEASE "-O2 -g")

# The full link set for an executable.
#
# These archives depend on each other in both directions -- SDL2's Vita backend
# pulls in vitaGL and SceIme, vitaGL and vitaShaRK both call into
# SceShaccCg, and SceShaccCgExt patches that module through taihen -- so the
# whole set goes inside a link group and the order stops mattering. vitaGL is
# never initialised (FNA3D owns the GXM context) but SDL references its
# symbols; its shader preprocessor is C++ and its math is libmathneon.
set(VITA_COMMON_LIBS
  -Wl,--start-group
  SDL2
  vitashark
  vitaGL
  mathneon
  stdc++
  SceShaccCgExt
  SceShaccCg_stub
  taihen_stub
  SceGxm_stub
  SceDisplay_stub
  SceSysmodule_stub
  SceCtrl_stub
  SceTouch_stub
  SceAudio_stub
  SceAudioIn_stub
  SceIme_stub
  SceKernelDmacMgr_stub
  SceCommonDialog_stub
  SceAppMgr_stub
  SceAppUtil_stub
  SceMotion_stub
  SceHid_stub
  SceIofilemgr_stub
  SceRtc_stub
  # Reading the system's confirm/cancel button assignment out of /CONFIG/SYSTEM,
  # so menus follow the console's own convention rather than Celeste's hardcoded
  # cross-confirm. See vita_settings_circle_confirm.
  SceRegistryMgr_stub
  # Loading the official FMOD modules at runtime; see probe_fmod_modules.
  SceKernelModulemgr_stub
  SceProcessmgr_stub
  ScePower_stub
  SceFios2_stub
  m
  -Wl,--end-group
)
