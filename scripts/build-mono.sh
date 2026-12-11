#!/usr/bin/env bash
# build-mono.sh — cross-build the Mono 6.12 runtime for arm-vita-eabi.
#
# Resumable by design: every expensive phase is stamped, so re-running picks up
# where the last run stopped. Force a phase again with, e.g.
#     MONOVITA_FORCE=autogen ./scripts/build-mono.sh
#     MONOVITA_FORCE=configure ./scripts/build-mono.sh
#     MONOVITA_FORCE=all ./scripts/build-mono.sh
#
# IMPORTANT: CFLAGS/CPPFLAGS are substituted into the generated Makefiles at
# configure time. Editing them in this script and re-running only `make` has no
# effect -- you must MONOVITA_FORCE=configure. (This bit us once: -DSSIZE_MAX was
# added and the identical error reappeared.)
#
# Read docs/mono-port.md first — it records the current build status, the exact
# next blocker, and what is known not to work. This script does not pretend the
# build succeeds; it stops at the first real error and says which phase failed.

set -uo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"

MONO_SRC="$ROOT/ext/mono"
# Our own build tree. NOT $ROOT/build — that is the shared Vita CMake build
# directory and belongs to another component.
BUILD="${MONOVITA_BUILD:-$ROOT/work/mono/build}"
PREFIX="${MONOVITA_PREFIX:-$ROOT/work/mono/install}"
STAMPS="$BUILD/.stamps"

VITASDK="${VITASDK:-/usr/local/vitasdk}"
TARGET_TRIPLE=arm-vita-eabi
JOBS="${JOBS:-$( (command -v nproc >/dev/null && nproc) || sysctl -n hw.ncpu 2>/dev/null || echo 4 )}"

FORCE="${MONOVITA_FORCE:-}"

log()  { printf '\033[1;34m[build-mono]\033[0m %s\n' "$*" >&2; }
warn() { printf '\033[1;33m[build-mono] warning:\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31m[build-mono] error:\033[0m %s\n' "$*" >&2; exit 1; }

stamped () { [ -f "$STAMPS/$1" ] && [ "$FORCE" != "all" ] && [ "$FORCE" != "$1" ]; }
stamp   () { mkdir -p "$STAMPS"; date -u +%Y-%m-%dT%H:%M:%SZ > "$STAMPS/$1"; }

# --------------------------------------------------------------- preflight
[ -d "$VITASDK/bin" ] || die "VITASDK not found at $VITASDK"
export PATH="$VITASDK/bin:$PATH"
command -v "$TARGET_TRIPLE-gcc" >/dev/null || die "$TARGET_TRIPLE-gcc not on PATH"

if [ ! -d "$MONO_SRC/.git" ]; then
  die "ext/mono missing. Run scripts/fetch-mono.sh first."
fi

for t in autoconf automake aclocal; do
  command -v "$t" >/dev/null || die "$t not found (needed to generate configure)"
done
# libtool installs as glibtoolize on macOS via Homebrew.
LIBTOOLIZE="$(command -v libtoolize || command -v glibtoolize || true)"
[ -n "$LIBTOOLIZE" ] || die "libtoolize/glibtoolize not found"

mkdir -p "$BUILD" "$PREFIX" "$STAMPS"

# --------------------------------------------------------------- toolchain
# Kept byte-identical to cmake/vita.cmake's VITA_ARCH_FLAGS so that objects
# from the Mono build and objects from src/*/ are ABI-compatible. If you change
# one, change the other; a mismatch in -mfloat-abi in particular produces a
# link that succeeds and a binary that computes garbage.
#
#   -march=armv7-a -mtune=cortex-a9   the Vita's CPU
#   -mfpu=neon -mfloat-abi=hard       VFPv3-D16 + NEON, hard-float ABI
#   -mword-relocations                vita-elf-create cannot process movw/movt
#                                     relocation pairs; it needs plain word
#                                     relocs for the SCE relocation table.
#                                     Non-negotiable for anything that links
#                                     into a .velf.
#   -fno-optimize-sibling-calls       keeps frames on the stack so Mono's stack
#                                     walker (and our crash reports) can see
#                                     them. Mono's unwinder relies on being
#                                     able to find the caller.
ARCH_FLAGS="-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard -mword-relocations -fno-optimize-sibling-calls"

# GCC 15 defaults to -std=gnu23, which makes several things that Mono 6.12 (a
# 2020 codebase) does into hard errors rather than warnings:
#   * implicit function declarations         (removed from C99 on, error in C23)
#   * K&R / no-prototype function definitions ("()" now means "(void)")
#   * implicit int
# Mono has these in eglib, in libgc leftovers, and in configure's own test
# programs. Two separate things are needed:
#   -std=gnu11        put the language back where the code was written
#   -Wno-error=...    belt and braces for the cases -std does not cover
# This is preferable to patching several hundred call sites, and it is exactly
# the flag set the code was originally compiled with.
COMPAT_FLAGS="-std=gnu11"
COMPAT_FLAGS="$COMPAT_FLAGS -Wno-implicit-function-declaration"
COMPAT_FLAGS="$COMPAT_FLAGS -Wno-implicit-int"
COMPAT_FLAGS="$COMPAT_FLAGS -Wno-int-conversion"
COMPAT_FLAGS="$COMPAT_FLAGS -Wno-incompatible-pointer-types"
COMPAT_FLAGS="$COMPAT_FLAGS -Wno-return-mismatch"
COMPAT_FLAGS="$COMPAT_FLAGS -Wno-deprecated-non-prototype"
COMPAT_FLAGS="$COMPAT_FLAGS -Wno-builtin-declaration-mismatch"

# src/monovita/include must come BEFORE the sysroot so that our shim
# <sys/mman.h> is found. There is no newlib <sys/mman.h> to shadow, but the
# ordering is what makes the shim work at all, so state it explicitly.
# See src/monovita/include/sys/mman.h for why HAVE_MMAP must be on.
MONOVITA_INC="$ROOT/src/monovita/include"

export CC="$TARGET_TRIPLE-gcc"
export CXX="$TARGET_TRIPLE-g++"
export AR="$TARGET_TRIPLE-ar"
export RANLIB="$TARGET_TRIPLE-ranlib"
export STRIP="$TARGET_TRIPLE-strip"
export LD="$TARGET_TRIPLE-ld"
export AS="$TARGET_TRIPLE-as"
export NM="$TARGET_TRIPLE-nm"
export OBJDUMP="$TARGET_TRIPLE-objdump"

# SSIZE_MAX: newlib's <limits.h> does not define it, and mono/sgen/sgen-los.c:430
# uses it. Defining it here rather than patching is exact, not a guess:
# SSIZE_MAX is the maximum of ssize_t, which is the signed counterpart of size_t,
# and __PTRDIFF_MAX__ is GCC's own value for exactly that width on this target.
# Verified that SSIZE_MAX is the ONLY limits macro Mono uses that newlib lacks --
# PATH_MAX, MAXPATHLEN, NAME_MAX and IOV_MAX are all present.
export CPPFLAGS="-I$MONOVITA_INC -I$VITASDK/$TARGET_TRIPLE/include -D__vita__=1"
export CPPFLAGS="$CPPFLAGS -DSSIZE_MAX=__PTRDIFF_MAX__"

# PATH_MAX: vitasdk's <limits.h> does contain
#     #ifndef PATH_MAX
#     #define PATH_MAX 4096
#     #endif
# (limits.h:145) but that block sits inside an outer conditional that this
# target does not satisfy, so including <limits.h> alone leaves it undefined and
# mono/metadata/w32file-unix-glob.c:117 fails. Because the header's own
# definition is #ifndef-guarded, defining it here cannot collide -- and 4096 is
# the value that header would have used, not a number we invented.
export CPPFLAGS="$CPPFLAGS -DPATH_MAX=4096"
export CFLAGS="$ARCH_FLAGS $COMPAT_FLAGS -O2 -g -fno-strict-aliasing"
export CXXFLAGS="$ARCH_FLAGS -O2 -g -fno-strict-aliasing -fno-exceptions -fno-rtti"
export LDFLAGS="-L$VITASDK/$TARGET_TRIPLE/lib"
# newlib splits these out; Mono's configure link tests need them or every
# AC_CHECK_FUNC fails for the wrong reason and poisons the cache.
export LIBS="-lpthread -lm -lc"

# ---------------------------------------------------------------- autogen
if stamped autogen; then
  log "autogen: already done (stamp present)"
else
  log "autogen: generating configure (autoreconf)"
  # We invoke autoreconf directly rather than mono's autogen.sh, because
  # autogen.sh runs ./configure straight afterwards in the source tree and we
  # configure out-of-tree with our own flags.
  #
  # But autogen.sh does one thing that is NOT autoreconf's job and that the
  # build cannot do without (autogen.sh:131):
  #
  #     cat mono/mini/Makefile.am.in > mono/mini/Makefile.am
  #
  # mono/mini ships only a Makefile.am.in. Without this copy, automake fails
  # with "required file 'mono/mini/Makefile.in' not found" -- and, crucially,
  # autoconf has already produced a working ./configure by then, so a naive
  # `[ -x configure ]` check reports success while every Makefile.in is
  # missing and the build dies much later for an unrelated-looking reason.
  # That is exactly the trap this script fell into once; hence the strict
  # verification below.
  cp "$MONO_SRC/mono/mini/Makefile.am.in" "$MONO_SRC/mono/mini/Makefile.am" \
    || die "cannot create mono/mini/Makefile.am from Makefile.am.in"

  # NOTE ON TOOL VERSIONS: this tree expects autoconf 2.6x and automake 1.16.
  # Newer autoconf emits many "macro is obsolete" warnings for AC_TRY_COMPILE /
  # AC_HEADER_STDC / AC_CANONICAL_SYSTEM. Those are warnings, not errors, and
  # are expected -- verified working with autoconf 2.73 / automake 1.18.1 /
  # libtool 2.6.2.
  ( cd "$MONO_SRC" && \
    ACLOCAL_FLAGS="-I m4" NOCONFIGURE=1 autoreconf -i -f -v ) > "$BUILD/autogen.log" 2>&1
  ag_rc=$?
  grep -viE "warning:|autoupdate|expanded from|the top level" "$BUILD/autogen.log" | tail -20 >&2 || true

  # Strict verification. autoconf runs before automake, so ./configure existing
  # proves nothing about whether automake succeeded.
  autogen_bad=0
  [ "$ag_rc" -eq 0 ] || { warn "autoreconf exited $ag_rc"; autogen_bad=1; }
  for f in configure mono/mini/Makefile.in mono/utils/Makefile.in \
           mono/metadata/Makefile.in mono/sgen/Makefile.in Makefile.in; do
    if [ ! -f "$MONO_SRC/$f" ]; then
      warn "autogen: missing $f"
      autogen_bad=1
    fi
  done
  if [ "$autogen_bad" -ne 0 ]; then
    warn "last 30 lines of $BUILD/autogen.log:"
    tail -30 "$BUILD/autogen.log" >&2
    die "autogen incomplete"
  fi
  stamp autogen
fi

# ------------------------------------------------------------ config.cache
# arm-vita-eabi cannot run its own binaries on the build host, so every
# AC_RUN_IFELSE has to be answered up front. Autoconf also mis-detects a good
# number of AC_CHECK_FUNCs because newlib *declares* things it does not define,
# or because the link test succeeds against a stub that always returns ENOSYS.
#
# Each entry below is a deliberate answer, not a guess. Where the reason is not
# obvious it is written down.
CACHE="$BUILD/vita-config.cache"
# The cache is REGENERATED whenever configure is going to run, never reused
# across a flag change. Autoconf compares the CPPFLAGS/CFLAGS recorded in the
# cache against the current environment and hard-errors on a mismatch:
#
#   configure: error: 'CPPFLAGS' has changed since the previous run:
#   configure: error: changes in the environment can compromise the build
#
# Every entry below is hand-written rather than probed, so regenerating costs
# nothing and removes a whole class of stale-cache confusion. (This is why
# there is no separate `cache` stamp: it is part of the configure phase.)
if stamped configure; then
  log "config cache: configure is already done; leaving $CACHE alone"
else
  log "config cache: (re)seeding $CACHE"
  rm -f "$CACHE"
  cat > "$CACHE" <<'CACHEEOF'
# Seeded by scripts/build-mono.sh. Delete to re-probe (most entries cannot be
# probed at all when cross-compiling, so expect configure to fail if you do).

# --- things that cannot be run on the build machine -------------------
ac_cv_func_malloc_0_nonnull=${ac_cv_func_malloc_0_nonnull=yes}
ac_cv_func_realloc_0_nonnull=${ac_cv_func_realloc_0_nonnull=yes}
ac_cv_func_memcmp_working=${ac_cv_func_memcmp_working=yes}
# ARMv7 is little-endian in every configuration the Vita ships.
ac_cv_c_bigendian=${ac_cv_c_bigendian=no}
# LP32.
ac_cv_sizeof_void_p=${ac_cv_sizeof_void_p=4}
ac_cv_sizeof_int=${ac_cv_sizeof_int=4}
ac_cv_sizeof_long=${ac_cv_sizeof_long=4}
ac_cv_sizeof_long_long=${ac_cv_sizeof_long_long=8}
ac_cv_sizeof_size_t=${ac_cv_sizeof_size_t=4}

# --- no processes ------------------------------------------------------
# There is no fork, no exec, no wait. Mono's process support must be off or it
# will compile calls that cannot link.
ac_cv_func_fork=${ac_cv_func_fork=no}
ac_cv_func_vfork=${ac_cv_func_vfork=no}
ac_cv_func_execv=${ac_cv_func_execv=no}
ac_cv_func_execve=${ac_cv_func_execve=no}
ac_cv_func_execvp=${ac_cv_func_execvp=no}
ac_cv_func_waitpid=${ac_cv_func_waitpid=no}
ac_cv_func_wait4=${ac_cv_func_wait4=no}
ac_cv_func_system=${ac_cv_func_system=no}
ac_cv_func_popen=${ac_cv_func_popen=no}
ac_cv_func_getpwuid_r=${ac_cv_func_getpwuid_r=no}
ac_cv_func_getpwnam_r=${ac_cv_func_getpwnam_r=no}

# --- no signals --------------------------------------------------------
# newlib declares sigaction and friends and links against stubs that fail at
# runtime. Letting configure believe they work is how you get a runtime that
# builds and then hangs in the GC, so answer no.
ac_cv_func_sigaction=${ac_cv_func_sigaction=no}
ac_cv_func_sigaltstack=${ac_cv_func_sigaltstack=no}
ac_cv_func_sigprocmask=${ac_cv_func_sigprocmask=no}
ac_cv_func_pthread_kill=${ac_cv_func_pthread_kill=no}
ac_cv_func_kill=${ac_cv_func_kill=no}
ac_cv_header_signal_h=${ac_cv_header_signal_h=yes}

# --- no dynamic loader -------------------------------------------------
ac_cv_header_dlfcn_h=${ac_cv_header_dlfcn_h=no}
ac_cv_func_dlopen=${ac_cv_func_dlopen=no}
ac_cv_lib_dl_dlopen=${ac_cv_lib_dl_dlopen=no}

# --- memory ------------------------------------------------------------
# HAVE_MMAP must be yes. Not because the Vita has mmap -- it does not -- but
# because src/monovita provides mmap/munmap/mprotect/madvise and a
# <sys/mman.h> shim, and because Mono's no-mmap fallback for mono_valloc
# asserts `addr == NULL` (mono-mmap.c:497) while mono-codeman.c:136 passes a
# non-NULL placement hint on every chunk after the first. With HAVE_MMAP off
# the JIT aborts as soon as it needs a second code chunk.
ac_cv_func_mmap=${ac_cv_func_mmap=yes}
ac_cv_func_mmap_fixed_mapped=${ac_cv_func_mmap_fixed_mapped=yes}
ac_cv_func_munmap=${ac_cv_func_munmap=yes}
ac_cv_func_mprotect=${ac_cv_func_mprotect=yes}
ac_cv_func_madvise=${ac_cv_func_madvise=yes}
ac_cv_header_sys_mman_h=${ac_cv_header_sys_mman_h=yes}
ac_cv_func_shm_open=${ac_cv_func_shm_open=no}
ac_cv_func_mincore=${ac_cv_func_mincore=no}
ac_cv_func_mkstemp=${ac_cv_func_mkstemp=no}

# --- misc absent POSIX -------------------------------------------------
ac_cv_func_sysconf=${ac_cv_func_sysconf=no}
ac_cv_func_getrusage=${ac_cv_func_getrusage=no}
ac_cv_func_getrlimit=${ac_cv_func_getrlimit=no}
ac_cv_func_setrlimit=${ac_cv_func_setrlimit=no}
ac_cv_func_sched_getaffinity=${ac_cv_func_sched_getaffinity=no}
ac_cv_func_sched_setaffinity=${ac_cv_func_sched_setaffinity=no}
ac_cv_func_backtrace_symbols=${ac_cv_func_backtrace_symbols=no}
ac_cv_func_gethostbyname=${ac_cv_func_gethostbyname=no}
ac_cv_func_getaddrinfo=${ac_cv_func_getaddrinfo=no}
ac_cv_func_socketpair=${ac_cv_func_socketpair=no}
ac_cv_func_pipe=${ac_cv_func_pipe=no}
ac_cv_func_poll=${ac_cv_func_poll=no}
ac_cv_func_epoll_create=${ac_cv_func_epoll_create=no}
ac_cv_func_kqueue=${ac_cv_func_kqueue=no}
ac_cv_func_inotify_init=${ac_cv_func_inotify_init=no}
ac_cv_func_statvfs=${ac_cv_func_statvfs=no}
ac_cv_func_statfs=${ac_cv_func_statfs=no}
ac_cv_func_realpath=${ac_cv_func_realpath=no}
ac_cv_func_readlink=${ac_cv_func_readlink=no}
ac_cv_func_symlink=${ac_cv_func_symlink=no}
ac_cv_func_getdtablesize=${ac_cv_func_getdtablesize=no}
ac_cv_func_strerror_r=${ac_cv_func_strerror_r=no}

# --- present and used --------------------------------------------------
ac_cv_func_clock_gettime=${ac_cv_func_clock_gettime=yes}
ac_cv_func_gettimeofday=${ac_cv_func_gettimeofday=yes}
ac_cv_func_nanosleep=${ac_cv_func_nanosleep=yes}
ac_cv_func_localtime_r=${ac_cv_func_localtime_r=yes}
ac_cv_func_strtok_r=${ac_cv_func_strtok_r=yes}
ac_cv_header_pthread_h=${ac_cv_header_pthread_h=yes}
ac_cv_func_pthread_mutex_timedlock=${ac_cv_func_pthread_mutex_timedlock=no}
ac_cv_func_pthread_attr_setstacksize=${ac_cv_func_pthread_attr_setstacksize=yes}
ac_cv_func_pthread_attr_getstack=${ac_cv_func_pthread_attr_getstack=yes}
ac_cv_func_pthread_getattr_np=${ac_cv_func_pthread_getattr_np=no}
ac_cv_func_pthread_setname_np=${ac_cv_func_pthread_setname_np=no}
ac_cv_func_pthread_get_stacksize_np=${ac_cv_func_pthread_get_stacksize_np=no}
ac_cv_func_pthread_jit_write_protect_np=${ac_cv_func_pthread_jit_write_protect_np=no}

# --- headers -----------------------------------------------------------
# GUIDING PRINCIPLE, learned the hard way on this port:
#
#   A header entry is a statement of FACT -- does the file exist and compile.
#   A function entry is a statement of CAPABILITY -- does calling it work.
#
# Report headers truthfully and control behaviour through the function entries
# and the configure flags. Lying about a header ("we have no sockets, so say
# sys/socket.h is missing") does not disable the feature; it makes the feature's
# code compile against types that are then undefined. That is exactly how this
# build hit
#
#   mono/utils/networking.h:82:32: error: field 'v4' has incomplete type
#
# -- networking.h guards its #include <netinet/in.h> on HAVE_NETINET_IN_H, so
# claiming the header was absent left struct in_addr undeclared while still
# compiling every struct that embeds it. All 9 of the entries below that were
# originally guessed "no" were verified against the real sysroot by compiling
# `#include <hdr>` with arm-vita-eabi-gcc; vitasdk ships far more of the BSD
# socket surface (declarations, at least) than expected.
ac_cv_header_sys_wait_h=${ac_cv_header_sys_wait_h=yes}
ac_cv_header_sys_socket_h=${ac_cv_header_sys_socket_h=yes}
ac_cv_header_netdb_h=${ac_cv_header_netdb_h=yes}
ac_cv_header_netinet_in_h=${ac_cv_header_netinet_in_h=yes}
ac_cv_header_arpa_inet_h=${ac_cv_header_arpa_inet_h=yes}
ac_cv_header_sys_resource_h=${ac_cv_header_sys_resource_h=yes}
ac_cv_header_elf_h=${ac_cv_header_elf_h=yes}
ac_cv_header_langinfo_h=${ac_cv_header_langinfo_h=yes}
ac_cv_header_iconv_h=${ac_cv_header_iconv_h=yes}
# Verified genuinely absent:
ac_cv_header_sys_ipc_h=${ac_cv_header_sys_ipc_h=no}
ac_cv_header_sys_sem_h=${ac_cv_header_sys_sem_h=no}
ac_cv_header_sys_mount_h=${ac_cv_header_sys_mount_h=no}
ac_cv_header_sys_syscall_h=${ac_cv_header_sys_syscall_h=no}
ac_cv_header_sys_sysctl_h=${ac_cv_header_sys_sysctl_h=no}
ac_cv_header_execinfo_h=${ac_cv_header_execinfo_h=no}
# ucontext.h absent is load-bearing: it is why arm_ucontext and the
# UCONTEXT_REG_* accessors do not exist, and why patches/mono/0005 is needed.
ac_cv_header_ucontext_h=${ac_cv_header_ucontext_h=no}
ac_cv_header_link_h=${ac_cv_header_link_h=no}
# Verified present:
ac_cv_header_sys_param_h=${ac_cv_header_sys_param_h=yes}
ac_cv_header_alloca_h=${ac_cv_header_alloca_h=yes}
ac_cv_header_unistd_h=${ac_cv_header_unistd_h=yes}
ac_cv_header_dirent_h=${ac_cv_header_dirent_h=yes}

# --- functions that LINK but do not WORK -------------------------------
# These all resolve at link time against newlib stubs that fail at run time
# (verified by link-testing each symbol against libc/libm/libpthread). Answering
# "yes" would produce a runtime that builds and then misbehaves in ways that are
# very hard to attribute, so they stay "no" above and here:
#
#   fork, execve, system, kill, pthread_kill  newlib stubs; no processes and no
#                                             signal delivery on this platform
#   getrlimit, setrlimit, getrusage           stubs; no resource accounting
#   getaddrinfo, gethostbyname, poll, pipe,   declared and linkable, but real
#   socketpair, statvfs, realpath, mkstemp    networking is sceNet, a wholly
#                                             different API, and Celeste needs
#                                             none of it
#   strerror_r, pthread_mutex_timedlock       linkable; unused by us
#
# sysconf deserves its own note. It links, but mono_pagesize() prefers
# sysconf(_SC_PAGESIZE) when HAVE_SYSCONF is set and falls back to 64 KiB if it
# returns -1 (mono-mmap.c:170-192). The Vita's page size is 4 KiB. A wrong page
# size silently corrupts every alignment assumption in SGen and the code
# manager, so we force the getpagesize() path, which src/monovita/vita_mmap.c
# implements correctly.
ac_cv_func_socket=${ac_cv_func_socket=no}
ac_cv_func_getifaddrs=${ac_cv_func_getifaddrs=no}
ac_cv_func_inet_pton=${ac_cv_func_inet_pton=no}
ac_cv_func_inet_ntop=${ac_cv_func_inet_ntop=no}

# --- timezone ----------------------------------------------------------
# configure.ac:3000-3020 insists on either tm_gmtoff in struct tm or a
# `timezone` variable, and AC_ERRORs out with "unable to find a way to
# determine timezone" if it finds neither. vitasdk's newlib has neither:
# struct tm's gmtoff field is behind #ifdef __TM_GMTOFF which is never defined,
# and the global is spelled `_timezone`, not `timezone`.
#
# Answering yes here is safe, and this is checked rather than assumed: the
# macros the test defines, HAVE_TM_GMTOFF and HAVE_TIMEZONE, are referenced by
# NOTHING in the Mono 6.12 tree --
#     grep -rn "HAVE_TM_GMTOFF\|HAVE_TIMEZONE" --include=*.c --include=*.h .
# returns no hits. The check is vestigial. Defining the macro has no effect on
# a single line of compiled code.
#
# Do NOT "fix" this by adding -D__TM_GMTOFF=tm_gmtoff. That makes our struct tm
# one field longer than the one libc.a was compiled with, so newlib's
# localtime_r would leave tm_gmtoff uninitialised and callers would read
# garbage -- strictly worse than not having the field.
#
# Actual local-time behaviour on the target is a BCL matter, not this: the
# net_4_x TimeZoneInfo reads /etc/localtime via readlink (corlib
# System/TimeZoneInfo.cs:95), which does not exist here, so the runtime reports
# UTC. See docs/mono-port.md.
ac_cv_var_timezone=${ac_cv_var_timezone=yes}
ac_cv_struct_tm_gmtoff=${ac_cv_struct_tm_gmtoff=no}

# --- TLS ---------------------------------------------------------------
# __thread compiles for arm-vita-eabi (verified), but Mono's "fast TLS" path
# emits inline code that reads the thread pointer at a fixed ABI offset, which
# vitasdk's pthread does not promise. Force the portable path.
mono_cv_uscore=${mono_cv_uscore=no}
ac_cv_have_tls=${ac_cv_have_tls=no}
CACHEEOF
fi

# ------------------------------------------------------------- configure
if stamped configure; then
  log "configure: already done (stamp present)"
else
  log "configure: running (build=$( "$MONO_SRC/config.guess" 2>/dev/null || echo unknown ), host=$TARGET_TRIPLE)"
  BUILD_TRIPLE="$( "$MONO_SRC/config.guess" 2>/dev/null || echo x86_64-apple-darwin )"

  # Why each flag:
  #
  #  --host / --build            cross-compiling; the arm*-vita* host case is
  #                              added by patches/mono/0001.
  #  --prefix                    our own staging dir, never /usr/local.
  #  --disable-shared            no dynamic loader on Vita, so a .so would be
  #  --enable-static             unloadable. Everything must be one archive.
  #  --with-sgen=yes             SGen is the only GC we can support: Boehm needs
  #  --disable-boehm             signal-based thread suspension.
  #  --enable-cooperative-suspend  the whole reason this port is possible. Gives
  #                              MONO_THREADS_SUSPEND_FULL_COOP, so the GC stops
  #                              threads at explicit safepoints instead of with
  #                              signals. NOTE the spelling: --with-cooperative-gc
  #                              is the deprecated alias and configure warns.
  #  --disable-mcs-build         do not build the managed class libraries here.
  #                              They are architecture-independent and need a
  #                              working host C# compiler; see docs/mono-port.md
  #                              for how the BCL is sourced and why
  #                              MONO_CORLIB_VERSION must match exactly.
  #  --with-profile4_x=no        follows from --disable-mcs-build.
  #  --disable-libraries         ditto.
  #  --without-sigaltstack       no signals, therefore no alternate stack.
  #  --with-tls=pthread          see the cache note above.
  #  --disable-nls               no gettext on the target.
  #  --disable-iconv             newlib has no iconv; Mono falls back to its own
  #  --with-libgdiplus=no        internal UTF-8/UTF-16 conversions.
  #  --disable-btls              BoringTLS is a large C++/asm build that needs
  #                              its own toolchain file; no TLS sockets on Vita.
  #  --disable-dtrace            no dtrace.
  #  --disable-llvm              no LLVM backend.
  #  --enable-minimal=...        trim subsystems that cannot work or that we do
  #                              not need. Explicitly NOT including
  #                              "interpreter" or "jit": we want both, the JIT
  #                              as the primary engine and the interpreter as
  #                              the fallback when vita_codeman_init() fails.
  #  --disable-crash-reporting   the crash reporter forks a helper process.
  #  --disable-executables       we do not want a `mono` binary, only the
  #                              runtime archive that the launcher links.
  # "logging" is deliberately NOT trimmed. It was, and that made the runtime
  # silent exactly where silence costs most: mono_jit_init_version can hang
  # after mapping mscorlib, and with the logger compiled out
  # mono_trace_set_log_handler is a no-op, so there is no way to see which
  # assembly or which step it stopped on. The subsystem is small; being able to
  # trace startup is worth more than its size.
  MINIMAL=attach,profiler,debug,com,shared_perfcounters,sockets,ssa

  # patches/mono/0004 makes configure honour this. Without it, configure's final
  # step recursively clones every submodule under external/ -- several GB of
  # llvm-project, boringssl and aspnetwebstack that a runtime-only build with
  # --disable-mcs-build/--disable-btls/--disable-llvm never touches.
  export MONO_SKIP_SUBMODULE_UPDATE=yes

  ( cd "$BUILD" && "$MONO_SRC/configure" \
      --cache-file="$CACHE" \
      --host="$TARGET_TRIPLE" \
      --build="$BUILD_TRIPLE" \
      --prefix="$PREFIX" \
      --disable-shared \
      --enable-static \
      --with-sgen=yes \
      --disable-boehm \
      --enable-cooperative-suspend \
      --disable-mcs-build \
      --disable-libraries \
      --without-sigaltstack \
      --with-tls=pthread \
      --disable-nls \
      --disable-iconv \
      --with-libgdiplus=no \
      --disable-btls \
      --disable-dtrace \
      --disable-llvm \
      --disable-crash-reporting \
      --disable-executables \
      --enable-minimal="$MINIMAL" \
  ) 2>&1 | tee "$BUILD/configure.log"
  rc=${PIPESTATUS[0]}
  if [ "$rc" -ne 0 ] || [ ! -f "$BUILD/config.h" ]; then
    warn "configure failed (exit $rc). Last 40 lines:"
    tail -40 "$BUILD/configure.log" >&2
    die "see $BUILD/configure.log and $BUILD/config.log"
  fi
  stamp configure
fi

# ------------------------------------------------------------------ make
log "make: building runtime (-j$JOBS)"
# Build only what we need, in dependency order, so a failure deep in a
# subdirectory is attributable. mono/mini is the JIT and is last because it
# depends on everything else.
# mono/Makefile's SUBDIRS is
#   eglib arch utils cil zlib sgen metadata mini dis profiler
# in dependency order, so one recursive make is enough and is what upstream
# expects. An earlier version of this script also invoked mono/utils and
# mono/eglib directly with `|| true` fallbacks, which could hide a real failure
# in eglib behind a successful-looking run.
( cd "$BUILD" && make -j"$JOBS" -C mono 2>&1 ) | tee "$BUILD/make.log"
rc=${PIPESTATUS[0]}

echo
if [ "$rc" -ne 0 ]; then
  warn "make failed (exit $rc)."
  warn "First errors:"
  grep -nE "error:|Error [0-9]|undefined reference" "$BUILD/make.log" | head -20 >&2
  warn "Full log: $BUILD/make.log"
  warn "This is expected while the port is in progress — see docs/mono-port.md"
  warn "for the current blocker list and how to resume."
  exit "$rc"
fi

stamp make
log "runtime objects built. Archives:"
find "$BUILD" -name "libmono*.a" -o -name "libeglib*.a" | sed 's/^/  /' >&2
# eglib is built as a libtool convenience library, so its objects exist but are
# never archived. libmonosgen-2.0.a does not contain them either, which shows up
# as undefined g_* symbols at link time. Archive them here so the launcher has
# something to link.
EGLIB_A="$BUILD/mono/eglib/libeglib.a"
if ls "$BUILD"/mono/eglib/libeglib_la-*.o >/dev/null 2>&1; then
  rm -f "$EGLIB_A"
  "$AR" rcs "$EGLIB_A" "$BUILD"/mono/eglib/libeglib_la-*.o
  log "archived eglib: $EGLIB_A ($(ls -l "$EGLIB_A" | awk '{print $5}') bytes)"
else
  warn "no eglib objects found; the launcher link will fail on g_* symbols"
fi

log "next: link against src/monovita and the launcher"
