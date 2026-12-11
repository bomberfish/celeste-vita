# Mono on the PS Vita

How the user's own unmodified `Celeste.exe` is made to execute on a PlayStation
Vita, what the platform layer in `src/monovita/` does, every Vita-specific
decision and why, the exact state of the build today, and how to pick the work
back up.

Nothing in this port ships game code or assets. The runtime is built from
`mono/mono` (MIT); the game binaries stay on the user's own machine and memory
card.

---

## 1. Why build Mono from source at all

Celeste 1.4.0.0 is a .NET Framework 4.5 assembly referencing `mscorlib`
4.0.0.0, paired with FNA 21.03.05. To run it we need a CLR. The options were:

| Option | Verdict |
| --- | --- |
| **VitaMonoLoader** — the only Mono-on-Vita prior art | Rejected. It reuses Unity's proprietary `mono-vita.suprx`: Mono 2.11, .NET 2.0 profile only, needs a Windows host. The 2.0 profile cannot load a 4.5 assembly. |
| **Mono 6.12 built from source** | Chosen. Last stable release of the last Mono series before the project folded into `dotnet/runtime`. Still has the classic autotools build, the ARM32 JIT, the interpreter, and SGen with cooperative suspend — all four are load-bearing here. |
| **CoreCLR / NativeAOT** | Rejected. No armv7-a (32-bit ARM) support; .NET dropped it. |

We also ship **Mono's own MIT-licensed BCL** rather than the class libraries
from the user's install. Mono checks the corlib/runtime interface version at
startup and refuses to run on a mismatch. The pinned value is

```
MONO_CORLIB_VERSION = 1A5E0066-58DC-428A-B21C-0AD6CDAE2789     (configure.ac:66)
```

so the BCL under `<dataRoot>/lib/mono/4.5` must come from **mono-6.12.0.199**
specifically. It is architecture-independent — it can be copied verbatim out of
an official 6.12.0.199 package. See §8.

---

## 2. The five things the Vita does not have

Everything in `src/monovita/` exists because of one of these. Each was verified
against the real toolchain rather than assumed; the verification is noted.

| Missing | Verified how | Consequence |
| --- | --- | --- |
| `<sys/mman.h>`, `mmap` | file absent from the sysroot | Mono cannot even preprocess `mono-mmap.c` |
| `<dlfcn.h>`, `dlopen` | file absent | no P/Invoke can resolve by name |
| POSIX signals | `sigaction` etc. do not link | signal-based GC suspend is impossible |
| `_POSIX_VERSION` | compiled `#include <unistd.h>` + `#ifdef _POSIX_VERSION #error` — no error | Mono's entire POSIX platform layer silently compiles to nothing |
| `fork`/`exec` | stubs only | no process support, no crash-reporter helper |

Present and used: **pthreads**, 4× Cortex-A9 @ 444 MHz (3 usable by user code),
~340 MB RAM, and — critically — `sceKernelAllocMemBlockForVM` +
`sceKernelOpenVMDomain`, which give genuinely executable memory and therefore
make a **JIT** possible rather than forcing AOT.

The `_POSIX_VERSION` one deserves emphasis because it is the least obvious and
the most far-reaching. `mono-dl-posix.c`, `mono-threads-posix.c` and others are
all wrapped in `#if defined(_POSIX_VERSION)`. On this target they become empty
translation units, so the missing symbols appear at *link* time, far from the
cause. `src/monovita/` supplies replacements for all of them.

---

## 3. What each file does

```
src/monovita/
  include/sys/mman.h    shim header — the reason mono-mmap.c compiles at all
  vita_mmap.c/.h        mmap/munmap/mprotect/madvise over sceKernelAllocMemBlock
  vita_codeman.c/.h     JIT executable memory via the VM domain
  vita_dl.c/.h          P/Invoke resolution against a static symbol table
  vita_thread.c/.h      the threading platform layer
  mono_boot.c/.h        launcher entry point (the launcher includes ONLY mono_boot.h)
  vita_pinvoke.def      the symbol table, in a .def format other components extend
  gen_pinvoke.py        .def -> C
  defs_from_assembly.py reads P/Invoke metadata out of the user's own assemblies
```

### 3.1 Memory — `vita_mmap.c`

`sceKernelAllocMemBlock` is a coarse allocator: one call, one region, freed
whole. Mono wants finer. The file keeps a flat range table (fixed BSS, because
this must work before any heap exists) mapping each memblock to
`{base, size, uid, prot, live_lo, live_hi}`.

Three deliberate decisions:

- **`HAVE_MMAP` must be on**, and the shim header is what makes that possible.
  Not for authenticity — because Mono's *no-mmap* fallback for `mono_valloc`
  does `g_assert (addr == NULL)` (`mono-mmap.c:497`) while `mono-codeman.c:136`
  passes a non-NULL placement hint on every code chunk after the first. With
  the fallback, the JIT aborts as soon as it needs a second chunk.

- **File-backed mapping is implemented as an eager read.** The only file
  mapping Mono needs is `image.c:1557`, which maps a whole assembly
  `READ|PRIVATE` at offset 0 and never writes. For that case "read the bytes
  into anonymous memory" is not an approximation, it is observationally
  identical. Doing it ourselves rather than leaning on Mono's
  `mono_file_map_fileio` fallback keeps ~13 MB of assembly images out of
  newlib's fixed sbrk heap, which the managed allocator also draws on.

- **`mprotect` is bookkeeping only.** There is no user-mode API to change an
  existing mapping's permissions. This is the single largest semantic gap in
  the port — see §6.

`PROT_EXEC` requests are forwarded to the code manager (below). That forwarding
is what lets the JIT work with **no patch to Mono at all**, because both of
Mono's executable-memory paths reach `mono_valloc` → `mmap`:

```
mono/utils/mono-codeman.c:136   codechunk_valloc()   the JIT proper
mono/utils/dlmalloc.c:1316      CALL_MMAP()          dynamic methods
```

### 3.2 JIT memory — `vita_codeman.c`

`sceKernelAllocMemBlockForVM` (max 16 MB per block, per the vitasdk header) plus
`sceKernelOpenVMDomain`. 4 MB slabs, page bitmap, first-fit, honouring Mono's
placement hint so consecutive code chunks stay within ARM's ±32 MB `B`/`BL`
range.

**The icache flush is not optional and is easy to get wrong.** Mono calls
`mono_arch_flush_icache()` after emitting or patching code; on ARM that is
`__builtin___clear_cache()`. On this target that builtin compiles to a bare
`bx lr` — verified:

```
$ arm-vita-eabi-gcc -O2 -c -march=armv7-a ... clear_cache.c
$ arm-vita-eabi-objdump -d clear_cache.o
00000000 <f>:  0: 4770  bx lr
```

Cortex-A9 has a separate, non-coherent instruction cache, so without an explicit
flush the CPU executes stale bytes — nondeterministically and silently.
`sceKernelSyncVMDomain()` is the kernel-provided flush and is what
`vita_codeman_flush_icache()` calls.

### 3.3 P/Invoke — `vita_dl.c`

No dlopen, so `mono_dl_fallback_register()` serves every lookup from a
statically generated table. `mono_dl_open(NULL)` (which is what
`DllImport("__Internal")` becomes, `native-library.c:758`) searches all modules.

Module names are normalised — basename, drop `lib`, drop `.dll`/`.so*`/`.dylib`
and `-N.N` version tails, lowercase — so `SDL2`, `libSDL2-2.0.so.0`, `SDL2.dll`
and `libSDL2-2.0.0.dylib` all reach one entry. **`normalise_module()` in
`vita_dl.c` and `normalise_module()` in `gen_pinvoke.py` must stay in lockstep;**
if they diverge, a module listed in a `.def` silently becomes unreachable while
the generated table still looks correct.

Every symbol is emitted as

```c
extern void monovita_pi_SDL_Init (void) __asm__("SDL_Init") __attribute__((weak));
```

- the **asm label** avoids redeclaring `malloc`/`memcpy` and colliding with GCC
  builtins (`-Wbuiltin-declaration-mismatch`) while still taking the address of
  the real symbol;
- **weak** makes an unlinked library resolve to address 0 instead of breaking
  the link for the whole project. The resolver reports a zero address by name
  and returns NULL, so Mono raises `EntryPointNotFoundException` naming the
  symbol. It never returns a placeholder.

`monovita_run()` prints the count and a sample of unlinked entries at startup —
on a console with no debugger that is most of the diagnostic budget.

**The module list was derived from the user's own assemblies, not guessed.**
`defs_from_assembly.py` parses the ECMA-335 `ImplMap` table directly (no Mono,
no external dependency) and found:

| Module | Entry points |
| --- | --- |
| SDL2 | 565 |
| fmod | 320 |
| fmodstudio | 169 |
| FAudio | 151 |
| FNA3D | 78 |
| libtheorafile | 11 |
| `fmod_SDL` (`FMOD_SDL_Register`) | 1 |
| `__Native` (emscripten; never reached) | 2 |

Two of these are worth flagging to other components:

- **`FAudio` is real and nearly got missed.** Searching `FNA.dll` for a
  standalone `"FAudio"` string finds nothing, which looks like proof FNA
  21.03.05 does not use it. It is not: the ECMA-335 `#Strings` heap does suffix
  sharing, and `FAudio\0` exists exactly once in the file — as the tail of
  `ppFAudio\0`. The metadata parser confirmed it independently.
- **`FMOD_SDL_Register`** means Celeste routes FMOD's output through SDL audio.
  That is on the critical path for `src/fmodvita/`.

Generated `.def` output goes to the build directory and is never committed —
it is derived from the user's install.

### 3.4 Threads — `vita_thread.c`

Supplies the whole platform layer that `mono-threads-posix.c` and
`mono-threads-linux.c` would have provided. Stack bounds come from
`sceKernelGetThreadInfo()`, whose `SceKernelThreadInfo` carries `stack` and
`stackSize` — a better source than the pthread attr, since it is what the kernel
actually allocated. Thread names are kept in our own table because vitasdk has
no `pthread_setname_np`.

**The suspend functions abort rather than return a plausible value.** Under the
required `--enable-cooperative-suspend` they are never called. If one is
reached, the suspend policy is wrong, and returning `TRUE` from
`begin_async_suspend` without having suspended anything would let the GC scan a
running thread's stack and free live objects — silent, intermittent heap
corruption. `mono_boot.c` also pins `MONO_THREADS_SUSPEND=coop` so a stray
environment variable cannot cause it.

### 3.5 Boot — `mono_boot.c`

`monovita_run()`'s ordering is load-bearing:

1. `vita_mmap_init` — everything else allocates.
2. `vita_thread_init`.
3. `vita_codeman_init` — **before** `mono_jit_init_version`, which emits
   trampolines during initialisation. On failure it downgrades to the
   interpreter and says so, rather than writing code into non-executable pages.
4. `mono_set_dirs` — BCL at `<dataRoot>/lib/mono/4.5`, matching a standard Mono
   install layout so the BCL can be copied verbatim.
5. `mono_config_parse_memory` — dllmaps in memory, one less file to ship.
6. `vita_dl_register` — before jit_init, because mscorlib's own initialisers
   can P/Invoke.
7. Engine selection, GC params, `MONO_THREADS_SUSPEND=coop`.
8. `mono_jit_init_version("Celeste", "v4.0.30319")` — the 4.x version string;
   `v2.0.50727` would load the 2.0 profile and fail every reference.
9. Load `Celeste.exe`, run it, take `mono_environment_exitcode_get()`.
10. Shutdown in reverse: `mono_jit_cleanup` **before** freeing JIT slabs, or a
    finalizer thread executes code that has just been unmapped.

---

## 4. Build status — as of this writing

**The runtime does not finish building yet.** What follows is measured, not
projected. Reproduce with `./scripts/build-mono.sh`; logs land in
`work/mono/build/`.

### Working

| Phase | Status |
| --- | --- |
| `autogen` (autoreconf) | **passes** — with autoconf 2.73 / automake 1.18.1 / libtool 2.6.2, far newer than the 2.69/1.16 this tree expects. Many "macro is obsolete" warnings; they are warnings. |
| `configure` | **passes**, produces `config.h`, correctly selects `TARGET=ARM` and the SGen + cooperative-suspend + JIT + interpreter configuration. |
| `make` → `mono/eglib` | **passes** |
| `make` → `mono/arch`, `mono/utils` | **passes** (this is where five of the seven patches earned their keep) |
| `make` → `mono/sgen` | **passes** — produces `libmonosgen.a` |
| `make` → `mono/metadata` | **passes** — produces `libmonoruntimesgen.a`, the whole runtime/metadata layer |
| `make` → `mono/mini` | **passes** — produces `libmonosgen-2.0.a` (33MB) and `libmono-ee-interp.a` |
| link into the launcher | **passes** — `celeste-vita.vpk`, 7.2MB |

### What the final link needed

Mono expects its host to provide the platform layer that `mini-posix.c` would
normally supply. `src/monovita/vita_mono_platform.c` implements those hooks, and
each one is honest about what a Vita can actually do:

- **Signal handlers** (`mono_runtime_install_handlers`, `mono_chain_signal`) do
  nothing. The kernel does not deliver SIGSEGV to user code, so a null
  dereference in managed code faults the process instead of raising
  `NullReferenceException`. That is a real behavioural difference, not a stub
  that pretends.
- **Stat profiler** needs SIGPROF; unavailable.
- **`mono_thread_state_init_from_handle`** returns FALSE — capturing another
  thread's registers needs signal-based suspension, and we use cooperative.
  Callers degrade rather than read garbage.
- **Crash reporting** just points at the psp2core dump, which
  `scripts/vita-crash.py` can symbolise — strictly more useful than anything it
  could print itself.
- **syslog** routes to stdout, which Net Logging forwards over UDP.
- **`readlink`/`getpwnam`/`getpwuid`/`waitpid`/`sigaction`** fail with the errno
  POSIX specifies for "no such thing", because that is the truth here.

Two link-time traps worth remembering:

- **eglib is a libtool convenience library.** Its objects are built but never
  archived, and are not inside `libmonosgen-2.0.a` either, so the link fails on
  `monoeg_*` symbols. `build-mono.sh` now archives them into `libeglib.a`.
- **`g_strdup` is a `static inline`** in `glib.h`, so an `extern` declaration of
  it never links. eglib exports the remapped allocator it is built on
  (`monoeg_g_memdup`), which is what `vita_dl.c` uses now — preserving the
  `g_free` pairing the fallback API requires.

### Verified independently of the Mono build

Each of these compiles clean for the target with
`-march=armv7-a -mtune=cortex-a9 -mfpu=neon -mfloat-abi=hard -mword-relocations -O2 -Wall -Wextra`:

- `vita_mmap.c` — clean
- `vita_codeman.c` — clean
- `vita_dl.c` — clean, 1370 weak relocations matching the table exactly

`vita_thread.c` and `mono_boot.c` need Mono's headers and are compiled by
`src/monovita/CMakeLists.txt` once `work/mono/build/config.h` exists.

### The patches, and what each unblocked

Seven, each individually titled, all verified to apply:

| Patch | Unblocks |
| --- | --- |
| `0001-configure-recognise-arm-vita-eabi-host` | `$TARGET` was empty → `TARGET_ARM` never defined → no JIT backend at all. Cannot be injected from the command line. |
| `0002-mono-threads-select-a-backend-on-vita` | `#error "no backend support for current platform"` |
| `0003-mono-threads-exclude-signal-suspend-on-vita` | signal-based suspend needs `mono_threads_pthread_kill`, which is inside the dead `_POSIX_VERSION` region — a link failure, not dead code |
| `0004-configure-allow-skipping-submodule-update` | `configure` recursively clones every submodule (llvm-project, boringssl…). Several GB, unused by a runtime-only build. This is what made a fresh run look like a hang. |
| `0005-arm-no-signal-context-on-vita` | `error: unknown type name 'arm_ucontext'` — the first real compile error |
| `0006-networking-posix-fetch-protocol-fallback` | upstream bug: `fetch_protocol` defined under two guards, callers unguarded |
| `0007-proclib-vita-cpu-count` | `mono_cpu_count()` silently returned 1 on a 3-core machine |
| `0009-console-unix-no-signal-chaining-on-vita` | `struct sigaction` has no `sa_sigaction` in this newlib — the union that provides it is `__rtems__`-only, and every other target gets `{ sa_handler, sa_mask, sa_flags }`. Mono's handlers are always the 3-argument form, so aliasing it to `sa_handler` would be a type mismatch. Chaining terminal signal handlers is meaningless with no tty, so it is compiled out. |
| `0010-mini-no-siginfo-fault-addr-on-vita` | newlib's `siginfo_t` is `{ si_signo, si_code, si_value }` — no `si_addr`. `HAVE_SIG_INFO` cannot be switched off either, because the alternative branch is an `#error`. One accessor macro reports no fault address; correct, because the kernel does not deliver SIGSEGV to user code and the AOT pagefault consumer is unused in a JIT build. |
| `0011-mini-arm-no-guard-page-debug-events` | `mono_arch_is_single_step_event` / `..._breakpoint_event` identify soft-debugger events by faulting on guard pages and reading `si_addr`. Not reportable at all here; both return FALSE. |
| `0008-arm-route-flush-icache-through-vm-domain` | `mono_arch_flush_icache()` fell through to `__builtin___clear_cache()`, which GCC 15 compiles to a bare `bx lr` for this target — verified by disassembly. The Cortex-A9 I-cache is not coherent, so the JIT would execute stale cache lines with nothing reporting it. Routes the flush to `vita_codeman_flush_icache()`. Added during integration: `vita_codeman.c` already implemented the flush, but nothing called it. |

Patches 0005–0007 are the "GCC 15 / old C" and platform-guard fallout the brief
anticipated. Note what is **not** here: no patch was needed for the JIT's
executable memory (the `mmap` shim covers it), for `mono-dl` (the platform
backend lives in `vita_dl.c`), or for the `sys/mman.h` include.

### Things fixed by *correcting my own assumptions*, not by patching

Worth recording, because the same trap is easy to fall into again.

The config cache started as ~70 hand-written answers. Nine of the header
answers were **wrong guesses**, and one produced a genuinely confusing failure:
claiming `sys/socket.h` was absent did not disable networking, it made
`networking.h` compile structs containing `struct in_addr` while the header that
defines it was `#ifdef`'d out —

```
mono/utils/networking.h:82:32: error: field 'v4' has incomplete type
```

vitasdk actually ships `sys/socket.h`, `netinet/in.h`, `arpa/inet.h`, `netdb.h`,
`sys/wait.h`, `sys/resource.h`, `elf.h`, `langinfo.h` and `iconv.h`. Every
header and function entry in the cache has since been checked against the real
sysroot by compiling and link-testing it.

The rule that came out of it, now written at the top of the cache:

> A **header** entry is a statement of *fact* — does the file exist and compile.
> A **function** entry is a statement of *capability* — does calling it work.
> Report headers truthfully; control behaviour through the function entries and
> the configure flags.

Nineteen functions link but do not work (newlib stubs: `fork`, `execve`,
`system`, `kill`, `pthread_kill`, `getrlimit`, `getaddrinfo`, `poll`, …) and are
deliberately answered `no`. `sysconf` is the sharpest of these: it links, but
`mono_pagesize()` prefers it and falls back to **64 KB** if it returns −1. The
Vita's page size is 4 KB, and a wrong page size silently corrupts every
alignment assumption in SGen and the code manager. We force the `getpagesize()`
path, which `vita_mmap.c` implements correctly.

---

### Generating patches against an already-patched tree

A trap worth writing down, because it cost a cycle: `git diff` in `ext/mono`
compares against the pristine tag, so if earlier patches already touched the same
file, a freshly generated patch silently contains their hunks too and then fails
to apply after them. `0011` came out carrying `0008`'s `mono_arch_flush_icache`
change and conflicted at `mini-arm.c:1066`. Either strip the foreign hunks, or
commit the patched state temporarily and diff against that.

`scripts/fetch-mono.sh` reports `patch already applied` per patch and stops with
the offending filename on a real failure, which is what made this diagnosable.

### Found during integration, after this document was first written

Two gaps that a review pass would normally have caught:

0. **The Unix-only files needed shims, not patches, where possible.**
   `console-unix.c` wants termios and `ioctl`; `w32socket-unix.c` wants
   `ioctl`/`FIONREAD`. `src/monovita/include/termios.h` and `sys/ioctl.h`
   declare them and `src/monovita/vita_termios.c` implements them as honest
   failures (`ENOTTY`), because a Vita has no controlling terminal. Notably
   `ioctl(FIONREAD)` fails rather than inventing a byte count — a made-up count
   would make callers read data that is not there. `attach` also went into
   `--enable-minimal` (its debugger channel is a unix socket).

1. **`vita_codeman_flush_icache()` was implemented but never called.** This
   header comment claimed a patch redirected `mono_arch_flush_icache()` to it;
   no such patch existed, and the number it cited belonged to the submodule
   patch. Now really wired by
   `patches/mono/0008-arm-route-flush-icache-through-vm-domain.patch`, verified
   to apply cleanly against the pinned tag. The underlying claim was
   re-measured and is correct: `__builtin___clear_cache()` really does compile
   to a bare `bx lr` for this target, so without the patch the JIT would have
   run with an unflushed I-cache and crashed nondeterministically.
2. **`scripts/fetch-mono.sh` keyed its "already patched" stamp on the Mono tag
   alone**, so adding patch 0008 would have been silently skipped on an
   existing tree. The stamp now covers a hash of the patch set.

Note also that this component did not receive the adversarial verify/repair
pass the other subsystems did — that agent died on a rate limit. The two items
above were found by hand afterwards; there may be more.

## 5. Next blockers, in priority order

1. **`mono/sgen` and beyond have not been compiled through yet.** The last
   observed error was
   `mono/sgen/sgen-los.c:430:20: error: 'SSIZE_MAX' undeclared`, addressed by
   adding `-DSSIZE_MAX=__PTRDIFF_MAX__` to `CPPFLAGS` (exact, not a guess:
   `SSIZE_MAX` is the maximum of `ssize_t`, and `__PTRDIFF_MAX__` is GCC's own
   value for that width). `SSIZE_MAX` was verified to be the *only* limits macro
   Mono uses that newlib lacks. **The run confirming this and continuing into
   `mono/metadata` and `mono/mini` had not finished when this was written — do
   not assume it passed.**

   *Gotcha that already cost one cycle:* `CPPFLAGS` is substituted into the
   Makefiles at configure time. After changing it you must
   `MONOVITA_FORCE=configure ./scripts/build-mono.sh`, and the cache must be
   regenerated or autoconf hard-errors with *"'CPPFLAGS' has changed since the
   previous run"*. The script now regenerates the cache automatically whenever
   configure runs.

2. **`mono/metadata` and `mono/mini` are unexplored.** These are much larger
   than what has been built so far and are where the remaining POSIX
   assumptions live: `w32*.c` (process, file, socket, handle emulation),
   `mono-threads-*`, and `mini-posix.c`'s signal handler installation.
   `--enable-minimal=sockets` excludes `w32socket.c`; `w32process.c` and
   `w32file.c` are **not** excluded and will need attention. Expect several more
   guard patches of the same shape as 0005.

3. **Link the whole thing.** Nothing has been linked yet, only compiled. The
   first link will surface every symbol the platform layer still owes —
   including any `mono_threads_*` entry point missed in `vita_thread.c`. That
   list is the real completion criterion for `src/monovita/`, and it is cheap
   to get once `mono/mini` compiles.

4. **`vita_thread.c` and `mono_boot.c` have not been compiled yet at all.**
   They need `config.h`. They are written against the real headers precisely so
   the compiler checks every signature, but that check has not run. Assume they
   contain mistakes until `cmake` builds them.

5. **Source the BCL.** Nothing in the repo yet provides
   `<dataRoot>/lib/mono/4.5`. It must be mono-6.12.0.199's, matching
   `MONO_CORLIB_VERSION 1A5E0066-58DC-428A-B21C-0AD6CDAE2789`.

6. **Hardware validation of the VM-domain assumption.** See §6.

---

## 6. Known weaknesses — real, accepted, unfixed

Ordered by how much they should worry you.

0. **Thread suspend loses a race under frequent short sleeps.** A managed
   diagnostic thread that woke 20 times a second and called into reflection
   (`src/contenthook/StateProbe.cs`, briefly) killed a run during loading:

   ```
   mono[-/error] FATAL Cannot read suspend state when target 0x882d0358 is in the
   ASYNC_SUSPEND_REQUESTED state
   ```

   The same build reached the title screen with that thread polling every two
   seconds instead, and many runs before the thread existed were stable. Two
   things were changed together, though -- the poll rate, and a stale
   `capture.txt` that had the driver stall for a CPU frame readback in the same
   second -- so the attribution is "a busy managed thread and/or a long native
   stall around a GC suspend", not a single proven cause.

   Either way it is a race in this port's suspend machinery rather than the
   diagnostic's own bug, and Celeste's own `RunThread` workers are exactly the
   kind of thread that can reach it. Reproduce it deliberately before trusting
   long play sessions.

   Two candidate mechanisms were checked and are *not* it, so as not to be
   re-checked: the weakened `mono_memory_barrier_process_wide()` (item 4 below)
   is only used for `FlushProcessWriteBuffers()` under preemptive suspend, and
   this build is full-coop; and Mono's semaphores here are real
   pthreads-embedded `sem_t`s (`sem_timedwait` in vitasdk's libpthread is a
   genuine implementation over `pte_osSemaphorePend`, not a stub that could
   return success spuriously). The assertion itself is in
   `mono_thread_info_get_suspend_state`, reached when the stop-the-world caller
   believes a thread has parked at a safepoint while its state is still
   `ASYNC_SUSPEND_REQUESTED` -- so the next place to look is the handshake in
   `sgen_unified_suspend_stop_world` and what this port's thread backend reports
   back to it.

   **Seen again, without the 20 Hz probe.** It fired during `GameLoader` on a
   build whose only managed diagnostic polls every two seconds, which retires the
   original attribution: the busy probe was not necessary to reach it. What is now
   known:

   - The port's own preemptive-suspend stubs were **not** entered. They abort with
     a named message (`suspend_not_available`, `src/monovita/vita_thread.c`) and
     nothing of the sort appeared, so the backend is not fabricating a suspend.
   - `ASYNC_SUSPEND_REQUESTED` is not in itself wrong here. Under this build's
     full-cooperative policy (`ENABLE_COOP_SUSPEND` is defined and
     `ENABLE_HYBRID_SUSPEND` is not) it is the legitimate state of a thread that
     has been asked to suspend and has not yet reached a poll point. The fault is
     that stop-the-world concluded the suspend was complete anyway. So the
     question is which thread failed to reach a safepoint, not why the state
     exists.
   - fmodvita's mixer thread is **not** a candidate, which is worth recording
     because it looks like one: it blocks for roughly 21 ms at a time inside
     `sceAudioOutOutput`. But it is created with a plain `pthread_create`, not
     through `mono_gc_pthread_create` or `mono_native_thread_create`, so Mono has
     never registered it and it takes no part in stop-the-world.
   - It is intermittent at roughly one run in ten, and **four attempts to
     characterise the rate have each been overturned by the next batch**. The
     record, so nobody repeats it:

     | Attempt | Data then | Conclusion drawn | What happened next |
     | --- | --- | --- | --- |
     | 1 | 2 failures close together | "about one run in four" | 16 consecutive clean runs |
     | 2 | 2 in ~24 short runs | "under 10%" | the only long run failed |
     | 3 | +1 in the 1 long run | "needs a busy loading thread; near-certain over a session" | 2 more long runs, both clean |
     | 4 | 3 in ~28 runs of both lengths | *no length dependence established* | 1 more in the next 11 short runs |
     | 5 | 4 in ~39 runs | still ~10%, still no pattern claimed | — |

     Current totals: four occurrences in roughly thirty-nine runs — three on short
     runs, one on a long one — and three of the four long runs attempted were
     clean. So the "it needs the loading thread to be busy" story, which fit the
     data at the time and was written into two documents, is not supported: a
     five-minute session is not near-certain to hit it, because two have not.

     The lesson is about the method, not the bug. Three events cannot distinguish
     these hypotheses, and each intermediate summary was stated with more
     confidence than the sample carried. **Quote the totals, not a mechanism, until
     there are enough failures to separate them** — and do not tune a hunt to a
     pattern this thin, which is what sent sixteen runs looking at the wrong run
     length.

   - **The thread is now identified.** It fired with the diagnostic in place and
     printed `'<unnamed>'`, which was a defect in the port's own name table rather
     than an answer (see below); with that fixed, the next occurrence named it:

     ```
     monovita: suspend-state failure on thread 0x8878c938 ('FILE_LOADING'), state ASYNC_SUSPEND_REQUESTED
     ```

     `FILE_LOADING` is Celeste's own asset-loading thread. That is a specific,
     checkable mechanism rather than a name: under full-cooperative suspend a
     thread only leaves `ASYNC_SUSPEND_REQUESTED` by reaching a poll point, and a
     thread sitting in a blocking file read reaches none until the read returns.
     One further thing is established by the state itself, and it is worth having.
     The report says `ASYNC_SUSPEND_REQUESTED`, **not**
     `BLOCKING_SUSPEND_REQUESTED`. A thread parked inside a syscall that Mono
     wrapped in `MONO_ENTER_GC_SAFE` would be in the blocking form, and
     `mono_thread_info_get_suspend_state` handles that case without complaint. So
     `FILE_LOADING` was in GC Unsafe -- running, as far as the runtime was
     concerned -- and simply never reached a poll point.

     The mechanism beyond that is **not** established. Two theories were tried and
     neither survives, recorded so they are not tried again:

     * *The port's file layer blocks without a GC-safe transition.* No: there is
       essentially no blocking I/O in `src/monovita/vita_system_native.c` (one
       `write`), and Celeste's asset reads go through Mono's own `w32file`, which
       wraps them. This also matches the state above rather than contradicting it.
     * *The ARM JIT emits no safepoint polls, so a tight managed loop never
       suspends.* Plausible on its face -- the content hook's texture decoding runs
       tight managed loops on exactly this thread -- but unverified: the gate for
       poll insertion was not located in this tree, so there is no evidence either
       way. Do not repeat this as a finding; either find the gate or measure where
       the thread actually is.

     **The measurement has been taken, and it rules the port's own code out.**
     `FILE_LOADING` is the thread Celeste uses for asset loading, and it is also
     the thread that runs this port's texture decoding, so the content hook marks
     itself around a decode and the diagnostic reports the marker:

     ```
     monovita: suspend-state failure on thread 0x8878bbe8 ('FILE_LOADING'),
       state ASYNC_SUSPEND_REQUESTED, doing: nothing the port marks
     ```

     Clear. The thread was not inside the port's decode when it failed to reach a
     poll point, so the decode loop is not the culprit and a yield inside it would
     fix nothing. The thread was somewhere in Celeste's own loading code, which
     this project cannot modify -- which means **any fix has to be in the runtime,
     not in the content hook**. That is the less convenient of the two answers the
     marker could have given, and it is worth more than the convenient one: it
     closes off the whole family of "make our loop nicer" changes that would
     otherwise have looked reasonable to try.

     Read the negative precisely. It says the thread was not inside `ReloadCore` at
     that instant, and no more; `FILE_LOADING` does plenty besides calling the
     hook. It does not say which managed method it *was* in.

     Where that leaves the search. Under full-cooperative suspend a thread running
     managed code leaves `ASYNC_SUSPEND_REQUESTED` at its next poll point, so
     either those poll points are not being emitted on this target, or the thread
     was in a stretch of native code reached without a GC-safe transition.

     **The first is now refuted**, which had been the more attractive theory. Read
     out of the runtime rather than assumed:

     * `mono_threads_suspend_policy_are_safepoints_enabled` returns true for
       `FULL_COOP`, and that is this build's policy.
     * `mini.c` inserts `OP_GC_SAFE_POINT` into compiled methods, against the
       `mono_polling_required` flag.
     * `mini-arm.c` handles that opcode and emits real instructions for it -- the
       ARM backend is not one of the ones missing it.
     * Insertion is skipped only for two gsharedvt signature-wrapper subtypes, and
       the runtime notes those only store to the stack. Not a gap for ordinary
       managed code.

     So polling is fully wired on this target, and a thread executing ordinary
     managed code will reach a poll. Combined with the marker result, that makes
     the remaining explanation a stretch of native code entered from managed
     without a GC-safe transition -- and identifying *which* needs the stuck
     thread's program counter.

     **There is a way to get it, and it is now wired up.** Reading another thread's
     registers directly is not available: the only API for it
     (`psp2kern/kernel/threadmgr/debugger.h`) is kernel-side, so it would mean
     shipping a kernel plugin. But a psp2 coredump records *every* thread, which is
     why the launcher's watchdog already converts a hang into a deliberate fault.
     The same trick applies to this failure, which is fatal either way -- an abort
     simply throws the registers away, while a fault keeps them:

     ```
     touch ux0:data/Celeste/dump-on-suspend-failure.txt
     ```

     With that file present the diagnostic logs as usual and then faults on
     purpose, so the dump carries `FILE_LOADING`'s PC, and
     `scripts/vita-crash.py` symbolises it against the unstripped ELF that
     `scripts/deploy.sh` keeps for every build. Opt-in deliberately: a player gets
     a clean abort rather than megabytes of dump they cannot act on, and the
     default path is unchanged.

     It is also **hardware-only in practice** -- the emulator does not write psp2
     coredumps -- so this is the first step in this investigation that cannot be
     taken on the development machine. Both states were verified there for safety
     (off by default, silent; on, recognised and the game unaffected, 60 FPS in
     both), but the dump itself needs a device.

     Three theories have now been eliminated by evidence: the port's file layer,
     the JIT's poll emission, and the content hook's decode loop. That is progress
     of a kind worth recording even though the cause is still open, because each
     had a plausible fix attached to it that would have been wasted work.

     The diagnostic chain that produced this is worth keeping in mind for the next
     such bug: patch 0019 names the thread, `vita_thread.c` records the name for
     *any* thread rather than only the caller, and the marker says what it was
     doing. Each piece was added because the previous one returned something
     uninformative -- a bare pointer, then `'<unnamed>'` -- and the sequence took
     three occurrences spread over about forty runs.

1. **`sceKernelOpenVMDomain` semantics are unverified on hardware — and the
   evidence now points here.** The open/close behaviour in `vita_codeman.c` is taken
   from vitasdk's header documentation and has never been measured on a retail unit.
   If the real rule is "domain must be *closed* to write and *open* to execute", the
   port needs Mono's cooperative-suspend machinery to stop all threads around every
   code emission — a significant additional cost. `vita_codeman_begin_write()` /
   `_end_write()` exist as the single choke point where that would be implemented.

   **This was written as a risk before the port ever ran this far, and the hardware
   faults now match its prediction.** Once the graphics and memory blockers were
   cleared, two consecutive device runs faulted in the JIT rather than anywhere else:

   ```
   main    mono_compile_is_broken <- mini_method_compile   (mini.c:3464)
   worker  mono_arch_create_specific_trampoline            (tramp-arm.c:487)
   ```

   and the run before that, `mono_regstate_new <- mini_method_compile`. Consistently
   inside method compilation and ARM trampoline emission — i.e. exactly while code is
   being written to executable memory, with other threads running JITted code at the
   same time (weakness 2: the domain is held open process-wide precisely because
   stopping them was not implemented).

   Why the emulator never showed it: Vita3K does not enforce VM-domain semantics, so
   every emulator run has been testing an assumption the hardware may not share. That
   makes this the same category of finding as the memblock churn — a code path the
   emulator cannot exercise — and it is the strongest remaining explanation for the
   port not reaching a frame.

   What would confirm it cheaply, before implementing the expensive fix: make
   `vita_codeman_begin_write()`/`_end_write()` actually close and reopen the domain
   around emission and see whether the JIT faults move or stop. That is a small change
   at an existing choke point, and it distinguishes "our domain handling is wrong"
   from "something else in the JIT is broken on ARM" without committing to
   stop-the-world around every compile.

2. **No W^X.** Open/Close are process-global, and other threads run JITted code
   while one thread JITs, so the domain is held open for the process lifetime.
   The JIT region is permanently writable *and* executable.

3. **`mprotect` does not change hardware permissions.** Therefore:
   - `PROT_NONE` guard pages do not trap. SGen's nursery guards are inert.
   - **A managed stack overflow is not turned into `StackOverflowException`.**
     It corrupts whatever is below the stack. `vita_thread_stack_remaining()`
     exists as a cheap explicit check, but nothing calls it yet.

4. **`mono_memory_barrier_process_wide()` is weaker than upstream.** Upstream
   forces an IPI by mprotecting a page; we cannot, so it is `DMB ISH` + `DSB`.
   Correct only while suspension is cooperative.

5. **Partial `munmap` leaks physical memory by design.** A memblock cannot be
   split, so a sub-range unmap narrows bookkeeping and holds the pages.
   `vita_mmap_stats()` reports the slack.

6. **`TimeZoneInfo` reports UTC.** The net_4_x BCL reads `/etc/localtime` via
   `readlink` (`corlib System/TimeZoneInfo.cs:95`); `readlink` does not link
   here. A real fix would surface the offset from `sceRtcConvertUtcToLocalTime`.

7. **JIT out-of-memory crashes instead of throwing.** `dlmalloc.c:1316` uses
   `mono_valloc` as `CALL_MMAP`, but `mono_valloc` returns `NULL` on failure
   while dlmalloc tests against `MFAIL` (`(void*)-1`). NULL is treated as a
   valid address 0. This is an upstream bug present on Linux too; it only shows
   up under genuine exhaustion.

8. **`abort()` on a thread-suspend misconfiguration** is intentional. See §3.4.

---

## SOLVED: the VM domain has one owner thread, and only it may write code

The port died on hardware the moment it created its first managed thread. The
cause is now measured on a retail unit, and it is a property of the platform's
JIT facility rather than a bug in the collector, the allocator or the threading
layer.

### The rule

`sceKernelOpenVMDomain()` has exactly **one owner thread at a time**, and
**only that thread may write to VM memory**. Everything else follows:

| Operation | Requirement |
|---|---|
| Write to a VM block | The writing thread must currently own the domain. A non-owner **faults**, even writing into a block it allocated itself, with nothing else happening on the machine. |
| Open the domain | Fails with `0x80010058` while another thread holds it. |
| Transfer ownership | Works: the owner closes, another thread opens, and that thread can then write -- including into blocks the first thread allocated. |
| Execute from a VM block | **No requirement at all.** Runs from any thread, with the domain closed, and while another thread is syncing. |
| Legal block size | Whole megabytes. 4/2/1 MiB accepted; 256 KiB, 64 KiB, 4 KiB refused with `ILLEGAL_MEMBLOCK_SIZE`. |

The port had held the domain open on the main thread for the life of the process,
which made every *other* thread unable to write code. So the first managed thread
Celeste started reached `mono_arch_create_specific_trampoline`, executed its
first store into a freshly reserved trampoline buffer, and faulted. The `pc` was
identical in three independent coredumps -- `tramp-arm.c:497`, disassembling to
`str.w r8, [r4, #8]`, which the compiler had hoisted to be the first store of the
three. `MEM_BLK_INFO` placed the target 790 KiB inside `monovita_jit_0`, a
perfectly valid 4 MiB VM slab. Valid memory, wrong thread.

Identical `pc` across three runs is what distinguished this from the earlier
`sweep_block_for_size` dead end, where the frame moved every time. A real crash
site does not move.

### A wrong answer that survived two measurements

This section previously said the cause was a race with `sceKernelSyncVMDomain`:
that a sync makes the whole block inaccessible, so a concurrent store faults.
Two probe steps appeared to show exactly that -- a second thread storing during a
sync died, and it died even when the synced range was megabytes away from the
store, which looked like conclusive evidence for block-wide exclusion.

Both were confounded. **The writer threads in those tests were not the domain
owner**, so their stores would have faulted with no sync happening anywhere. The
sync was incidental, and the "block-wide versus range-scoped" question it seemed
to answer was not a real question.

What broke it open was noticing a difference between the probe and the runtime
that had nothing to do with syncing -- the probe allocated its block *before*
opening the domain, the runtime opened *first* -- and then running the one test
that removes the confound: a second thread storing with **nothing syncing at
all**. It faulted. That single result invalidated the previous conclusion.

The lesson is not "measure more" but a specific one about probe design: a test
whose failing condition contains two differences from the working case cannot
attribute the failure to either. Both probe steps varied the thread *and* the
sync. The fix is to vary one thing, which is what the follow-up did.

### The fix

Hold the domain **only while writing**, on the thread doing the writing, under a
recursive mutex:

* `vita_codeman_begin_write()` takes the mutex and, at nesting level 0, opens the
  domain. `_end_write()` closes it and releases.
* `vita_codeman_alloc()` (its slab creation memsets and syncs) and
  `vita_codeman_flush_icache()` (it syncs) both run inside that bracket.
* `vita_codeman_init()` now opens the domain only to confirm the facility exists,
  then closes it. It no longer holds it.
* Mono's `mono_codeman_enable_write()`/`_disable_write()` are routed to the
  bracket, and the ARM32 emitters in `tramp-arm.c` -- which Mono never bracketed,
  because that pair was added for Apple's per-thread write protection and only
  ever placed on the arm64 and LLVM paths -- get it via a `cleanup`-attribute
  scope guard, so no early return can skip the release.

Two consequences worth stating plainly:

1. **Code emission is now serial across threads.** That is not a design choice
   but what the hardware allows: two threads cannot own the domain at once.
2. **The port very nearly gets W^X back.** The JIT region is writable only inside
   a bracket, on one thread. `vita_codeman.h` had recorded permanent W+X as an
   unavoidable weakening of this platform; that entry is now wrong in the
   port's favour, and weakness 3 should be re-read with this in mind.

### Verified on hardware

The fix is confirmed on the device. The line that had never once appeared all
session now does:

```
[probe] step: Start
monovita: thread: creating #2, stack 1048576 bytes
monovita: thread: created #2 -> rc=0
monovita: thread: #2 is running (entered its start routine)
[probe] step: started ok            <-- managed Thread.Start() completes
```

The run then goes on to execute managed code on that thread (the content hook's
`Mark (P/Invoke)` step and `managed replacement returned` both fire), reaches
Celeste's `BEGIN LOAD`, and **exits cleanly** -- `managed Main returned 0`, no
fault, no coredump. What stops it now is an ordinary managed exception:

```
System.IO.EndOfStreamException: Unable to read beyond the end of the stream.
  at Celeste.PlaybackData.Import (System.Byte[] buffer)
  at Celeste.PlaybackData.Load ()
  at Celeste.Celeste.LoadContent ()
```

That is a content problem, not a runtime one -- `PlaybackData.Load()` reads the
tutorial playback `.bin` files, so the next thing to check is whether the
packager stages them and whether they survive the copy intact. The port has moved
from "dies on its first managed thread" to "loads content and complains about one
file".

Getting there took three more unbracketed writers, each found the same way -- run,
symbolise, bracket the site the `pc` names:

1. `tramp-arm.c` emitters (the original crash).
2. `exceptions-arm.c` and `mini-arm.c` emitters -- 9 more functions. Found by
   `mono_arch_get_restore_context` faulting on the **main** thread, which is the
   point: once the domain is no longer held open for the process lifetime, an
   unbracketed write faults on *every* thread, not just new ones.
3. `install_content_hook` in `mono_boot.c` -- the port's own detour patch, easy to
   miss because it is not Mono's code. Bisected: removing the bracket reproduced
   the fault at `mono_boot.c:542`, reinstating it fixed the run.

The emitters were enumerated mechanically rather than by eye -- every function in
the three ARM32 files that calls `*code_reserve` or `mono_arch_flush_icache` gets
the guard -- which is why the third one, in the port's own source, was the only
one left to find by hand.

**Coverage is the risk that remains.** An unbracketed code write from a
non-owning thread faults, with no signal and no handler, so it does not degrade
-- it kills the process. Any such site is a latent crash, and the emitters in
`mini-arm.c` (call-site patching, `mono_arch_get_call_target` and friends) have
not been audited yet.

## Where the port stands after the VM-domain fix

With the domain fix and the packaging fix in, a hardware run gets substantially
further than at any previous point:

* Mono boots, JIT-compiles, and **managed `Thread.Start()` works** -- background
  threads run managed code, including the port's content hook.
* `Celeste.LoadContent()` runs. `PlaybackData` loads (it was failing on a stray
  zero-byte `.keep`; see docs/packaging.md).
* The texture pipeline runs: `VirtualTextureLoader.Reload` is being driven for
  real atlas assets, and the run produces 460 KB of log rather than a coredump.

**The next blocker is memory, and it is the one already characterised in "Three
consumers, one partition".** The first failure of the run is *managed*, not
graphical:

```
[cvtx] Reload failed for Graphics/Atlases/Gui0.data:
    System.OutOfMemoryException: Insufficient memory to continue...
      at (wrapper alloc) System.Object.AllocVector(intptr,intptr)
      at CelesteVita.CvtxImage.TryLoad (System.String path)
```

Only after that do GXM allocations start failing (`out of memory allocating a
1920x1080 texture`, then 124 further reload failures at assorted sizes). So the
managed heap -- capped at `max-heap-size=96m` -- is exhausted first, by
`CvtxImage.TryLoad` allocating a `byte[]` per decoded image, and the GXM failures
are downstream of a partition that is already full.

That points at a specific piece of work rather than more tuning: **decode image
data straight into unmanaged memory** and hand the pointer to
`FNA3D_SetTextureData`, instead of staging every atlas through a managed array.
It removes the largest short-lived allocations from a bounded heap, and it is the
"atlas residency" item this document has been deferring. The heap split
(`96m` managed against a 96 MiB newlib heap) is worth revisiting only after that,
since it is currently sized around allocations that should not exist.

### Measured: the constraint is atlas residency, not either heap

Two changes cleared the heap problems and left a single clean one behind.

**Managed heap: fixed.** `CvtxImage` now streams each payload into unmanaged
memory (`Marshal.AllocHGlobal`) and uploads it with FNA's
`Texture2D.SetDataPointerEXT`, freeing it in a `finally`. The pixel data never
touches the managed heap. Texture-path `OutOfMemoryException`s went from the
dominant failure to zero, and reload failures fell 124 -> 41.

One instructive stumble: the first version allocated its 64 KiB staging buffer
per image, and on hardware *that* became the throwing allocation -- by the time
the Portraits atlases load, the heap is tight enough that even 64 KiB fails, so a
per-image buffer converts "the heap is nearly full" into "no texture can load at
all". It is now `[ThreadStatic]` and allocated once per thread (per-thread rather
than shared because `Reload` runs on whichever thread is loading content, and a
shared buffer would corrupt images rather than merely be slow).

**Texture placement: fixed.** Sampled textures preferred main RAM on the
reasoning that "Celeste's atlases are far larger than the 128MB of CDRAM". True
of raw RGBA, false of what the port actually ships: measured on the device,
`Gameplay0.cvtx` and `Gui0.cvtx` are 4096x4096 DXT5 at exactly 16 MiB each. So
the driver was spending the *contended* partition -- shared with the C heap and
the managed heap -- to protect a pool that was sitting at 98 MiB free and idle.
Textures now try CDRAM first and fall back to main RAM, which took reload
failures 41 -> 23.

**What is left is residency, and the numbers are unambiguous.** At the failure
point both pools are gone:

```
vita_mmap: sceKernelAllocMemBlock(16384 bytes) FAILED 0x80024302
    -- free USER_RW -2048K, CDRAM 0K, phycont 26624K
```

against a start of `USER_RW 148480K, CDRAM 114688K`. Every remaining failure,
down to `out of memory allocating a 160x160 texture`, and the terminating
`lock-free-alloc.c:145 alloc_sb` assertion, are all the same event: ~260 MiB of
combined pools, minus ~96 MiB of C heap and whatever the managed heap holds,
cannot hold Celeste's atlas set. No allocator tuning changes that.

**Correction to an earlier version of this section.** It said the fix was to halve
every atlas and adjust "the sprite rectangles Monocle reads with them". That was
wrong twice over, and checking it before acting saved a repackage of 1065 files
into unusable art:

* **The big atlases must not be scaled at all.** `Gameplay0` is pixel art at
  native resolution -- Celeste renders internally at 320x180 and that atlas is
  1:1 with it. Halving it would visibly destroy the art, not save memory
  invisibly. Same for `Gui0`.
* **Portraits are not sub-rects of a packed atlas.** They are standalone images
  (`Portraits/ghost/serious10.data`, one texture each), so there are no rects to
  adjust. Their on-screen size comes from `Textbox.cs`:

  ```csharp
  portraitScale = 240f / (float) xml.AttrInt ("size", 160);
  ```

  A portrait is drawn at its texture size times that scale, and
  `Content/Graphics/Portraits.xml` sets `size` on **no** sprite, so every one
  uses the default 160 and a scale of 1.5. Halving a portrait's pixels therefore
  halves it on screen unless `size` is halved with it -- adding `size="80"`
  doubles the scale and cancels exactly.

**The measured residency, by group** (207.2 MiB total across 1065 `.cvtx`):

| MiB | Group | Safe to halve? |
|----:|-------|----------------|
| 16.0 | `Gameplay0` | **No** -- pixel art, 1:1 with the 320x180 buffer |
| 16.0 | `Gui0` | **No** -- same |
| 30.3 | `Portraits` | Yes, with `size="80"` added |
| 26.9 | `TheFall` | Likely -- painted backdrops |
| 21.3 | `Mountain` | Likely -- painted backdrops |
| 17.7 | `SummitEnd` | Likely |
| 12.4 | `Farewell` | Likely |

The run does **not** try to hold all 207 MiB: it fails on exactly 23 assets, all
in `Portraits`, after the four big packed atlases (16+16+8+8 = 48 MiB) have taken
CDRAM. So the immediate win is bounded and specific -- halving `Portraits` alone
takes 30.3 MiB to 7.6 MiB, which is more than the shortfall at the point of
failure.

**What the work actually is**, then: `tools/package.py` needs a downsampler (it
has none -- no Pillow, no resize path) applied to a *named list* of high-resolution
groups, plus a staged `Portraits.xml` carrying `size="80"`. A 2x2 box average over
RGBA before block compression is enough and needs no new dependency, since the
packager already decodes `.data` itself.

### Done, measured, and not sufficient: halved portraits

Implemented and verified on the device. `atlasconv` gained `--half` (a box
downsample before compression, reusing the mip filter it already had), the
packager applies it per group, and `cvtxcheck` learned `--halved PREFIX[:n]` so
the validation pass stays green -- 1065 files, 0 bad -- instead of reporting every
deliberate reduction as damage.

**Two things the implementation got right only because they were checked first.**

The halved set is *derived from `Portraits.xml`*, not from a path prefix. The
first version halved everything under `Portraits/` in a subdirectory, which is
wrong: `textbox/` holds the dialogue frame, taken with
`GFX.Portraits["textbox/default"]` and drawn **unscaled**, so that version would
have shipped a visibly broken textbox. `credits/`, `mom/` and `noise/` are
likewise not declared portrait sprites. Only the 10 directories named by the 11
`<portrait_*>` elements get halved, which is exactly the set
`stage_portrait_scale()` writes `size="80"` into -- the two lists cannot drift
because both come from the same parse.

`needs_work()` now treats the conversion *options* as part of the output: it
compares each container's declared dimensions against what the current flags
imply. Without that, adding or removing `--half` leaves every previously
converted atlas in place -- intact, newer than its source, and the wrong
resolution. This project has already lost time twice to a build that reported
success while shipping stale artefacts.

**The result: it helps and it is not enough.** Portraits went 30.3 -> 20.3 MiB and
loading gets measurably further -- it used to die in `ghost/`, it now gets past
`ghost/`, `madeline/` and `granny/` and dies at `textbox/theo.data` and
`theo`/`theomirror`. But it still dies, because what remains cannot be halved:

| MiB | Item | Why it cannot be reduced this way |
|----:|------|-----------------------------------|
| 10.57 | `final*`, `hug*`, `finalbg` | Ending vignettes, drawn by `CS08_Ending.cs` as `Image(...)` at `Scale = Vector2.One` -- no attribute compensates a smaller texture |
| 4.74 | `textbox/` | Dialogue frames, drawn unscaled |
| 1.36 | `credits/` | Not a declared portrait sprite |
| ~3.6 | the 10 portrait dirs | already halved |

So ~16.7 MiB of the 20.3 is fixed cost, and the same is true across the other
groups. **Asset size is not the lever it looked like; residency is.** Celeste
loads every atlas eagerly during `LoadContent`, including the 1920x1080 ending
vignettes it will not show for hours, and 197 MiB of content cannot be resident
in ~112 MiB of CDRAM plus a main partition shared with two heaps.

### The ceiling is measured, and asset shrinking cannot reach it

Instrumenting the texture failure the way the shader-patcher failure was
instrumented turned "out of memory" into a budget, and the budget settles the
question:

```
GXM: this driver is holding -- LPDDR 17992K, LPDDR-uncached 14336K,
                               CDRAM 98304K (peaks 17992K / 14336K / 98304K)
GXM: kernel free -- USER_RW -2048K, CDRAM 0K, phycont 26624K;
                    this request wanted 1024K for 1697x282
```

CDRAM starts at 114688K free. 16 MiB goes to display buffers and render targets,
which leaves **96 MiB for textures**, and the driver reaches exactly that and
stops. Main RAM is simultaneously over-subscribed at -2048K, holding another
31.6 MiB of driver allocations on top of the C and managed heaps.

**A second, provably-safe halving was then implemented and it barely moved the
needle** -- which is the useful result. Mountain's model textures qualify on
stronger grounds than the portraits did: `ObjModel` builds
`VertexPositionTexture` with `TextureCoordinate` read from the `.obj`, so those
textures are sampled with normalized UVs and *nothing* depends on their pixel
size -- no rect, no scale, no attribute, no compensating edit of any kind. The 14
mesh textures named by `MTN.Load()` went 20.0 -> 5.0 MiB, total content 197 ->
182 MiB.

The result on hardware: reload failures 83 -> 82, and **the CDRAM peak was
byte-identical at 98304K.**

That is the lesson worth keeping. Celeste loads atlases until it runs out, so
freeing memory does not reduce the peak -- it only changes which assets get to
occupy it before the wall. Demand is roughly 182 MiB against a hard 96 MiB
ceiling; shaving 10 MiB here and 15 MiB there cannot close a ~2x gap, and each
increment costs a full repackage to learn nothing new. **Stop shrinking assets.**

### Format changes cannot close the gap either -- measured, so stop looking

Before accepting that residency management is unavoidable, the two remaining
"just make the data smaller" ideas were measured rather than argued about. Both
fail on arithmetic.

**DXT1 instead of DXT5.** `atlasconv` picks UBC3 for any image that is not fully
opaque, so an image whose alpha is only ever 0 or 255 still pays 8 bits of alpha
per texel where DXT1's 1-bit punch-through would represent it exactly. Measured
across all 377 UBC3 containers (154.9 MiB):

| Files | MiB | Translucent texels | Verdict |
|------:|----:|--------------------|---------|
| 4 | 10.6 | none at all | UBC1 is **lossless** here; saves 5.3 MiB |
| 33 | 37.3 | under 1% | quality tradeoff -- quantises antialiased edges |
| 340 | 107.0 | 1% or more | genuinely needs 8-bit alpha |

Gameplay0 sits in the middle bucket at 0.939%: nearly binary, but those texels are
the antialiased sprite edges, so converting it is a visual decision rather than a
free one. The free part is 5.3 MiB, which is not worth touching a
correctness-sensitive encoder path for.

**A conclusion drawn here was wrong, and the correction is the point.** This
section said: 107 MiB genuinely requires 8-bit alpha against a 96 MiB texture
ceiling, therefore residency management "is not the preferable option, it is the
only arithmetically possible one".

The 96 MiB ceiling was not physical. It was the *observed* CDRAM high-water mark,
and CDRAM was being consumed almost entirely by per-allocation rounding rather
than by pixels -- see the section below. Once that was fixed the same content fit
with room to spare and the game reached its first frame. Reasoning from a measured
number was right; treating a measured *symptom* as a fixed constraint was not, and
it produced a confident argument for a large piece of work that turned out to be
unnecessary.

**PVRTC is the single exception, and it is a real one.** `psp2/gxm.h` does expose
it -- `SCE_GXM_TEXTURE_BASE_FORMAT_PVRT4BPP`, and `PVRTII4BPP` (PVRTC2, which
relaxes the square power-of-two restriction that would otherwise disqualify most
of these images). At 4 bpp it is half of DXT5, so the 107 MiB that must keep 8-bit
alpha would become ~53 MiB and would fit. The costs are equally real: a PVRTC
encoder is substantially harder than a DXT one (block colours plus a modulation
signal that interpolates *across* block boundaries, so blocks cannot be compressed
independently), it would be new code in a toolchain that currently depends on
nothing, and PVRTC is designed for photographic content -- it is at its worst on
exactly the hard-edged pixel art that dominates Gameplay0.

The honest summary of the asset work: downscaling saved 25 MiB and moved the
failure by one atlas group, format selection could save at most another ~24 MiB of
which 5 is free, and the demand still exceeds the ceiling by ~86 MiB. None of it
was wasted -- the reductions are correct and they stay -- but no amount of it
substitutes for loading less at once.

### Why the obvious residency fix does not work either

The plan was to defer each upload until the texture is first sampled and evict by
least-recent-use. It cannot be done the way it was described, and the reason is
worth recording so it is not attempted again:

```
.field public [FNA]Microsoft.Xna.Framework.Graphics.Texture2D Texture
```

`Monocle.VirtualTexture.Texture` is a **public field**, not a property. There is
no getter to detour, so there is no point at which "first use" can be observed,
and eviction is unsafe for the same reason -- nulling the field gives a null
dereference at draw time rather than a reload. (Confirmed with `ikdasm` over the
player's own `Celeste.exe`.)

So the remaining options are all larger than a runtime hook, and the choice
between them is a real design decision rather than a next task:

* **Rewrite the field accesses at package time.** The port already stages its own
  copy of `Celeste.exe`, so this touches nothing the player owns -- but it is
  IL rewriting, which this project has so far deliberately avoided, and it would
  need to hold up across the whole assembly.
* **Cut what the startup set contains**, rather than what each item weighs: the
  ending vignettes, credits art and journal/file-select atlases are all resident
  from boot and none is needed until much later.
* **Reconsider the texture format.** The GPU is a PowerVR SGX543, so PVRTC 4bpp
  is available and would halve every UBC3 surface. Unverified: whether sceGxm
  exposes it, and what it does to pixel art.

The next step is therefore the one this document has been deferring under the name
"atlas residency", and it is now the only one left: make the port's
`VirtualTextureLoader` defer the upload until a texture is first sampled and
evict by least-recent-use under a budget. Monocle's `VirtualTexture` already has
the `Reload`/`Unload` pair the design needs, and the port already owns `Reload`.
Excluding the ending and credits assets from startup residency is the same fix
seen from the other end.

Do this before revisiting the heap split. `max-heap-size=96m` against a 96 MiB
newlib heap is currently sized around a working set that should be much smaller,
so any number chosen now would be tuned to the wrong problem.

## RUNNING: Celeste reaches its first frame on hardware

```
[celeste-vita] runtime: game:  - MTN LOAD: 7611ms
[celeste-vita] runtime: game: GAME DISPLAYED (in 40231ms)
[celeste-vita] audio: mixer: 1 voice(s), peak 8348/32767 over the last second
```

Zero texture failures, zero allocation failures, no exception, no coredump, music
playing. Three changes got from "dies during content load" to this, and the first
one is the whole story.

### 1. The memory problem was allocation granularity, not asset size

A CDRAM memblock's size is rounded up to 256 KiB by the kernel, and the driver
allocated one memblock per texture. Celeste's startup working set is 868 textures
holding 78.8 MiB of pixels. Measured over the staged content:

| Group | Files | Actual | As allocated |
|-------|------:|-------:|-------------:|
| `Portraits/` | 736 | 20.25 MiB | **197.00 MiB** |
| `Checkpoints/` | 80 | 2.85 MiB | 21.75 MiB |
| `Mountain/` | 36 | 6.34 MiB | 11.50 MiB |
| four big atlases | 4 | 48.00 MiB | 48.00 MiB |
| **total** | **868** | **78.76 MiB** | **281.75 MiB** |

**203 MiB of the demand was rounding.** A 5 KiB portrait cost 256 KiB.

This retroactively explains every earlier measurement. It is why two rounds of
asset halving moved the CDRAM peak by *zero bytes* -- halving a 5 KiB texture to
1.3 KiB does not change its 256 KiB footprint. It is why a working set that fits
as data could not fit as allocations. And it is why the "96 MiB ceiling" looked
physical: it was rounding waste, measured and mistaken for a wall.

`src/fna3d_gxm/gxm_suballoc.c` carves textures out of multi-MiB slabs with 4 KiB
sub-alignment (sceGxm needs 16), pays the 256 KiB rounding once per slab, and
maps each slab to the GPU once instead of once per texture -- removing 868
mappings. Allocations of 1 MiB or more still get their own block, where the
rounding is a small fraction and a slab would fragment badly. On hardware the 868
textures now occupy 14 MiB of slabs.

### 2. The C heap was reserving 96 MiB to use 4.4

`_newlib_heap_size_user` takes its whole size as one memblock at startup, used or
not, out of the same USER_RW partition the managed heap and the driver compete
for. The watchdog now prints demand against it, and the answer was:

```
c-heap: 4461 KiB in use of 6040 KiB taken (reserve is 98304 KiB)
```

Cut to 32 MiB -- about 7x the observed peak, deliberately not tighter, since FMOD,
SDL, FNA3D and the driver all malloc from here and the sample stops at content
load. That returned **64 MiB** to USER_RW, exactly as predicted:
`free USER_RW` went 148480K -> 214016K.

The old comment claimed "96 MiB stays because it is the value at which graphics
init works". True, and misleading: init worked at 96 because dropping from 128
freed 32 MiB *for the driver*, not because the heap needed 96. A number that
records a symptom outlives the reason for it.

### 3. Static vertex buffers belong in CDRAM

With CDRAM freed, the one remaining failure was a 2005080-byte static buffer --
the mountain model's vertices -- allocated from the contended partition while
CDRAM had room. Static buffers are written once and then only read by the GPU, so
they now prefer CDRAM; dynamic buffers, which the CPU rewrites every frame
(SpriteBatch), stay in cached main RAM where CPU writes are fast. Both fall back
rather than fail.

### Where that leaves the port

Boot to a rendered frame with music, on a retail console, with no allocation
failure anywhere. `MTN LOAD` went from 117064 ms (while failing constantly) to
7611 ms, and time-to-first-frame is 40 s -- slow, and the next thing worth
attacking, but it is loading rather than thrashing.

Still open, and none of it now blocking: the managed heap grew into the freed
space (123432K + 12656K slack), so `max-heap-size=96m` clearly does not bound
what that status line reports and the split wants revisiting with real numbers;
time-to-first-frame; and whether the game is actually *playable* rather than
merely displayed -- input, frame pacing and a real play session are all untested.

## After first frame: where the remaining memory actually goes

The game boots, clears both splash screens (confirmed on the panel) and dies in
`GameLoader.LoadThread` with `OutOfMemoryException`. The stack shows
`String.Substring`, which is incidental -- the managed heap is at its limit and
whichever allocation comes next throws.

### Two of my own measurements were wrong, and both mattered

**`GXM_MemFree` decremented the wrong pool.** It charged every free to
`GXM_MEM_LPDDR_RW` regardless of origin, by its own admission ("the pool a block
came from is not recoverable from the memblock itself"). So the CDRAM and
uncached figures were allocation-only high-water marks while being printed, read
and reasoned from as current residency, and LPDDR's counter could be driven down
by frees of CDRAM blocks. `gxm_mem.c` now keeps a 512-entry `{uid, pool, size}`
table and flags `GXM_MemAccountingSuspect()` if it ever overflows, because a
silently drifting memory report is worse than none.

**`max-heap-size=96m` was never the binding constraint.** It bounds exactly three
things through one counter (`sgen-memory-governor.c:463-477`): the nursery once,
major-heap blocks at 16 KiB each, and LOS sections. It does **not** bound the
8 MiB card table (`sgen-cardtable.c:601`), SGen's internal slabs, mmap'd assembly
images, or alignment slack. `monovita_status_line`'s `heap=` is `vita_mmap`'s
committed total -- a strict superset -- so `heap=104268K` against a 96m cap meant
a governed heap of roughly 85-90 MiB plus ~14 MiB of ungoverned overhead, not a
cap being exceeded. An earlier note here inferred the cap was ineffective; that
inference was wrong. Tried on hardware: **64m dies earlier** (in
`Monocle.VirtualTexture`'s static constructor), **128m dies in the same place as
96m**. 96m stays.

A deadlock hypothesis was also disproved by measurement rather than argument: the
code-write bracket was instrumented with depth/waiters/owner and read
`depth=0 waiters=0 owner=0` at the hang, so the global write mutex was not held.

### Fixed: static vertex buffers were bypassing the suballocator

`GXM_INTERNAL_AddBufferSlot` called `GXM_MemAlloc` directly, so a static buffer
paid a full 256 KiB CDRAM memblock **per renamed slot** -- a 5 KiB static index
buffer cost 256 KiB, exactly the rounding `gxm_suballoc.h` exists to remove. The
slot arrays now hold `GXM_SubHandle` and allocate through the suballocator; the
READ-only attribs give them their own slab family, so they do not fragment the
texture slabs.

### Measured: texture residency, and what is in it

New counters report live sampled textures (render targets excluded), and every
creation of 1 MiB or more names itself:

```
textures: 897 live, 114216K of pixel data      <- 111.5 MiB
27 large textures account for 81.0 MiB of that
```

against a staged startup set of 78.8 MiB. The large ones, identified by size:

| Bytes | What | Needed at boot? |
|------:|------|-----------------|
| 2 x 16 MiB | `Gameplay0`, `Gui0` (4096² DXT5) | yes |
| 7 x 2 MiB + 1 x 4 MiB | 1920x1080 ending vignettes -- `final1..5`, `finalbg`, `hug*` | **no** -- `CS08_Ending` only |
| 6 x ~1 MiB | `credits/` art | **no** -- credits only |
| 3 x ~1 MiB | `textbox/` frames | yes |

**~24 MiB of the budget is ending and credits art, resident from boot and not
shown for hours.** Celeste builds the Portraits atlas with
`AtlasDataFormat.PackerNoAtlas`, which creates and loads a `VirtualTexture` for
every file in the directory, so this is eager by construction.

And the pools, now honestly accounted, at the failure point:

```
c-heap 12643K/32768K | driver LPDDR 66308K unc 14336K CDRAM 97792K
tex-slabs CDRAM 10264K/14336K(5) RAM 21432K/28672K(7) | free USER_RW 13312K CDRAM 0K
```

CDRAM is full at 95.5 MiB with only 10 MiB of it in texture slabs, so ~85 MiB is
direct allocations (48 MiB of big atlases, 18.5 MiB of render-target surfaces,
6 MiB of display buffers, 2 MiB patcher). Textures that cannot fit spill into main
RAM -- `driver LPDDR 66308K` -- where they compete with a ~104 MiB managed heap,
and USER_RW ends with 13 MiB free.

**Moving render targets to uncached main RAM does not help**: `USER_RW_UNCACHE`
draws from the same partition, so every CDRAM byte freed is a main-RAM byte spent,
and both pools are binding simultaneously.

### Solved: a third memory budget was sitting idle the whole time

Every hardware sample this port ever took reported `phycont 26624K` free --
unchanged, boot to failure -- while USER_RW and CDRAM were *simultaneously* at
zero. 26 MiB of physically contiguous main RAM, a budget separate from both, and
nothing in the port had ever allocated from it. It was printed in every memory
line and read past every time, including by me, for several sessions.

`GXM_MEM_PHYCONT_NC_RW` now exists (1 MiB grain, uncached) and
`GXM_RENDER_TARGET_POOL` points at it. That matters more than it sounds:

* Render-target surfaces are 18.5 MiB, and they were in **CDRAM**, the pool that
  actually ran out. Moving them to *uncached main RAM* would have been no gain --
  same partition the texture spill lands in, which is why that option was
  correctly rejected earlier. Phycont is the one destination that costs neither.
* Uncached also satisfies the constraint the driver comments worried about: these
  surfaces are GPU-written and CPU-read, so cached memory served them stale.

Measured effect: driver main-RAM usage fell 48.8 -> 28.3 MiB as textures moved
back into the CDRAM freed underneath them, and **free USER_RW went from 2 MiB to
22-33 MiB**.

With that headroom, `max-heap-size` could finally be raised: 96m -> **128m**. Note
the ordering -- 128m had been tried before and died in exactly the same place,
because the binding constraint was the partition, not the cap. The same change
works now only because phycont freed the partition first. A parameter that
"doesn't help" can simply be waiting on a different fix.

### Where the port is now

```
 - MTN LOAD: 7777ms    - AUDIO LOAD: 11346ms
 - GFX DATA LOAD: 2260ms    - MTN DATA LOAD: 3107ms    - DIA/FONT LOAD: 4558ms
GXM: frame 120 scene 1 on render target ... ending render target scene with 3 draws
GXM: frame 120 scene 1 on backbuffer ... ending backbuffer scene with 4 draws
audio: voice gain 1.000 ... event:/env/amb/worldmap
textures: 897 live, 114216K of pixel data
free USER_RW 32768K
```

Boots, clears both splash screens, loads audio, graphics, mountain data, dialog
and fonts, **renders frames continuously and plays the world-map ambience** -- with
the full art set resident (111.5 MiB, no deferral) and 32 MiB of partition spare.

The deferral diagnostic in `VirtualTextureLoader` (`defer-ending-art.txt`) served
its purpose and is **not needed**: it proved the ~24 MiB of boot-resident ending
and credits art was real by advancing the failure one whole load stage, which is
what justified looking for 24 MiB elsewhere. Phycont then supplied it without
stubbing anything. The diagnostic stays, marker-gated and off, because it is the
cheapest way to re-test that hypothesis if residency ever binds again.

### The next blocker is the suspend race, not memory

At 128m with the stubs on, the run got past dialog and fonts and then died on:

```
monovita: suspend-state failure on thread 0x81b06c08 ('<unnamed>'),
          state ASYNC_SUSPEND_REQUESTED, doing: nothing the port marks
mono FATAL Cannot read suspend state when target ... is in the
          ASYNC_SUSPEND_REQUESTED state
```

That is weakness 0, the cooperative-suspend race this document has carried as
unreproduced for several sessions -- and the state name is the lead worth chasing:
**`ASYNC_SUSPEND_REQUESTED` is the preemptive path, in a build configured for
cooperative suspend** (`ENABLE_COOP_SUSPEND`, hybrid off). Something is asking for
async suspend when nothing should. A larger heap means more collections, which is
presumably why raising the bound made a long-intermittent race easy to hit.

It did not recur on the clean run, so it is still intermittent. But it now has a
reproducer shape (more GC pressure) and a specific contradiction to explain.

### The decision this leaves

The port is roughly 20-30 MiB short, and the cleanest 24 MiB is art that is
resident purely because Celeste enumerates a directory eagerly. Skipping it needs
a way to load a texture *later*, and `VirtualTexture.Texture` is a public field
with no interception point -- so the options are the same three as before, now
priced against a specific 24 MiB:

* **Rewrite the field accesses at package time.** The port stages its own
  `Celeste.exe`, so nothing the player owns is touched, but it is IL rewriting.
* **Placeholder-and-never-reload.** A 1x1 texture for the ending and credits art
  would boot, and would then be visibly wrong when those scenes run. Not
  acceptable as a shipped state, though it would prove the 24 MiB is the gap.
* **PVRTC**, which halves every DXT5 surface and is the only lever that does not
  need a residency mechanism at all.

## The code-write bracket can deadlock against the GC (open, diagnosed)

### Found by fixing the watchdog first

The stall detector had been defeated by its own instrumentation: the watchdog logs
a thread snapshot every tick, `launcher_log` stamps `g_last_log_us`, so "nothing
logged for 25 seconds" could never become true. A hang therefore produced a
resident process, a frozen log and **no coredump** -- the one state that most
needs a dump. Lines written by the watchdog no longer count as progress, and the
very next hang produced a dump on its own.

(The audio thread logs once a second too, so a wedged *loader* with healthy audio
still will not trip it. That is correct behaviour -- something is progressing --
but it means the detector cannot catch a partial hang.)

### The deadlock

```
code-write bracket: depth=1 waiters=1 owner=0x400D033F
```

printed unchanged for fourteen minutes: one thread holding the bracket, one queued
behind it, forever. A thread blocked on a raw `sceKernelLockMutex` is GC-unsafe by
Mono's reckoning -- not at a safepoint, not suspendable -- so stop-the-world cannot
complete while a thread waits there, and if the holder needs that collection to
finish, neither can move.

This also corrects an earlier note in this document. The bracket was instrumented
once before, read `depth=0 waiters=0`, and was cleared as a suspect. That reading
was from a different hang in a different build; the diagnostic was right, the
conclusion drawn from a single sample was not.

### The obvious fix is wrong, and this is the useful part

`MONO_ENTER_GC_SAFE` around the wait looks exactly right and is not:

* **Blocking regions are not nestable.** If the caller is already in one,
  `mono_threads_transition_do_blocking` falls through to its `default:` case and
  calls `mono_fatal_with_history ("Cannot transition thread %p from %s with
  DO_BLOCKING")` -- `mono-threads-state-machine.c:757`. Hit immediately on device.
* **Guarding on `mono_thread_info_current_state () == STATE_RUNNING` does not fix
  it.** That is check-then-act, and the main thread still died at that same fatal
  -- confirmed in a coredump with `pc == lr` at the call. Note
  `STATE_ASYNC_SUSPEND_REQUESTED` *is* handled (it returns
  `DoBlockingPollAndRetry`); it is the `STATE_BLOCKING*` family that is fatal.

**The right primitive is `MonoCoopMutex`** (`mono/utils/mono-coop-mutex.h`), which
performs the transition correctly for every state instead of guessing at it. That
means replacing the `SceUID` mutex in `vita_codeman.c` with a `MonoCoopMutex` plus
explicit recursion tracking, since coop mutexes are not recursive and
`flush_icache` nests inside the caller's bracket.

Reverted to the plain lock in the meantime, with that reasoning recorded at the
site. The deadlock is intermittent -- once in many runs -- while the fatal was
immediate and total, so the plain lock is strictly the better of two known-bad
options. It is not a fix and is not described as one.

### The wait now polls the safepoint instead of blocking

`MonoCoopMutex` was the plan, and reading it changed the answer: its uncontended
path is a `trylock` (no transition at all), but its **contended** path is
`MONO_ENTER_GC_SAFE` -- the same nesting hazard that killed both previous
attempts. Swapping one blocking-region entry for another would not have helped.

What the waiter actually needs is to stay suspendable *without* changing state,
and Mono has exactly that: `mono_threads_state_poll ()`
(`mono-threads-coop.h:29`). A safepoint poll is valid **from** GC-unsafe code --
that is its purpose -- and it is where a thread suspends when a collection is
pending. So `vita_thread_gc_safe_lock_mutex` is now try-lock, poll the safepoint,
sleep 100us, retry. The waiter never transitions, never nests a blocking region,
and is suspendable at every iteration, which is the property stop-the-world needs.

Verified on hardware: all six load stages pass with no fatal. The deadlock it
targets is intermittent -- once in many runs -- so this is *correct by
construction* rather than *proven by reproduction*, and it is described that way
deliberately.

### New and concrete: shutdown races the audio thread

Two consecutive coredumps, taken while the log was frozen, are both from **process
teardown** rather than the hang being chased:

```
thread 0x400c03f5  pc sceKernelFreeMemBlock   lr _free_vita_heap
thread 0x400d0333  pc vorbis_book_decodevv_add
thread 0x40010003  (main) blocked in a kernel wait
```

`_free_vita_heap` is newlib releasing the C heap at exit -- while the FMOD mixer
thread is still inside Vorbis decode, using memory from that heap, and the main
thread waits. Freeing the heap out from under a running thread is a
use-after-free with the timing left to chance.

That is a real shutdown-ordering bug independent of everything else here: the port
never stops the audio thread before the CRT tears the heap down. It matters beyond
tidiness because it corrupts the *evidence* -- a dump taken during teardown says
nothing about why the process decided to exit, and the exit itself is not logged.
Fixing the ordering (stop the mixer, then let the CRT run) would make the next
dump describe the actual failure instead of its aftermath.

### State after this round

All six load stages complete on hardware, repeatably:

```
GFX LOAD 28394ms | MTN LOAD 7757ms | AUDIO LOAD 11264ms
GFX DATA LOAD 2157ms | MTN DATA LOAD 2940ms | DIA/FONT LOAD 4650ms
GAME DISPLAYED (in 41751ms)
```

rendering continuously, world-map ambience playing, no OOM and no fatal. What has
never been observed is `LEVELS LOAD` / `DONE LOADING` -- `AreaData.Load()`, which
parses every map through `BinaryPacker` and `RunLengthEncoding`. It has run for
fourteen minutes without completing or failing. Whether that is pathological
slowness on a 444 MHz CPU with heavy string churn, or the bracket deadlock again,
is the open question -- and the two are distinguishable now that a hang reliably
produces a dump.

## The answer was in a file on the memory card

`AreaData.Load()` was never hanging. It was running out of memory, and Celeste had
been writing the reason down the whole time:

```
System.OutOfMemoryException
  at System.Text.StringBuilder.ExpandByABlock / Append (char, int repeatCount)
  at Celeste.RunLengthEncoding.Decode (System.Byte[] bytes)
  at Celeste.BinaryPacker.ReadElement / FromBinary
  at Celeste.MapData.Load ()  ->  MapData..ctor (AreaKey)
  at Celeste.AreaData.Load ()  ->  GameLoader.LoadThread ()
```

`ux0:data/Celeste/errorLog.txt`. Celeste catches the exception on its loader
thread, writes that file, asks the OS to open it, and exits.

**Why it took three rounds to find.** On a console there is no viewer, so the port
logged "shell-execute ignored" and dropped the filename on the floor. The launcher
log therefore ended mid-load with no error at all, and the process exited via
`exit()` with nothing explaining it -- so the coredumps that followed were taken
during CRT teardown and described the aftermath. Two separate rounds of diagnosis
were spent reading them: first concluding `sceKernelFreeMemBlock` was blocking,
then that a lock deadlock had recurred. Both readings were of a dump that
structurally could not answer the question.

**Fixed at the source.** The shell-execute stub now echoes the tail of whatever
file it was asked to open into the launcher log. Anything the game thought worth
showing a human belongs in the log a human reads. Three rounds is the price of that
one dropped filename.

### Two real bugs found on the way, both worth having independently

**A use-after-free at shutdown.** The FMOD mixer thread was still inside Vorbis
decode (`vorbis_book_decodevv_add`, `mdct_backward`) while the CRT freed the newlib
heap it allocates from -- `sceKernelFreeMemBlock` via `_free_vita_heap`, in three
consecutive dumps. `fv_mixer_shutdown` existed but was only reachable through
`FMOD_Studio_System_Release`, which an abnormal exit never runs. Now stopped two
ways: an ordered teardown when `monovita_run` returns, and an `atexit` handler that
covers the `exit()` paths that never get there. (`abort()` bypasses `atexit`, and
the comment says so; the observed exits are the `exit()` epilogue.)

**A stall detector that could not detect stalls.** The watchdog logged a thread
snapshot every tick and `launcher_log` stamped the progress timer, so "nothing
logged for 25 seconds" could never become true. A hang produced a resident process,
a frozen log and no dump. The watchdog's own lines no longer count as progress, and
the next hang dumped itself -- which is how everything above became visible.

### The lock wait, after two wrong fixes

`MONO_ENTER_GC_SAFE` around the code-write wait was tried twice and is wrong both
times: blocking regions are not nestable, so from a caller already in one
`mono_threads_transition_do_blocking` hits `mono_fatal_with_history`
(`mono-threads-state-machine.c:757`), and guarding on `STATE_RUNNING` is
check-then-act -- the main thread still died there, `pc == lr` in the dump.
`MonoCoopMutex` has the same hazard on its contended path.

What the waiter needs is to stay suspendable *without* changing state, which is
exactly `mono_threads_state_poll ()`. The wait is now try-lock, poll the safepoint,
sleep 100us, retry. Correct by construction; the deadlock it targets is too
intermittent to call it proven by reproduction.

### Where this leaves it

With `max-heap-size` raised 128m -> 176m the map-decode OOM is gone: no
`OutOfMemoryException`, no `errorLog.txt` entry, no exit. But `LEVELS LOAD` still
never arrives -- eighteen minutes of running, log growing (audio alive), heap steady
at 104 MiB with 43 MiB of partition free. So the failure has changed from "dies
decoding maps" to "does not finish decoding maps", with no error to point at.

That is the open question, and it is now a performance question rather than a
memory one: `RunLengthEncoding.Decode` appends char-by-char into a `StringBuilder`
for every tile of every map, which is the worst possible shape for a 444 MHz CPU
with a bounded heap and a serial collector. Worth measuring before assuming: log
per-map timings from `MapData.Load` to see whether it is progressing slowly or
stopped entirely.

## Thread priority, and what the loader stall actually is

### Nothing in this port had ever set a thread priority

Reported from the panel: during map loading the audio "breaks up really badly" and
the game runs at roughly 10 fps. Both come from the same omission -- the mixer was
created with `pthread_create(NULL)`, Mono's threads take pthread defaults, and the
launcher's helpers were the only threads with an explicit priority at all. So the
one thread with a hard realtime deadline competed on equal terms with a loader
saturating the CPU. `sceAudioOutOutput` blocks until the previous grain is
consumed, so losing that race is an audible gap rather than a dropped frame.

The mixer is now a Vita thread (`sceKernelCreateThread`, priority `0x40`, joined
with `sceKernelWaitThreadEnd`) rather than a pthread, because `pthread_create`
cannot express a priority. `0x40` is what the launcher already uses and sits above
the pthread default the runtime's threads get.

### The priorities, measured

Both numbers, from `sceKernelGetThreadInfo` rather than assumption:

```
mixer: priority 96 (this caller runs at 128; lower is higher priority)
```

The runtime's threads run at **128**; the mixer now sits at **96**. Vita user
priorities run 0x40 (64, highest) to 0xBF.

The first attempt used **0x40**, copied from the launcher's helper threads, and that
was wrong for a specific reason: those helpers sleep almost all the time, whereas
the mixer works continuously. At the top of the range it starved the work it exists
to accompany, and not subtly -- a loading run went **seven minutes without reaching
`GFX LOAD`**, against 28 seconds before and after. 0x60 restores normal load speed
while still outranking 128.

General lesson for this port: copying a priority from another thread in the same
codebase is not a default, it is a claim about duty cycle.

### The stall is the loader thread alone

Three instruments were needed to establish that, because each of the first two was
blind to it:

1. **A map-progress counter in the state probe.** `AreaData.Load` ends by
   constructing a `MapData` per area, so counting areas with a non-null
   `Mode[0].MapData` measures progress directly. It reports `maps=k/11`.
2. **A managed heartbeat read by the native watchdog.** The launcher's watchdog
   fires on "nothing logged for 25 seconds", and the audio thread logs every
   second, so it could never see a stalled loader. A counter bumped from managed
   code and read from a native thread stops exactly when the managed world stops --
   and native threads keep running through a stop-the-world.
3. **A deliberate-fault door** (`vita_thread_force_fault`) so managed code can
   request a coredump of a state nothing else can catch.

What they show: `maps` sits at 1/11 (2/11 and 3/11 on other runs) for minutes at a
time while the **heartbeat keeps ticking** and the probe keeps printing. So managed
code is running, the managed world is not stopped, and the code-write bracket reads
`depth=0 waiters=0`. It is the loader thread specifically that is not advancing.

That rules out, with evidence rather than argument: the stop-the-world hypothesis
(the heartbeat would freeze), the code-write deadlock (the bracket is clear), a
truncated map file (all 27 files in `Content/Maps` are byte-identical to the
player's install), and memory exhaustion (no OOM, no `errorLog.txt` entry, heap
steady well under its bound).

**The stall point varies between runs**, and an earlier note called it
deterministic on two samples that happened to agree. With more: after `MTN LOAD`
and before `AUDIO LOAD`; at `maps=1/11`; at `2/11`; at `3/11`. A varying stall point
is a race, not a slow path -- and that retraction matters, because a deterministic
stall on one map is what sent two rounds of effort at that map's data.

**Still unexplained** is what the loader is doing. Its sticky mark says "compiling
a method (JIT)", which only means that is the last marked site it entered. The
marker-gated stall dump (`dump-on-map-stall.txt`) reports itself ARMED and works as
written -- it simply cannot fire for most of these stalls, because it watches the
map counter and the recent stalls happen *before* `AreaData.Load` has built `Areas`
at all. It needs to watch a signal that exists from boot rather than one that
appears two thirds of the way through loading.

### Two of my own bugs, found and fixed

* **The `errorLog.txt` echo fed itself.** Handed a path that was the launcher log,
  it read a line, wrote it back through `monovita_logf`, read what it wrote, and so
  on -- 124 KiB of nested `monovita: |` prefixes burying the run's real output. Now
  skips any `.log` file and caps at 60 lines. (The echo itself was worth adding: it
  is what surfaced the map-decode `OutOfMemoryException`.)
* **The progress counter could not report during loading.** `Describe()` returned
  early on `"no scene"`, and "no scene" is exactly the state the loader sits in, so
  the counter was silent precisely when it was needed.

### Tried and reverted: nursery-size=16m

Sound reasoning, wrong result. The churn is short-lived (`RunLengthEncoding.Decode`
appends char-by-char into a `StringBuilder` per tile), which is what a nursery
absorbs. Measured: committed heap 104 -> 128 MiB, free `USER_RW` 43 -> 18 MiB, and
no progress gained. A bigger nursery trades frequent short pauses for rarer long
ones, which does not help a thread that is already the bottleneck, and it costs 16
MiB of a partition with none to spare. Recorded at the site so it is not retried
blind.

## Current state, and four things measured rather than assumed

### What works on hardware, repeatably

Boots, clears both splash screens, renders continuously, plays world-map ambience,
and completes every load stage up to map decoding:

```
GFX LOAD 28.5s | MTN LOAD 7.8s | AUDIO LOAD 11.2s
GFX DATA 2.1s  | MTN DATA 3.0s | DIA/FONT 4.6s | GAME DISPLAYED 41.9s
```

`AreaData.Load` then decodes maps, reaching `maps=1/11` to `3/11` before either
crawling or wedging. `LEVELS LOAD` has never been reached.

### The deadlock is real, is understood, and now recovers

A coredump caught it exactly: two threads parked in the code-write bracket's wait
while the mixer and watchdog ran on normally. The mechanism is that Mono propagates
exceptions with **longjmp**, which does not run the GCC `cleanup` handler that
releases the bracket -- so an exception thrown inside an ARM32 emitter leaks the
mutex permanently and every later writer waits forever.

Rather than pretend a lock discipline survives longjmp, the wait detects an
abandoned holder (5 seconds; real contention is microseconds) and takes it over,
logging loudly. That is a deliberate correctness risk -- a genuine mid-write
owner would be joined by a second writer -- taken because the alternative is a
guaranteed hang, and it is never silent.

**That takeover did not actually work for a long time, and it is why stalled runs
never recovered.** It called `sceKernelUnlockMutex` from the waiting thread, and a
Vita mutex can only be unlocked by its owner, so it reported a recovery it was
incapable of performing. Ownership is now an atomic word rather than a kernel
mutex, which is what makes a takeover possible at all -- see "SOLVED: why a stalled
run never recovered" below for the log evidence and the reasoning.

### Four hypotheses killed by measurement

Each of these looked plausible and cost a build to disprove. Recording them so they
are not re-attempted:

| Hypothesis | Test | Result |
|---|---|---|
| The interpreter avoids the JIT/codeman path and will load | `use-interpreter.txt` on device | **No.** `engine=interp` confirmed, then *zero* load stages in 12 minutes. Interpretation is far too slow to be a fallback here. |
| mmap churn (a memblock syscall + full memset per allocation) is the cost | Counted the log's block returns | **No.** 69 per run, not thousands. Not a hot path. |
| Opening/closing the VM domain per write bracket is the cost | Kept the domain open across same-thread emissions | **No.** GFX LOAD 28.4s -> 28.6s, unchanged. Kept anyway: strictly fewer syscalls, no downside beyond a W+X window that already existed. |
| The stall is deterministic on one map, so it is that map's data | More samples | **No.** It stalls after `MTN LOAD`, at 1/11, at 2/11, at 3/11. A varying point is a race, not a slow path -- and all 27 map files are byte-identical to the player's install. |

### Thread priorities, now measured

```
mixer: priority 96 (this caller runs at 128; lower is higher priority)
```

Nothing in the port had ever set a priority: the mixer took pthread defaults, in
the same band as the runtime's threads, which is why audio broke up whenever the
loader saturated the CPU. Fixed -- but the first attempt used 0x40 (64, the top of
the range), copied from the launcher's helpers, and that starved the loader badly
enough that a run went **seven minutes without reaching `GFX LOAD`**. 0x60 keeps
audio above the runtime's 128 without outranking everything.

The lesson worth keeping: copying a priority from another thread in the same
codebase is not a default, it is a claim about duty cycle, and those helpers sleep
almost always while the mixer never does.

### Instrumentation that had to be built, and one that failed

* The launcher's stall watchdog could not detect stalls: it logged every tick and
  its own logging reset the timer. Fixed, and then fixed again for the audio
  thread's per-second heartbeat.
* A managed heartbeat read by the **native** watchdog, because a stop-the-world
  freezes every managed thread while native threads keep running.
* A deliberate-fault door so managed code can request a coredump.
* A map-progress counter (`maps=k/11`) and loader stage flags (`load=adL`).
* **A managed-side stall check that never fired.** Reported itself ARMED, logic
  correct on inspection, never counted. Rather than keep debugging the instrument,
  the detection was moved to the native watchdog, which is proven. Noted because
  two rounds went into the instrument instead of the bug.

## The map decoder: right algorithm, wrong delivery

`Celeste.RunLengthEncoding.Decode` is the port's worst hot spot. The game writes it
as a `StringBuilder` with no capacity, appending char by char:

```csharp
StringBuilder str = new StringBuilder ();
for (int i = 0; i < bytes.Length; i += 2)
    str.Append ((char) bytes[i + 1], bytes[i]);
return str.ToString ();
```

Every string in every map goes through it, so a chain of chunk allocations plus a
final copy is paid thousands of times per area. It is also where the process used to
die outright -- `ExpandByABlock`, out of memory -- before the heap bound was raised.

`CelesteVita.FastRle.Decode` replaces it with the obvious fix, which is only
available because the output length is knowable in advance: the encoding is
(count, char) pairs, so one cheap pass sums the counts, then a single exact-sized
`char[]` is filled once and turned into one string. No growth, no chunk chain.

### The algorithm is verified; the detour is not

`src/contenthook/tests/rletest.cs` compares it against the game's own
implementation -- transliterated from the decompiled CIL, kept deliberately slow and
obvious so agreement is evidence rather than a restatement of the same idea. **4010
checks, 0 failures**: every edge shape (zero-length runs, odd input length, maximum
run of 255, NUL, high bytes that become U+00FF) plus 4000 randomised inputs biased
toward the small and zero counts where an exact-size buffer is easiest to get wrong.
Wired into the host suite, so it runs every time.

**And yet enabling it made the port worse.** Two consecutive hardware runs with the
detour installed stalled after two load stages; with it removed, six stages complete
again, immediately and repeatably. That is a clean A/B, so the detour is gated
behind `ux0:data/Celeste/fast-rle.txt` and is **off by default**.

Worth being precise about what is and is not known:

* The replacement's *output* is not in doubt. 4010 host comparisons against the
  game's own code is stronger evidence than the port has for most of its behaviour.
* The *delivery mechanism* is in doubt. The same 8-byte absolute-jump patch works
  for `Monocle.VirtualTexture.Reload`, so the machinery is sound in general; what
  differs here is a small, extremely hot method that the JIT may have inlined into
  callers, and `mono_compile_method` being called on a game method earlier in
  startup than the game would have compiled it itself.
* The stall it correlates with is one the port already had intermittently at exactly
  that point, so correlation over two runs is suggestive rather than conclusive --
  which is the reason for a marker rather than a revert. The code, the test and the
  evidence all stay.

Next step for it, when the intermittent stall is understood well enough to attribute
a run: enable the marker, and if it still regresses, replace the entry-point patch
with a call-site approach rather than assuming the algorithm.

## First measured performance win: 38% off time to first frame

Startup was 42 seconds to the first rendered frame. It is now **26**.

| Phase | Before | After |
|---|---:|---:|
| `GFX LOAD` | 28.4s | **15.4s** |
| `MTN LOAD` | 7.8s | **5.1s** |
| **to first frame** | **41.9s** | **25.9s** |

### How it was found: time the phases, do not guess at them

`GFX LOAD` was two thirds of startup, and the obvious suspects were the GPU upload
and the DXT decode. Both were wrong. Timing each phase separately on hardware:

```
[cvtx] phases after 600 textures: File.Exists 4021ms, read+decode 14965ms, GPU upload 3565ms
```

**84% filesystem.** ~30 ms per file for containers averaging 25 KiB, paid 868 times
before the first frame; the GPU upload -- the part that looks like the real work --
was a seventh of it. The cost is per-file, not per-byte, so the fix is fewer files
rather than smaller ones.

`Content/cvtx.pak` concatenates all 1065 containers with an index
(`stage_cvtx_pak` in `tools/package.py`, read by `src/contenthook/CvtxPak.cs`), so
868 opens become one open and 868 seeks. Measured after: read+decode 17.9s -> 7.9s at
600 textures, `pak 600/file 0` -- every texture served from the archive, no
fallbacks, no errors.

### Two things worth keeping from the process

**A phase's measured cost is not its marginal cost.** The loader probed
`File.Exists` and then opened the file: two directory lookups per texture, the probe
alone costing 4021 ms. Removing it saved only ~1.1 s, because the open then pays the
lookup the probe used to warm. Still kept -- strictly less work -- but the 4-second
figure would have been a bad prediction of the win.

**Format verified before uploading.** The archive is 182 MiB at under a megabyte a
second, so a format bug costs four minutes per attempt. A Python reader mirroring the
C# parser checked the index, compared 40 random entries against their standalone
files byte-for-byte, and checked every offset for bounds and overlap -- all before
the first upload, which then worked first time.

### Deliberately not a hard dependency

The standalone `.cvtx` files are still staged. The archive duplicates them, costing
card space -- the cheapest resource here -- and buys per-asset fallback plus
compatibility with an older runtime. A missing optimisation must never be a missing
texture, and `CvtxImage.ParseHeader` is shared by both paths so an archive gets
exactly the same validation as a file.

## Weakness 0 caught and fixed: the shutdown path uses preemptive suspend

This document has carried a cooperative-suspend race as unreproduced for several
sessions. A repeat load test caught it, and it names its target:

```
monovita: suspend-state failure on thread 0x81df2628 ('CV_STATE_PROBE'),
          state ASYNC_SUSPEND_REQUESTED, doing: nothing the port marks
mono FATAL Cannot read suspend state when target ... is in the
          ASYNC_SUSPEND_REQUESTED state
```

### What it actually is

Mono's shutdown suspends every other thread through
`mono_thread_info_safe_suspend_and_run` -- the **preemptive** mechanism, reached only
from `Thread.Abort`, `Thread.Suspend`, thread dumps and shutdown. That path calls
`is_thread_in_critical_region`, which reads the target's saved suspend state. A
thread that has been *asked* to suspend but has not yet reached a poll point has no
valid saved state, and `mono_thread_info_get_suspend_state` treats that as
unreachable and calls `g_error`.

Under full-cooperative suspend, "asked but not yet polled" is not an error. It is the
normal transient condition, and the thread leaves it at its next safepoint. So an
ordinary exit could kill the process, which is why this looked random: it depended on
which thread happened not to have polled when shutdown ran.

`CV_STATE_PROBE` is not uniquely at fault -- the target is whichever thread had not
yet polled. It showed up because the port had added a thread that does nothing but
observe.

### The fix, which the surrounding code was already shaped for

`suspend_sync_nolock` already knows what to do with a thread it cannot inspect: it
resumes it, backs off, and retries. So `is_thread_in_critical_region` now reports
`TRUE` for `STATE_ASYNC_SUSPEND_REQUESTED` and `STATE_BLOCKING_SUSPEND_REQUESTED`
instead of reading a state that does not exist yet, which routes the case into that
loop. That *is* the cooperative semantics of "wait for the target to reach a
safepoint" -- no new mechanism, just not treating a transient state as fatal.

### The first version of the fix was also wrong, and the second is measured

Reporting "in a critical region" sent the caller into its resume-and-retry path --
and `REQUEST_RESUME` is not a legal transition out of `ASYNC_SUSPEND_REQUESTED`
either, so it swapped one fatal for another:

```
mono FATAL Cannot transition thread ... from ASYNC_SUSPEND_REQUESTED with REQUEST_RESUME
```

A thread that has not suspended must be **waited for**, not resumed. So
`suspend_sync_nolock` now polls the target's state after requesting suspension and
waits, up to ~2 seconds, for it to leave the requested state; on timeout it logs and
returns NULL, which the caller treats as "could not suspend" -- for the shutdown path
that leaves one thread running, which beats aborting the process, and it is loud
rather than silent.

**Measured with `scripts/vita-loadtest.sh`.** The first arm read:

```
reached all six stages: 4 of 4
crashes: 0,0,0,0
```

and on that basis this section briefly claimed the port "completes every load stage on
every run". **It does not, and one four-run arm was not enough to say so.** Repeating
on the same configuration gave 2 of 3, and the aggregate across arms is roughly
**6 of 7** -- the fatal suspend crash is gone, which is the real result, but an
intermittent stall after two load stages remains and is not explained.

What the fix demonstrably did: no run since has produced
`Cannot read suspend state`, where most arms before it did. What it did not do: make
loading reliable. Those are different claims and the first one should not have been
inflated into the second.

### And the diagnostic that provoked it is now opt-in

`StateProbe` is scaffolding: it exists to report scene, room, and load progress.
Having it add a managed thread to the shutdown suspend path in an ordinary run is
poor judgement regardless of the runtime bug, so it is behind
`ux0:data/Celeste/state-probe.txt` and off by default. The runtime fix stands on its
own; this only stops a diagnostic from contributing.

## The instrument was the bug: measured, with numbers

`StateProbe` exists to report scene, room and load progress. Repeat-run data from
`scripts/vita-loadtest.sh`:

| Configuration | Runs reaching all six load stages |
|---|---|
| Probe on, game decoder | 2 of 3 |
| Probe on, fast RLE decoder | 2 of 4 |
| Probe off (first measurement) | 4 of 4 |
| **Probe off, re-measured with the harness bug fixed** | **3 of 4** |

Four of seven with it; three of four without, once the measurement itself was
trustworthy. Suggestive rather than conclusive at these sample sizes -- the honest
reading is "probably helps, not established" -- and the first 4-of-4 was partly an
artifact of the stale-log bug described below.

**Caveat, found after those numbers were taken.** The harness fetched the device log
with `curl -o`, which leaves the previous contents in place when a transfer fails --
so a run could be scored against the *previous arm's* log. It was caught when a run
reported `crashed` and `[RLE decoder replaced]` while the device demonstrably had no
`fast-rle.txt` on it. The harness now fetches to a scratch file and only promotes it
when the transfer produced something, and the table above is being re-measured with
the fix. A stale file is worse than no file, because it looks exactly like data --
which is the same failure mode as the diagnostics this section is about. It also named itself in the
suspend-state crash. So the thread whose only job was to observe loading was
destabilising it -- and every conclusion drawn about "the intermittent early stall"
was drawn from runs that were carrying it.

This is the second time in this port that instrumentation changed the thing it
measured, and the earlier case is recorded a few sections up: a 20 Hz probe that
provoked a suspend race, and per-site JIT logging that produced 1,050 compiles and
200 KB of output while never reaching the failure. The pattern is consistent enough
to state as a rule:

**A diagnostic that adds a thread, a lock, or a syscall to the path under test is a
change to the program, and has to be A/B'd like any other change before its output
is trusted.** Cheap to check with the load-test harness; expensive to skip, because
the false conclusions look like data.

Practical consequences already applied:

* `StateProbe` is opt-in (`ux0:data/Celeste/state-probe.txt`), off by default.
* The load-test harness reports which markers were active per run, so a result can
  never be silently attributed to the wrong configuration.
* Where a signal is genuinely needed during a failure, prefer one that costs the
  target nothing: the game's own log lines, or a counter read by a thread that was
  already running. The native watchdog reading a managed heartbeat works for exactly
  this reason.

## Map loading fails on memory, not time -- and the arithmetic says why

A 25-minute run settles what `AreaData.Load` is actually doing. It is not stuck and
it is not merely slow: it exhausts the partition and the process exits.

```
vita_mmap: sceKernelAllocMemBlock(147456 bytes) FAILED 0x80024302
    -- free USER_RW -2048K, CDRAM 0K, phycont 8192K (failure #6)
... failures #7, #8 ...
CRT exit reached (exit() path) -- stopping audio before the heap is torn down
```

Three pools at once: main RAM over-subscribed, CDRAM empty, and phycont down to
8 MiB of its 26 (the render targets took the rest).

### The sum does not close

USER_RW is about 241 MiB. Against it:

| Consumer | MiB |
|---|---:|
| C heap reservation | 32 |
| Driver, main RAM (textures that would not fit CDRAM, buffers) | 50-65 |
| Managed heap, if it ever reached its bound | 176 |
| **Total** | **258-273** |

### Heap tuning is exhausted, measured at three bounds

| `max-heap-size` | Outcome |
|---|---|
| 128m | OOM inside map decode |
| 144m | reaches all six stages, then exits out of memory |
| 176m | reaches all six stages, then exits out of memory |

144m was chosen to be a bound the partition can actually honour -- 32 (C heap) + 65
(driver) + 144 = 241, exactly the partition -- and it fails the same way. So the bound
is not the lever: the working set is simply larger than the machine, and no value
here rescues it. Recorded so this is not tried a fourth time.

So `max-heap-size=176m` is **over-committed against the partition** -- the heap cannot
actually reach its bound, and the run dies attempting it. Raising the bound was the
right call when the failure was a premature OOM at 128m; it is not a way to give
Celeste's full map set the memory it wants, because that memory does not exist.

### What this rules in and out

* **Not a decode-speed problem.** The fast RLE decoder is verified correct and cannot
  help here: finishing sooner does not reduce peak residency, and peak is what fails.
* **Not the suspend race, the code-write bracket, or the state probe.** All three are
  now fixed or gated, and this run reached every load stage cleanly before failing.
* **It is residency.** Celeste's `AreaData.Load` constructs a `MapData` for every
  area and every mode it has -- up to 27 maps -- and holds all of them. The object
  graph per map (entities, decals, tile strings) is the cost, not the file bytes.

### The three options, priced

1. **Free memory elsewhere -- TRIED, AND IT IS NOT ENOUGH.** The largest identified
   block is ~24 MiB of ending and credits art resident from boot. Deferring it works:
   texture residency went 111.5 -> 92 MiB, confirmed in the log. The run still exits
   out of memory in exactly the same place:

   ```
   free USER_RW -2048K, CDRAM 0K, phycont 8192K
   ```

   And the reason is instructive. Freeing texture memory does not become heap
   headroom: CDRAM simply absorbs the textures that had been spilling into main RAM,
   so CDRAM returns to zero free and the managed heap is no better off. To help the
   heap, the memory has to be freed *in main RAM specifically* -- and the driver's
   main-RAM use is mostly spill that will re-expand to fill whatever is freed.

   So this option is closed as a standalone fix. It would still be worth doing
   alongside one of the others, but on its own it buys one load stage and no more.
2. **Do not hold every map.** Structurally the right answer and the one Celeste's own
   design fights: `AreaData.Load` is eager by construction. Deferring it means
   rewriting field accesses at package time, which this project has so far declined.
3. **Stage fewer maps.** Not staging B and C sides would roughly halve the map set.
   That is content loss rather than an effect being cut, so it is a decision for the
   person whose game it is, not a fix to apply quietly.

None of these is a small change, and the choice between them is a judgement about
what the port is for. That is the honest state of the blocker.

## Designed but not built: driver-side lazy textures

The deferral marker (`defer-ending-art.txt`) frees ~24 MiB by loading the ending and
credits art as 1x1 stubs. It works and it is honest about what it is -- those scenes
would render wrong -- but it is a staged tradeoff, not the fix. This is the fix, with
the integration points, so it can be picked up without re-deriving it.

### Why the obvious approaches do not work

* **Load on first access.** `Monocle.VirtualTexture.Texture` is a public *field*, not a
  property (confirmed with `ikdasm` on the player's own `Celeste.exe`), so there is no
  getter to detour and no moment at which "first use" can be observed.
* **Stub with correct dimensions, fill later.** A `Texture2D` created at the real size
  allocates its GPU memory immediately, which is the memory being saved. A 1x1 stub
  avoids that but bakes 1x1 into `MTexture`'s rect and the sprite's own width and
  height, so filling it afterwards still draws wrong.
* **Reload at the right moment.** `VirtualTexture.Reload()` is reachable by reflection,
  but nothing tells the port when the ending scene is about to start, and adding a
  watcher thread is exactly what destabilised runs before.

### The shape that does work

Put the laziness in the **driver**, where allocation actually happens, so the managed
side never sees a difference:

1. `FNA3D_CreateTexture2D` records width, height and format, and creates the
   `SceGxmTexture` descriptor, but allocates **no pixel memory**. Managed code gets a
   texture whose dimensions are correct, so `MTexture` rects and sprite sizes are right.
2. The content hook registers, per texture, where its bytes live -- which is now a
   single `cvtx.pak` entry name, so this is one string, not a file handle.
3. On first **bind** (`GXM_VerifyPixelSampler` and the cube/render-target paths),
   a texture with no backing allocates from the suballocator and reads its pak slice.
   That is already a fast path: the archive is open and indexed.
4. Under pressure -- `GXM_SubAlloc` returning NULL -- evict the least-recently-bound
   resident texture and retry. `lastUseFrame` already exists on `GXM_Texture` for the
   upload-sync logic, so the LRU key is in place.

### What makes this safe here, and what to watch

Safe: the port already owns every texture allocation, the pak read is measured at
~8 ms per texture, and eviction can only touch textures not bound in the current
frame -- `GXM_DISPLAY_MAX_PENDING` already defines that window.

Watch: a texture bound for the first time mid-frame pays a file read inside a scene,
which is a frame-time spike rather than a correctness problem; and the eviction
policy must never evict a render target (`isRenderTarget` is already on the struct).

Rough size: a few hundred lines in `FNA3D_Driver_GXM.c` plus a registration call from
the content hook. It replaces the deferral marker entirely and, unlike it, costs
nothing visually.

## MILESTONE: Celeste finishes loading

```
GAME DISPLAYED (in 23267ms)
 - LEVELS LOAD: 26096ms
DONE LOADING (in 71516ms)
```

`DONE LOADING` had never been reached before. Every load stage completes, `AreaData`
decodes all of Celeste's maps, and the run ends with **zero allocation refusals**.

### What it took, and in what order

No single change did it; each freed room in the partition the managed heap starves in:

| Change | Freed |
|---|---|
| Render targets to phycont, a 26 MiB pool nothing had ever used | ~18 MiB of CDRAM, so textures stopped spilling into main RAM |
| `Content/cvtx.pak` | not memory, but 13 s of startup |
| C-heap reserve 96 -> 32 -> 24 MiB, against a measured 14 MiB peak | 72 MiB cumulatively |
| `max-heap-size` 176m -> 144m, a bound the partition can honour | stopped SGen growing toward a bound that did not exist |
| Ending/credits art deferred (`defer-ending-art.txt`) | ~20 MiB of texture residency |
| GXM ring buffers halved from Sony's sample sizes (14 -> 7 MiB) | 7 MiB of uncached main RAM |

The last one is what removed the final refusals. The rings were sample defaults never
measured against this game -- 8 MiB of vertex ring for a 2D title the port's own logging
shows drawing a handful of primitives per scene -- and a short ring makes sceGxm stall,
not corrupt, so it was the safe direction to cut.

### The next blocker, precisely

The game now exits **cleanly** -- `managed Main returned 0`, then the port's orderly
teardown -- because Celeste caught this and wrote it to `errorLog.txt`:

```
System.InvalidOperationException: GXM: no depth buffer for this render target;
    falling back to a disabled surface, which is known to fault the GPU on hardware
  at FNA3D_SetRenderTargets  ->  GraphicsDevice.SetRenderTargets
```

The Overworld transition sets a render target whose depth buffer could not be
allocated, and the driver refuses rather than binding a disabled surface (which it
documents as faulting the GPU here). So this is still memory, surfacing one layer
further on.

Depth/stencil is the largest main-RAM consumer the driver has after textures: five
bytes per pixel over a 32-aligned area, which for a 1922x1082 target is **10.6 MiB
each**, and a level creates several. Nothing in the pool changes touched them.

**The obvious fix is sharing.** Render targets of the same dimensions that are never
bound simultaneously can share one depth buffer -- standard practice, and Celeste's
targets are mostly the same handful of sizes. That is a driver change in
`EnsureTargetDepth`/`GenDepthStencilRenderbuffer`, needs no game-code change and no
scope decision, and would return tens of megabytes.

### FIXED, but not by sharing between same-sized targets

Sharing by dimension was the wrong shape, and checking the game's own code before
writing it is what showed why. Celeste's render targets are mostly *unique* sizes, so
same-size sharing would have returned about 2 MiB, not tens:

| Target(s) | Size | Depth+stencil |
|---|---|---|
| `hud-target`, `wipe-target` | 1922x1082 | 10.1 MiB each |
| `journal-a`, `journal-b` | 1610x1000 | 8.0 MiB each |
| `LightBuffer` | 1024x1024 | 5.1 MiB |
| `SpeedRings`, `trail-manager` | 512x512 | 1.3 MiB each |
| ~13 gameplay buffers, mirrors, lightning | 320x180 and smaller | ~5 MiB total |

The real observation is that **the game asks for depth on exactly two of them**:

```
$ grep -rnoE 'CreateRenderTarget\([^)]*depth: true[^)]*\)' ref-celeste-wasm/*.cs
MountainModel.cs:186:   CreateRenderTarget("mountain-a", width, height, depth: true, preserve: false)
WaveDashPresentation.cs:214: CreateRenderTarget("WaveDash-Buffer", ScreenWidth, ScreenHeight, depth: true)
```

Everything else is `DepthFormat.None`, and FNA reflects that faithfully: it passes a
depth renderbuffer to `SetRenderTargets` for those two and `NULL` for the rest. The
driver was fabricating a private plane for every `NULL` case, purely because a disabled
surface faults the GPU here. That is ~50 MiB of memory the game never asked for and
nothing ever reads.

So: **one shared plane for every depth-less target**, sized to the largest, with a
per-texture surface descriptor (the stride differs) pointing into it. 50 MiB becomes
10.1 MiB, and every target smaller than the largest is free.

Three facts make it safe, and all three are needed:

1. Only one scene is ever open, and scenes on one context execute in submission order,
   so two targets never use the plane at once.
2. Nothing reads these planes. The memory exists only because the hardware insists on
   a destination.
3. Nothing writes them either -- which is what keeps the `0xAA`/`0x55` priming valid
   for the life of the process. The two targets that *do* write depth have their own
   buffers, and the driver now also suppresses depth writes and depth/stencil clears
   while the shared plane is bound. Both are no-ops in XNA for a target with no depth
   buffer, so this matches the reference behaviour rather than diverging from it.

Point 3 is the one worth being careful about. The priming pattern is load-bearing and
still unexplained (see the comment in `GXM_INTERNAL_EnsureScratchDepth`); sharing would
have been a real hazard if any pass could overwrite it with in-range depth values. A
one-shot warning now fires if a pass ever enables depth writes on a depth-less target,
so the assumption is monitored rather than assumed. **It fires** -- some pass does ask
-- which is exactly why the suppression, not just the sharing, was necessary.

Measured on hardware: the plane goes straight to its maximum (`10370 KiB`) during
startup, because `HudTarget` and `WipeTarget` are created in `Celeste.Initialize`. It
therefore never grows at a tight moment, and the growth path stays as a fallback rather
than something the game exercises. Load time is unchanged (`DONE LOADING (in 71835ms)`),
and the game now runs past the Overworld transition that used to end the run:

```
GXM: shared depth/stencil plane is now 2123776 samples (10370 KiB)
GXM: frame 960 scene 1 on backbuffer
audio: mixer: 2 voice(s), peak 17559/32767 over the last second
```

Frames advancing with music playing, where before it wrote `errorLog.txt` and exited.

## Where a frame's time actually goes

With the game finally running past its first screens, "it is slow" needed to become a
number. The driver now keeps per-frame counters and reports them once a second:
wall-clock per frame, CPU blocked in `sceGxmFinish`, CPU blocked presenting, and
whatever is left (the game, Mono, and this driver's own work).

**First lesson: verify the instrument before believing it.** The first version of these
counters reported `finish 0us x0` and 113ms of unattributed CPU, and the conclusion
drawn from it -- "the loading-screen frame rate is not graphics at all" -- was wrong.
The script that was supposed to route the driver's sixteen `sceGxmFinish` call sites
through the timed wrapper had hit an assertion partway and never written the file, so
the wrapper existed but nothing called it. The flush time was hiding in "other". A
counter that reads zero looks like a measurement and is not one.

With the wrapper actually wired up, the title screen (Celeste's mountain, 6 scenes,
24 draws per frame):

```
GXM: profile 5 frames in 1189ms (4.2 fps) -- per frame: 237870us total,
     finish 158383us x5, swap 45us, other 79441us; 24 draws, 6 scenes
```

Reproduced across four consecutive windows within 2%:

| | per frame |
|---|---|
| total | 238 ms (4.2 fps) |
| **CPU blocked in `sceGxmFinish`** | **158 ms, over 5 calls** |
| CPU blocked presenting | 0.05 ms |
| everything else (game + Mono + driver) | 78 ms |

**Two thirds of every frame was the CPU waiting for a GPU it had just told to stop.**
Each call averages 32 ms, which is about two vsync periods -- and that is the tell:
`sceGxmFinish` waits for the GPU to go *completely* idle, and that includes frames still
sitting in the display queue waiting to flip. `GXM_DISPLAY_MAX_PENDING` is 2. So the
driver was not waiting for its own drawing; it was waiting for the display.

The five calls were all one line, in `ResolveTarget`, whose own comment had already
identified both the problem and the fix a while before the measurement existed:

> A full sceGxmFinish is a heavy way to say this. [...] GXM's own mechanism is a scene
> dependency [...] Correctness first; that is the optimisation to make next.

### Trying to express the ordering to the GPU instead of the CPU, and failing

A render target must be written before a later pass samples it. GXM has a mechanism for
saying exactly that: the producer scene passes a sync object as its fragment sync with
`SCE_GXM_SCENE_FRAGMENT_SET_DEPENDENCY`, and the consumer passes it as its vertex sync
with `SCE_GXM_SCENE_VERTEX_WAIT_FOR_DEPENDENCY`. The consumer's vertex stage then waits
on the GPU, and the CPU never blocks.

Two details are not obvious:

* **One shared object, not one per target.** A scene may wait on only a single vertex
  sync object, and Celeste's backbuffer pass samples four render targets at once, so
  per-target objects could not express "wait for all of them". Waiting on the most
  recent producer covers every earlier one, because scenes are submitted in order.
* **GXM's dependency flags cannot express this at all.** Three hardware runs were spent
  establishing that, and each intermediate conclusion was wrong:

  | attempt | flags | slots | result |
  |---|---|---|---|
  | one shared object | `0x2` | vertex=offscreen, fragment=display | rejected on the composite pass |
  | two, ping-ponged so a scene never sets the slot it waits on | `0x3` | vertex=A, fragment=B | rejected on every off-screen scene |
  | one object in both slots | `0x3` | vertex=fragment=offscreen | still rejected |

  Every shape returns `SCE_GXM_ERROR_INVALID_POINTER` (`0x805B0004`). The reading
  consistent with all three is that **a scene's sync object must belong to a surface that
  scene itself renders into** -- which is also why the driver already creates one per
  render-target texture, and why a display scene must be given its display buffer's
  object. The flags order writes to *one* surface; they cannot order one surface against
  another, which is the only thing needed here.

  Worth noting how the wrong versions hid. A rejected `BeginScene` leaves no scene open,
  so the next draw opens one -- this time with nothing outstanding to wait on, so it
  succeeds. The frame still renders, unordered, and the only trace was a warn-once line.
  That is why the profile now counts rejected scenes per second: it read `24 rejected`
  at the title screen for two builds in a row before the count existed to show it.

So cross-target ordering rests on submission order instead, and the evidence for that is
better than the evidence for the flushes it replaces: a captured title-screen frame
composed **correctly** while three scenes a frame were being rejected and silently
retried with no wait whatsoever. `ux0:data/Celeste/safe-composite.txt` restores a CPU
wait before the composite pass if artefacts ever do appear.

What actually produced the improvement, then, was removing the five resolve flushes and
keeping a single CPU wait before the composite pass -- not the dependency flags, which
were being rejected in that build without anyone noticing:

| at the title screen | baseline | five flushes removed |
|---|---|---|
| frame | 238 ms (4.2 fps) | **158 ms (6.3 fps)** |
| `sceGxmFinish` | 158 ms x5 | 93 ms x1 |

### The second flush was a buffer update, not a resolve

The remaining single flush was 59% of the frame, and it was not where the render-target
work happens at all. `SetDataOptions.None` means "modify this buffer in place", which is
only safe once the GPU has stopped reading it, and the driver said that by draining the
GPU. Celeste's `MountainModel` rewrites its billboard vertices through that path every
frame, so the driver stalled on the whole pipeline once a frame in order to write a
buffer it could have written somewhere else.

It already had the somewhere else: the slot renaming it uses for `Discard`. The only
extra obligation is that `None` promises to leave the *rest* of the buffer alone, so a
fresh slot must start as a copy of the old one -- skippable when the write covers the
whole buffer, which is the common case.

### And then the CPU and the GPU were simply taking turns

With one flush left, the arithmetic gave the game away:

```
finish 80575us  +  other 75421us  =  156ms       frame: 156088us
```

The two add up to the whole frame. `swap` was 91us, so the display queue was never
backed up -- that 80 ms is the GPU genuinely working, and the CPU was standing still for
all of it before starting the next frame's work. Roughly 80 ms of GPU and 75 ms of CPU
were running strictly in series when they could have overlapped, which is the difference
between about 6 fps and about 12.

The composite pass is the only thing that forced it, and the reason it was thought to
need a CPU wait does not survive scrutiny. The original symptom -- "a freshly rendered
target reads as whatever was there before" -- dates from when off-screen scenes passed
**NULL** as their fragment sync object, and this driver's own note in `SetRenderTargets`
records what that does: the scene opens, the draws are accepted, `EndScene` returns, and
the store never completes at all. That is a store that never happened, not a read that
overtook one. Every off-screen scene now passes a real sync object and sets a dependency
on it. Fragment jobs on a single context are processed in submission order, so the
composite's sampling is already ordered after the stores it depends on.

So the wait is gone, and because that reasoning is an argument rather than a proof,
dropping a file at `ux0:data/Celeste/safe-composite.txt` puts it back without a rebuild.

### Worth revisiting now: the halved command rings

The GXM ring buffers were halved from Sony's sample sizes (14 -> 7 MiB) to win back the
last 7 MiB during the loading crisis, and the justification given at the time was that
"a short ring makes sceGxm stall, not corrupt". That was sound, but it was also cheap
*because the driver drained the GPU several times a frame*: the rings never had a chance
to fill. Now that the frame pipelines, a short ring is a throughput limit rather than a
theoretical one -- and the shared depth plane has since returned enough memory that the
same hardware run reports `free USER_RW 78848K` where it used to report `-2048K`. If
frame times ever look like they are bounded by nothing visible, restore
`GXM_VDM_RING_SIZE` / `GXM_VERTEX_RING_SIZE` / `GXM_FRAGMENT_RING_SIZE` and re-measure.

### Two GPU levers, with their arithmetic (the first one is taken below)

Both come from the same observation: **Celeste renders its interface at 1080p on a
960x544 screen.** `Celeste.HudTarget` and `Celeste.WipeTarget` are 1922x1082, and
`HiresRenderer.Buffer` is `HudTarget`, so every hires pass -- HUD, dialogue, menus,
journal -- goes through a 2.08 megapixel target that is then scaled down to a 0.52
megapixel panel. Per frame, at the title screen, the trace shows one such pass.

**1. Depth traffic that serves nothing.** Every scene force-loads and force-stores its
depth/stencil surface, and for a 1922x1082 target that is 10.1 MiB in and 10.1 MiB out
per scene, for a plane no pass reads and (since the shared-plane change) no pass writes.
Adding up the frame's scenes gives roughly 38 MiB of depth traffic per frame for a game
that uses no depth at all.

Disabling force-load and force-store while the shared scratch plane is bound would remove
all of it, and the memory could then shrink to a single page. **This is not a free
change**, which is why it is written down rather than done: the `0xAA`/`0x55` priming is
load-bearing and unexplained, and the leading theory for *why* is per-tile store elision.
Turning the depth store off is poking the same mechanism. It needs its own hardware run
with a frame capture, on its own, not bundled with anything else.

**2. Render the hires targets at panel resolution.** Allocate a 1922x1082 target at
961x541 (or 960x544) while continuing to report 1922x1082 to FNA. This is coherent, and
the reason is worth stating precisely: the game's projection matrix maps its own
coordinate space to clip space, which is resolution-independent, so the same geometry
rendered into a smaller viewport produces the same image at lower resolution. Sampling
still works because GXM samplers take normalised coordinates and FNA computes UVs from
the *managed* `Texture2D.Width`, which the driver never supplies.

What it would cost: 4x less fragment work on every hires pass, colour traffic from
8.3 MiB to 2.1 MiB, depth from 10.1 MiB to 2.6 MiB. What it would break: hires text and
UI become panel-resolution rather than downsampled from 1080p, which is a visible
sharpness loss on menus and dialogue. The driver would also need to scale viewport and
scissor rectangles into surface space, and any pixel-exact readback of such a target
would be wrong (Celeste does none).

That trade -- sharper menus versus roughly a quarter of the frame's fragment cost -- is a
judgement call about the port's feel, so it is **offered** rather than taken:
`ux0:data/Celeste/hires-half.txt` turns it on, and it is off by default.

Measured with it on, at the title screen:

| | hires at 1922x1082 | hires at 960x544 |
|---|---|---|
| frame | 66 ms (**15.2 fps**) | 48 ms (**20.6 fps**) |
| CPU blocked presenting | 35 ms | 22 ms |
| the CPU's own work | 31 ms | 26 ms |

A third off the frame, and the GPU is no longer the larger term -- the CPU's own 26 ms now
is, so further GPU cuts would have diminishing returns from here.

### And the CPU is the game, not the driver

With the GPU no longer dominant, "the CPU" needed splitting before anyone optimised it.
Every public entry point in this driver brackets itself with `GXM_LOCK`/`GXM_UNLOCK`, so
timing those (depth-counted, minus the blocking waits that happen inside `SwapBuffers`)
separates driver work from everything else. At the title screen, three consecutive
windows:

```
swap 34244us, driver 7820us, other 23627us   (15.2 fps)
swap 34788us, driver 4491us, other 25362us   (15.4 fps)
swap 34054us, driver 4208us, other 28826us   (14.9 fps)
```

| per frame | | share |
|---|---|---|
| GPU and display | ~34 ms | 52% |
| **this driver's own CPU** | **4-8 ms** | **~9%** |
| Celeste and Mono | 24-29 ms | ~39% |

**So there is almost nothing left in the driver.** Six scenes, 24 draws, full state
re-application per scene and the shader-cache lookups together cost under 8 ms; halving
that would buy under 4 ms of a 65 ms frame. The remaining CPU is the game's own logic
executing as Mono-JIT'd ARM, which the port can influence only indirectly.

Put together with the hires option, the ceiling has a shape now:

* Default: GPU-bound at ~34 ms, then the game at ~25 ms.
* With `hires-half.txt`: GPU ~22 ms and the game ~25 ms, so the *game* becomes the limit.
  25 ms per frame is a 40 fps ceiling on CPU alone even with a free GPU.

### Correction: gameplay does not need a person, and menus are fast

This document said more than once that measuring anything past the title screen needs a
button press. That was wrong, and the thing that disproves it was already in the tree:
`src/platformshims/scripted_input.c` replays `ux0:data/Celeste/autoinput.txt`, and
`scripts/autoinput/` holds scripts written against it. Gameplay is measurable unattended.

What the existing scripts could not do is run on hardware. They are emulator-timed -- taps
at t=5..27s -- and on a console `t=0` is the game's first input poll at about 23 s wall
while `DONE LOADING` is at 73 s, so the title screen does not exist until roughly t=50s.
Every press in them lands before there is a menu to receive it.
`scripts/autoinput/hw-prologue.txt` is the same idea with device timings.

Running it got past the title screen and into the menus, and the frame shapes there are
worth recording because they are nothing like the title screen:

| screen | fps | GPU wait | driver | game+Mono | draws / scenes |
|---|---|---|---|---|---|
| menu (post-title) | **51-58** | ~40 us | 1.6-2.4 ms | 15 ms | 5 / 1 |
| title screen (mountain) | 15.7 | 32 ms | 2-9 ms | 22 ms | 24 / 5 |
| level load / transition | 8.9-9.9 | 45 us - 18 ms | 8-49 ms | 34-94 ms | 4-8 / 1-2 |

Two things fall out. **Menus run at essentially vsync** with the GPU idle -- 40 microseconds
of waiting, not milliseconds -- so the port is not uniformly slow; the title screen is
specifically the 77,650-triangle mountain. And the loading/transition phases are **entirely
CPU** (`swap` in the microseconds while `other` is 84-94 ms), which is consistent with what
the priority work already showed about `LEVELS LOAD`.

### What the gameplay attempt actually found: level entry runs out of memory

Pushing the input script deeper did reach level construction, and it died there:

```
GXM: out of memory allocating a stencil buffer
  at Monocle.VirtualContent.CreateRenderTarget -> VirtualRenderTarget.Reload
  -> RenderTarget2D..ctor
```

with CDRAM at 0K free. This is the depth-buffer problem again, in the half the shared
scratch plane deliberately does not cover: `mountain-a` and `WaveDash-Buffer` are the two
targets that ask for **real** depth, so they still get private planes, and at 1922x1082
that is 10.6 MiB for one of them.

It also exposed a plain gap. `GXM_UNLOCKED_GenDepthStencilRenderbuffer` asked
`GXM_MEM_LPDDR_RW` and **gave up on refusal** -- the only allocator in the driver with no
fallback, while the texture path tries CDRAM then main RAM and render targets try phycont
then CDRAM. Phycont, a separate 26 MiB budget, was never even consulted. It now tries main
RAM, then phycont, then CDRAM, and says so when it lands anywhere but the first.

### `hires-half.txt` is required to enter a level -- but not for the reason I first gave

Both fixes went in at once, which is a confound, so it was worth one more run to separate
them. Same build, one marker flipped:

| | level entry |
|---|---|
| pool fallback + `hires-half.txt` | **renders; ~19.7 fps gameplay** |
| pool fallback alone | `out of memory allocating a stencil buffer`, run ended, zero level frames |

So the fallback is necessary but **not sufficient**, and the option is currently
load-bearing: turning it off means the game cannot enter a level on this hardware.

**The attribution I first gave for that was wrong**, and worth correcting because it sent
the next fix in the wrong direction. I said the blocker was `mountain-a`'s 10.6 MiB
depth+stencil plane. So the plane was shared away (see below) -- and level entry at full
resolution *still* failed, this time with a fresh driver error the earlier reading had
missed entirely:

```
GXM: could not create a 384x244 render target
```

That is `sceGxmCreateRenderTarget` failing: **GXM's own internal per-target memory**, not
any surface this driver allocates. The exception text I had read as evidence came from the
echoed tail of `errorLog.txt`, which Celeste appends to and which nothing deletes between
runs -- so it was partly a *previous* run's failure. Reading a persistent log as if it were
fresh is the same mistake as the harness scoring a stale `launcher.log`, made again in a
different place.

### One plane for everything, which the earlier optimisation made possible

The fix turned out to be better than sharing between those two. **They can share with the
depth-less targets' plane as well**, so the driver holds exactly one depth/stencil plane
for the whole game instead of two ~10 MiB ones.

That is only safe because of the force-load/store change made earlier. Depth-less scenes
now bind the shared plane with **both** force-load and force-store disabled, so the GPU
never reads or writes that memory -- their tiles start from the surface's background values
instead. The plane's contents are therefore irrelevant to every depth-less target, which
leaves real-depth scenes as its only user, and only one of those is ever bound at a time.
Before force-load/store was turned off, the primed pattern in that memory was load-bearing
and this sharing would have destroyed it. The optimisation and the memory fix turned out to
be the same idea applied twice.

Two details make it hold together:

* The real-depth surface descriptor is built **at bind time**, not at creation, because the
  shared plane can still grow -- a descriptor built earlier would point at freed memory.
* Two different depth renderbuffers bound in one frame *would* overwrite each other, so the
  driver warns once if that ever happens. Celeste's two are the Overworld mountain and a
  cutscene buffer and are never live together, but that is an assumption about the game, and
  assumptions about the game are what this file exists to record.

The pool fallback added alongside this now protects the shared plane itself, which is the
allocation that actually has to fit.

### The next lever, named but deliberately not pulled

GXM sizes each render target's internal structures from `scenesPerFrame`, and this driver
passes `GXM_SCENES_PER_FRAME = 8` -- the documented maximum -- for **every** target. The
reservation scales with size times scenes, so the two 1922x1082 targets dominate it, and
the trace says those big targets actually take **scene 1**, occasionally 2, never 8. A
size-dependent value (big targets 2-4, small ones 8) would cut the reservation exactly
where it is largest, and the driver already warns when a target exceeds the value it was
created with, so there is a detector.

**Not attempted here, on purpose.** The documented consequence of exceeding `scenesPerFrame`
is corrupted GPU state, which "hangs the entire console, not just the app, and needs a
physical power cycle to recover". Nobody is present to perform one, and the port currently
works with `hires-half.txt` on. Trading a working configuration for a change whose failure
mode is an unattended brick is the wrong bet regardless of how promising the memory
arithmetic looks -- and this port has a whole document about not being able to reach the
device.

**Tried, with someone in the room. It works, and it does not unlock full resolution.**

Two changes, in that order. First the failure mode: the overrun check warned and then opened
the scene anyway -- detecting the problem and then causing it. It now **refuses** the scene
and drops the pass, which is a one-frame glitch instead of a hung console, and that is what
makes lowering the value an experiment rather than a bet. Then the value itself: targets
larger than the panel get 3 (the traces show them opening scene 1, occasionally 2 -- they are
single-pass composites), everything smaller keeps 8, because the 320x180 gameplay buffers are
what actually ping-pongs.

Result at full resolution:

```
scene refusals: 0        render-target creation failures: 0
out of memory allocating a 512x512 texture
```

`could not create a ... render target` is gone, so sceGxm's internal pool is no longer the
constraint, and the guard never fired once -- 3 is genuinely enough. But level entry still
fails, on a **colour surface**, because that was always the real wall: two 1922x1082 surfaces
are 16.2 MiB of the 26 MiB pool and CDRAM is at 98304K, full. Scene counts have nothing to do
with it.

So the change is worth keeping for what it is -- GXM's per-target reservation cut by about
60% for the largest targets, and a failure mode that no longer bricks the console -- and
`hires-half.txt` stays load-bearing for level entry. The arithmetic above is not something a
driver change can argue with.

### The safe way at the same constraint

There is a second lever on GXM's per-target memory that carries none of that risk, and it
is the one taken. `SceGxmRenderTargetParams.driverMemBlock` exists precisely so the
application can supply those structures instead of sceGxm allocating them from its own
pool -- the field is documented as "the uncached LPDDR memblock for the render target GPU
data structures or SCE_UID_INVALID_UID to specify memory should be allocated in sceGxm",
and `sceGxmGetRenderTargetMemSize` says how much is needed.

So the driver now asks for the size, allocates a raw uncached memblock itself, and hands it
over. The pool that ran dry is not one this port can grow; the partition it allocates from
is. The block is raw and **unmapped** on purpose -- GXM maps it itself, so it must not go
through `GXM_MemAlloc`, which maps what it allocates -- and it is freed after
`sceGxmDestroyRenderTarget`, which is what stops using it.

The failure mode is the point: if the memblock cannot be had, the code falls back to
`SCE_UID_INVALID_UID`, which is exactly the previous behaviour. A refusal cannot make
anything worse, and nothing here can corrupt GPU state. That is the difference between this
and lowering `scenesPerFrame`, and the reason one was attempted unattended and the other
was not.

### Three walls, and the third one is arithmetic

That fix worked -- `could not create a 384x244 render target` is gone -- and full-resolution
level entry failed again, one allocation further on:

```
GXM: out of memory allocating a 512x512 texture
  at Texture2D..ctor -> RenderTarget2D..ctor
```

with `CDRAM 98304K`, i.e. exhausted. This is the colour surface of one of the 512x512
targets, and it is the **third** distinct reason I have given for this wall. The first two
were wrong, and each was wrong in a way the next measurement exposed:

| attempt | attributed to | outcome |
|---|---|---|
| 1 | `mountain-a`'s private 10.6 MiB depth plane | shared it away -- still failed |
| 2 | sceGxm's internal per-target pool | supplied the memory ourselves -- still failed |
| 3 | **raw colour-surface capacity** | the arithmetic closes |

And the arithmetic does close, which is why this one is different from a guess:

```
hud-target + wipe-target, 1922x1082 -> tiled 1952x1088, 4 bytes:  16.2 MiB
the pool render targets come from (phycont):                      26.0 MiB
the same two at panel size:                                        4.0 MiB
```

Two surfaces the panel cannot display take **two thirds of the pool**, before the gameplay
buffers, the mirrors, the light buffer or the 512x512 targets ask for anything. There is no
allocator cleverness that fixes that; the device does not have the memory to render a 1080p
interface it then throws away.

**So `hires-half.txt` is not a workaround for a bug, it is the correct configuration**, and
the two fixes above are still worth having on their own terms -- one depth plane instead of
two is ~10 MiB back, and sceGxm's internal pool is no longer a ceiling this driver cannot
see past. They were the right changes; they just were not the binding constraint.

The honest summary of the three attempts is that the port was short of three separate
things, and the first two hid the third.

## The swizzle was calling a function per pixel -- and fixing it changed nothing measurable

A 10x optimisation that moved neither number it was aimed at. Recorded in full because the
reasoning was sound, the fix is correct, and the conclusion was still wrong.

The port's own accounting had been pointing at it for a while without anyone reading it that
way: gameplay windows with `driver=80ms`, and level construction windows with
`driver=753ms`, `driver=1298ms`, one at `driver=4897ms` -- **all with `finish 0us x0`**. Not
waiting on the GPU. Pure CPU inside the driver.

`GXM_SwizzleRect` was calling `GXM_SwizzleOffset` once per **element**, and that call does an
integer division plus a five-step Morton bit interleave, followed by a `memcpy` of four
bytes. Celeste pushes roughly 93 MB of pixel data -- about 23 megapixels -- through it.

The layout factorises, which is what makes it avoidable. With
`tile = NextPow2(min(elemW, elemH))`, always a power of two:

```
offset = (tileIndex * tile*tile + ((Part1By1(exLocal) << 1) | Part1By1(eyLocal)))
```

For a fixed row `Part1By1(eyLocal)` is constant, and the x term depends only on `exLocal`,
which ranges over `[0, tile)`. So: tabulate the x term once per call, walk each row in runs
that stay inside one tile, and the per-element work becomes a table lookup, an add and a
store -- no division, no interleave, no call, no memcpy.

Host benchmark, 1024x1024 RGBA:

```
  per-element offset call :    3.2 ms/texture
  table-driven fast path  :    0.3 ms/texture
  speedup                 :  10.25x
```

**How it is verified.** `GXM_SwizzleOffset` remains the definition of the layout, and
`src/fna3d_gxm/tests/swizzletest.c` now checks that `GXM_SwizzleRect` puts every element
exactly where that function says -- full rects, sub-rects, NPOT sizes, offset rects, and
element sizes that take the generic fallback as well as the 4-byte fast path. Eight new
placement checks, 27 in total, zero failures. The test compares against the definition
rather than against a second copy of the same reasoning, which is the same principle the RLE
decoder's test follows.

### And then it did not help

| | before | after |
|---|---|---|
| `GFX LOAD` | 12483-12594 ms | **12443 ms** |
| largest driver windows | 4897, 1298, 753 ms | **1769, 206, 127 ms** |
| gameplay dips | ~8 fps, `driver=80ms` | same order |

`GFX LOAD` is unchanged, which is consistent with what the container-archive work already
established -- texture loading is read-and-decode, not upload (`read+decode 17898ms` against
`GPU upload 3571ms` at 600 textures). The driver windows are lower but the same order, which
for a 10x reduction in the thing being blamed means the thing being blamed was not the cost.

**So swizzling is not where the driver's CPU time goes**, and the inference that it was --
drawn from "texture creation is expensive and swizzling is the obvious per-pixel work in it"
-- was wrong in the same shape as the three attributions above it. What is left in texture
creation: the suballocator's slab search, `sceGxmTextureInit`, fresh memblock allocation when
a slab fills, and whatever zeroing happens around them. Separating those needs timers inside
the creation path, which is the honest next step rather than another guess.

**The change stays.** It is verified against the offset function by eight new placement
checks, it is strictly less work per element, and it removes a division and a function call
from a loop that runs 23 million times a load.

### Then the instrumentation said why it had not helped

Rather than guess a fourth time, the driver got counters for the phases of texture work --
creation, the zero-fill every sampled texture gets, and the swizzle. First run:

```
GXM: texwork -- create 476ms (899 textures), of which zero-fill 173ms (97816 KiB);
                swizzle 2541ms
```

The swizzle was **still 2.5 seconds**, and the zero-fill -- the other suspect, 95 MB of
memset into CDRAM -- was only 173 ms. So the swizzle was the cost all along; the 10x fast
path simply was not running on the textures that carry the pixels.

`GXM_SWZ_TABLE_MAX` was 2048, and the tile side is `NextPow2(min(elemW, elemH))`. Celeste's
atlases are 4096x4096, so their tile side is 4096, so **every atlas fell through to the
generic per-element loop** while only the small textures took the fast route. A cap that
excludes the big cases is not a fast path, and the microbenchmark could not see it because it
was benchmarking 1024x1024.

The table is now 4096 entries and static rather than a stack array, which also removes the
per-call setup: `Part1By1(i) << 1` does not depend on the tile side at all -- only how much
of the table is read does -- so one table filled once serves every texture.

### And it still did not help, because the driver swizzles blocks, not texels

Raising the cap changed nothing: swizzle went from 2541 ms to 2938 ms, i.e. nowhere. The
counters kept pointing at the swizzle, so the fast path had to still be missing it, and the
reason was in the call site:

```c
GXM_SwizzleRect(dst, src, levelBw, levelBh, x / 4, y / 4, rectBw, rectBh, rectBw, bpb);
```

Block width, block height, and **bytes per block**. This driver swizzles compressed blocks,
so an atlas arrives with `elemBytes` of 8 or 16 -- never 4. The fast path required
`elemBytes == 4`, so it ran on almost none of the pixel data, and that is also why the tile
cap made no difference: both conditions excluded the same textures.

Generalising the store to 4, 8 and 16 byte elements is what finally moved it:

| | swizzle | `GFX LOAD` |
|---|---|---|
| per-element offset call | 2541 ms | 12483-12659 ms |
| + table, cap 2048, 4 B only | 2938 ms | 12659 ms |
| + cap 4096 | 2938 ms | 12659 ms |
| **+ 4/8/16 byte elements** | **949 ms** | **11423 ms** |

Three times less swizzle CPU and about 1.2 s off the load -- the rest of the saving overlaps
with the read-and-decode that dominates the phase, which is consistent with the container
archive's own measurements.

**The lesson is not about swizzling.** Four conclusions in a row were wrong, each for a
different reason, and each one *looked* like sound mechanism reasoning:

1. the frame loop was the place to look (it was texture work);
2. a 1024x1024 benchmark proved the fast path worked (it dodged the tile cap);
3. the tile cap was therefore the blocker (the element size was, too);
4. and before all of that, the zero-fill of 95 MB into CDRAM was the obvious suspect -- it is
   172 ms.

### Finishing it: the other tile axis, found the same way

With the wide axis covered the counters were split by path, and said:

```
swizzle 1028ms (fast 62837 KiB, generic 10843 KiB)
```

15% of the bytes still going through the per-element offset call -- and at roughly ten times
the cost per byte, that minority was most of the remaining second. Those are the textures
tiled along **y**, which the fast path had excluded with `elemW >= elemH`.

That half is the simpler one: when the tile runs along y, a whole row shares one tileIndex
and one y term, so the base is constant for the row and x is not tiled at all -- no run
splitting, just a lookup and a store. Adding it emptied the generic path completely:

```
swizzle 718ms (fast 73681 KiB, generic 0 KiB)
```

| | swizzle | `GFX LOAD` |
|---|---|---|
| per-element offset call | 2541 ms | 12.5-12.7 s |
| fast path, 4-byte only | 2938 ms | 12.7 s |
| + tile cap 4096 | 2938 ms | 12.7 s |
| + 4/8/16-byte elements | ~1000 ms | 11.4 s |
| **+ both tile axes** | **718 ms** | **11.4 s** |

3.5x less swizzle CPU, about 1.2 s off `GFX LOAD`, and `DONE LOADING` down from ~73 s to
71.1 s. Thirty placement checks against `GXM_SwizzleOffset` cover both axes, all three
element sizes, sub-rects and NPOT dimensions.

**What is left is bandwidth, not overhead.** 718 ms for 72 MB is about 100 MB/s of writes,
and Morton order has deliberately poor locality -- consecutive source elements land far apart
in the destination. Going further means restructuring to write tile-sized blocks at a time,
which is a real change with an uncertain payoff, and it should be preceded by the same kind of
measurement rather than the assumption that it will help.

**The general rule this port keeps relearning:** instrument the thing you are about to
optimise *before* optimising it. Four conclusions here were wrong -- the frame loop, the
benchmark size, the tile cap, the zero-fill -- and every one of them was a plausible mechanism
measured in the wrong place, which is indistinguishable from an explanation until a counter
says otherwise.


### MILESTONE: a level renders, and gameplay is CPU-bound

With the fallback in place and `hires-half.txt` on, level entry succeeded and Celeste
rendered actual gameplay -- `tex=320x180 (rt)` composited, 13 scenes and ~30 draws a frame,
which is the gameplay buffer chain rather than a menu. Six consecutive steady-state windows:

```
fps=18.8  swap=14858us  driver=7918us  other=30196us   29 draws, 13 scenes
fps=19.6  swap=17902us  driver=6085us  other=26895us   29 draws, 13 scenes
fps=19.9  swap=18234us  driver=6110us  other=25708us   29 draws, 13 scenes
fps=19.8  swap=15453us  driver=7277us  other=27601us   29 draws, 13 scenes
fps=19.7  swap=13824us  driver=6529us  other=30248us   31 draws, 13 scenes
fps=19.6  swap=18473us  driver=5136us  other=27270us   29 draws, 13 scenes
```

**~19.7 fps, and the game itself is the largest term.** Per frame: 27-30 ms of Celeste and
Mono, 14-18 ms of GPU, 5-8 ms of this driver. So the whole picture across the port now:

| | fps | GPU | driver | game+Mono | scenes |
|---|---|---|---|---|---|
| menus | 51-58 | ~0 | 1.5-2.4 ms | 15 ms | 1 |
| **gameplay** | **19.7** | 14-18 ms | 5-8 ms | **27-30 ms** | 13 |
| title screen (mountain) | 15.7 | 32-35 ms | 4-8 ms | 22 ms | 5 |
| loading | 27-50 | ~15 ms | 2-3 ms | 5-19 ms | 2 |

Two things this settles. Gameplay is **not** GPU-bound -- it is bound by the game's own
managed code at roughly 28 ms a frame, which is a 35 fps ceiling on CPU alone. And the
driver's share is larger here (5-8 ms of 50) than at the title screen (4-8 of 65), because
13 scenes a frame means 13 full state re-applications; that is the one place left where
driver work is worth attacking.

**It also is not uniformly 19.7.** Longer observation shows the frame rate dipping to
**7.6-8.0 fps in windows where `driver` jumps to 80-86 ms**, interleaved with the steady
~19.7 ones. That is not the game's code and it is not the GPU (`swap` and `other` barely
move across the dip) -- it is this driver creating resources mid-play, which is what
Celeste does as it streams sprites and rooms. So the honest characterisation of gameplay is
**~19.7 fps with periodic drops to ~8**, and the drops are a driver-side allocation cost,
not a rendering one. That is a more promising target than the per-scene state work below,
because it is a spike rather than a constant.

Larger one-off spikes (`driver=63ms`, and one window at `driver=1298ms`) appear during level
construction itself, where the driver is creating the whole gameplay buffer chain. Those are
setup, not a stall.

**A caveat on the driver's share.** The 5-8 ms figure is measured; the attribution of it to
13 per-scene state re-applications is an inference and has not been verified. Fifteen-odd
`sceGxmSet*` calls thirteen times over is a few hundred microseconds at most, so most of
that 5-8 ms is somewhere else -- per-draw sampler and uniform work, the shader-cache
lookups, or the clear quads. Finding out needs another instrumentation pass inside the
driver, and it should happen before anyone optimises on the assumption.
 Reaching
actual play needs the menu sequence from title to level pinned down (title -> file select ->
slot -> confirm), which is iterative work against the state probe, since that is what
reports position, speed and the death counter and therefore what distinguishes "the button
never arrived" from "it arrived and nothing moved".

The title screen is also the worst case measured so far and is not representative of play:
it renders a 77,650 triangle 3D mountain every frame, where gameplay draws 2D into 320x180
buffers. **What gameplay costs is the next real unknown, and it needs a button press** --
which is where this stops being something the port can answer by itself.

## SOLVED: why a stalled run never recovered

The port's last unexplained failure was a stall at roughly one run in three: the log keeps
growing, the mixer keeps mixing, `GAME_LOADER` reports `compiling a method (JIT)` forever,
and the texture count and both heaps stop moving. It survived every explanation tried at
it. The answer was sitting in the logs the whole time, in the recovery path built for it.

The code-write bracket can be **leaked**: Mono propagates managed exceptions with
`longjmp`, which does not run the GCC cleanup handlers on the C frames it jumps over, so an
exception thrown inside a code emitter never releases the lock. That was known, and there
was a detector for it -- after five seconds of waiting, declare the lock abandoned and
force it open. Three stalled runs show the detector firing:

```
monovita: code-write mutex looks ABANDONED after 5s (owner thread 0x4004037F).
          ... Forcing a release so the process can continue
code-write bracket: depth=0 waiters=1 owner=0x00000000      <- and then this line
code-write bracket: depth=0 waiters=1 owner=0x00000000         repeats forever
```

**A waiter still waiting, after the release it just performed.** The recovery had never
worked, for two reasons, and the second one is fatal to the whole approach:

1. It unlocked `g_write_nesting` times while zeroing that same bookkeeping, so the
   recorded state and the kernel's state diverged -- which is why every later diagnostic
   reads `depth=0 owner=0` while the lock is still held.
2. **A Vita mutex can only be unlocked by the thread that owns it.** The thread doing the
   forcing is, by definition, not the owner. `sceKernelUnlockMutex` from a non-owner
   cannot release anything, so the call was always a no-op that reported success.

So the lock stayed held by a thread that no longer existed, every subsequent writer queued
behind it, and the detector -- which fires once per waiting thread -- never spoke again.

### The fix: ownership in an atomic word, not a kernel mutex

Acquiring is a compare-exchange, releasing is a store, and a forced takeover is *also* just
a store -- which any thread can perform. Nothing is lost by dropping the mutex, because the
waiter never blocked on it: it already had to poll a safepoint instead (a thread blocked in
`sceKernelLockMutex` is GC-unsafe and cannot be suspended, which is its own documented
deadlock). The mutex was only ever providing the try-lock, and a CAS does that better.

Two details worth keeping:

* The lock stays **recursive by owner**, so a flush nested inside a caller's own bracket
  still takes the fast path.
* Releasing is guarded on actually being the holder, so an unbalanced `end_write` cannot
  hand away a lock another thread is holding -- the same class of bug as the one being
  fixed.

### What this does and does not fix

### And then the leak itself, at source

The recovery above is a backstop. The leak has a fix too, and it turned out to be one call
rather than the "larger change" it looked like.

`mono_restore_context` is the single funnel for Mono's non-local jump to an exception
handler: it calls the architecture's restore-context trampoline and is followed by
`g_assert_not_reached ()`, because it never returns. Everything below it on the stack --
including the GCC cleanup attributes that release the code-write bracket -- is discarded
there. So that is precisely where the release belongs, and the port now calls
`vita_codeman_release_if_unwinding ()` from it.

Three things make it safe:

* It releases only when **this** thread is the holder and has a bracket open, so it is a
  no-op on every ordinary unwind.
* A **partial** unwind -- to a handler that is itself inside a bracket -- would leave the
  outer frame emitting without the lock. That cannot arise: the brackets wrap individual
  emitter calls, which contain no managed code, so a managed exception cannot originate
  inside one. An exception while compiling unwinds well outside the whole compilation.
* The **domain** bookkeeping is deliberately untouched. The VM domain stays open and owned
  by this thread, which is true; the next writer on another thread closes and reopens it
  through the normal path. Zeroing `g_domain_open` here -- as the old force-release did --
  would make that path reopen an already-open domain.

The five-second takeover stays as a backstop for anything this does not cover, and it now
doubles as a signal: if it ever fires again, there is a leak path that does not go through
`mono_restore_context`.

**It fired, and that is what it means.** A later run logged `ABANDONED after 5s` with **no**
`unwinding past it` line -- so the bracket was leaked by a path that does not pass through
`mono_restore_context`. The takeover recovered it and the run completed (94.4 s instead of
71 s, which is the five-second wait plus the contention around it), so the backstop earned
its keep, but the root-cause fix is incomplete.

Candidates for the other path, none yet tested: a thread suspended or killed while holding
the bracket and never resumed; an unwind that reaches its handler without going through
`mono_restore_context` (the interpreter has its own, and there are direct
`mono_arch_restore_context` users); or a bracket entered on a thread that then blocks
indefinitely rather than unwinding at all. Since the failure is now survivable and rare,
finding it means logging the holder's identity and last mark at takeover time and waiting for
another occurrence, rather than reasoning about which path it must be -- this file has a poor
record with that kind of reasoning.

The same run also logged **23** `took Nms to reach a poll point` lines, 1-26 ms each. Every
one of those was a fatal abort before the suspend-state fix.

Measured after it, four runs: **all four completed loading, and no takeover fired.** Worth
stating what that does and does not show. It shows the failure did not recur. It does *not*
show the new hook catching a leak, because the hook's one-shot log did not appear either --
so either no exception unwound past a bracket in those four runs, or the leak is rarer than
the one-in-three stall rate suggested and some of those stalls had another cause. The
takeover backstop is still there precisely because that question is open, and if it ever
speaks again it will be pointing at a leak path that bypasses `mono_restore_context`.
 It does, however, now *notice* one. A thread holding the lock with `nesting == 0`
is holding it with no bracket recorded, which is precisely the leak signature and cannot
be confused with an honest recursive acquire (that has `nesting > 0`) or with a fresh one
(that has a different owner). So the leaking thread's next emission reclaims the lock,
restarts the bookkeeping, and says so once -- where previously a leak was invisible unless
some *other* thread happened to queue behind it. What it fixes is the **recovery**: five seconds after a leak, the lock is genuinely
taken over and the process continues, instead of reporting a recovery it could not perform
and wedging permanently. A hang becomes a five-second hiccup and a loud log line.

### Caught in the act, and it recovered

A harness run hit the leak with the new lock in place, and the stage sequence is the whole
argument in six lines:

```
 - GFX LOAD: 12553ms
 - MTN LOAD: 5180ms
code-write lock looks ABANDONED after 5s ... Taking it over    <- the leak
 - AUDIO LOAD: 32958ms                                         <- and it CONTINUED
 - GFX DATA LOAD: 2316ms
 - MTN DATA LOAD: 2581ms
 - DIA/FONT LOAD: 5499ms                                       <- all six stages
DONE LOADING (in 94394ms)                                      <- and it finished
```

That is the same leak, at the same place, that used to print `depth=0 waiters=1` forever
and never reach a third stage. `AUDIO LOAD` cost 33 s against its usual 11 s -- the five
second detection wait plus the contention around it -- so the recovery is not free. But the
run finished loading -- `DONE LOADING (in 94394ms)` against a usual 73 s -- which it
previously could not do at all. A permanent hang became a 21 second delay and a log line
naming the thread responsible.

The takeover remains a deliberate correctness risk -- if the owner really is mid-write
rather than gone, a second writer gets in -- and it is logged every time for that reason.

And the distribution, which is how this project has learned to judge intermittent things:

| `scripts/vita-loadtest.sh` | completed loading |
|---|---|
| before the suspend-state fix | 1 of 3 |
| after the suspend-state fix | 3 of 3 |
| after the atomic write lock | **4 of 4**, one of them by recovering mid-run |

Two distinct failures were doing the killing, and they are now both survivable: a
deterministic abort on a suspend state its own comment called legitimate, and a leaked
code-write lock whose recovery could not work.

### Why the five-second threshold stays, even though recovery costs 21 s

The obvious follow-up is to detect abandonment sooner: real contention is microseconds, so
five seconds is already a thousandfold margin and dropping it to half a second would make
the hiccup almost invisible. Two better-looking ideas were considered and both rejected:

* **Detect it precisely instead of by timeout.** A holder with `nesting == 0` has no
  bracket open, which is exactly the leak -- but it is also briefly true in the window
  between the compare-exchange that takes the lock and the bracket that records itself,
  and again between the last `end_write` and the release. Making that race-free needs
  owner and depth in a single atomic word. Sampling it "continuously for 50 ms" would
  work in practice, but it trades a precise property for a heuristic in concurrency code
  that is finally behaving.
* **Just lower the timeout.** The cost of a *false* takeover is two threads emitting into
  JIT memory at once -- corruption, of the kind that surfaces somewhere unrelated hours
  later. The cost of a slow recovery is 21 seconds, once, on a load that already takes 73,
  and it is now survivable rather than fatal.

Those are not symmetric, so the conservative margin wins. The threshold is a correctness
budget, not a latency one, and it should only come down alongside a leak fix that makes
takeovers rare rather than routine.

## The fast RLE decoder: safe, and beside the point

`FastRle` was written because every string in every map goes through
`RunLengthEncoding.Decode`, and the game's version builds each one through a
`StringBuilder` with no capacity. It was left behind a marker for an honest reason: two
hardware runs with the detour enabled had stalled at two load stages, and that could not
be told apart from the port's known intermittent stall.

Both halves of that are now answerable, because the suspend-state crash is fixed and there
is a harness. With `ux0:data/Celeste/fast-rle.txt` present, two of three runs completed
loading and the third stalled after two stages -- the same two-stage stall that prompted
the original suspicion.

That sounds damning until you check the control: **the stall also happens with the decoder
off.** `work/stalled-2stage-nowait.log` is a stall at exactly two stages whose own log line
reads `fast RLE decoder disabled`. The stall is therefore not attributable to the detour;
it is the port's long-standing intermittent stall, which is still unexplained and is
independent of this option.

| | baseline (5 runs) | fast RLE |
|---|---|---|
| `LEVELS LOAD` | 27003-27992 ms (mean 27628) | 27210, 26602 ms |
| `DONE LOADING` | 73402-74284 ms (mean 73862) | 73059, 72545 ms |

So the detour is not the cause of those stalls, on the strength of a control rather than an
absence. And it is worth about **1 second of 73**, roughly 1.4%. Both completed runs land at
or below the baseline's fastest, so the gain looks real rather than noise, but it is nowhere
near what "every string in every map" suggested.

One process note worth recording: `dump-on-map-stall.txt` was found still armed on the
device from an earlier session. It faults deliberately when map progress freezes, so
leaving it on can turn a stall into a crash and confuse exactly the measurements above. It
did not fire here -- these stalls happen before map loading starts, so its trigger was
never armed -- but a debugging trap left switched on is a confound waiting to happen, and
it has been cleared along with the other run-specific markers.

**The useful part of this result is the negative one:** the 27.7 second `LEVELS LOAD` phase
is not dominated by RLE decoding, so optimising that path further is wasted effort. What is
left in it is `BinaryPacker` building object graphs, the `MapData`/`LevelData` objects
themselves, and JIT compilation of all of that code on first use -- the watchdog samples
during that phase are almost entirely `compiling a method (JIT)`. That last part is a real
hypothesis rather than a measurement: the port's `jit=` counter is only sampled a couple of
times per run, which is too coarse to attribute the phase. Sampling it per stage would
settle it cheaply, and is the right next step if load time is worth attacking.

One part of this is not a trade at all. 1922 is not a multiple of the 32-pixel tile, which
forces a padded pitch and makes the surface a linear *strided* texture, and GXM rejects
min/mip filters on those -- so the HUD has always been **point-sampled** when composited
down to the panel. At 960x544 the target is tile-aligned and composites 1:1, so that
aliasing is gone. The interface is rendered at lower resolution and displayed without
resampling, instead of rendered at 1080p and aliased on the way down.

## DONE: the depth traffic was the GPU bottleneck

Lever 1 above turned out to be worth far more than expected, and it is the single largest
performance change in the port so far.

Every scene force-loaded and force-stored its depth/stencil surface. For the shared
scratch plane that is 10.1 MiB in and 10.1 MiB out per 1922x1082 scene -- roughly 40 MiB
a frame across the frame's scenes -- moving depth values that **no pass reads and no pass
writes**. Disabling both modes while the scratch plane is bound removed all of it.

Measured on hardware, loading screen, same build otherwise:

| | before | after |
|---|---|---|
| frame | 81-140 ms (7-12 fps) | **20-35 ms (29-50 fps)** |
| CPU blocked presenting | 59-90 ms | 14-16 ms (vsync pacing) |
| CPU's own work | 10-60 ms | 5-19 ms |

The `swap` column is the tell. Before, the CPU sat 60-90 ms a frame at the display queue
because the GPU could not keep up; afterwards it sits ~15 ms, which is simply waiting for
vsync at the panel's refresh rate. The GPU stopped being the bottleneck.

And at the title screen, which is the heaviest thing the port has drawn -- a 77,650
triangle mountain across two 960x540 passes, a 1922x1082 hires pass, and a six-draw
composite:

| at the title screen | baseline | now |
|---|---|---|
| frame | 238 ms (**4.2 fps**) | 66 ms (**15.2 fps**) |
| CPU blocked in `sceGxmFinish` | 158 ms x5 | 0 |
| CPU blocked presenting | 0.05 ms | 35 ms |
| the CPU's own work | 78 ms | 31 ms |
| rejected scenes | -- | 0 |

3.6x, and the shape of what is left has changed completely: no CPU flushes at all, and
the remaining time splits about evenly between waiting for the GPU (35 ms) and the CPU's
own work (31 ms). Those two still sum to the frame rather than overlapping, so there is
more to win from pipelining -- the display queue allows two frames outstanding, and at
35 ms of GPU work per frame that should not serialise the way it still does.

**Why this did not disturb the unexplained priming dependency.** With force-load
disabled, a tile begins the scene holding the surface's *background* values rather than
whatever is in memory -- so the background values are set to the same bit patterns the
memory was primed with: `0xAAAAAAAA` reinterpreted as a float (-3.0316488e-13) for depth,
`0x55` for stencil. Every tile therefore starts each scene with precisely the values that
were verified to work, and only the round trip to memory is gone. That is why this was
worth trying despite sitting right on top of a known-load-bearing, still-unexplained
behaviour.

The plane itself is still allocated at its full 10.1 MiB even though nothing now touches
it, and could shrink to a single page. That is left alone deliberately: memory is no
longer the binding constraint (`free USER_RW 78848K`), and a plane that is too small
would corrupt memory rather than fail loudly if any future edit re-enabled the store.

### Measured, not guessed: the stall did not get worse, but a crash did surface

Two of the three runs immediately after the depth change stalled, which looked like a
regression -- the depth change took the main thread from 7-12 fps to 30-50 fps, so it
competes with the loader about four times as often. Running the harness instead of
trusting three anecdotes gave a different answer:

```
$ scripts/vita-loadtest.sh 192.168.87.86 3
  run 1: crashed  stages=6/6
  run 2: loaded   stages=6/6
  run 3: crashed  stages=6/6
  reached all six stages: 3 of 3
```

**All three runs reached all six load stages** -- better than the 6-of-7 previously
recorded, and nothing like "stalls after two stages". The two runs I had watched stall
were not representative, and the conclusion drawn from them was wrong.

What the harness did find is a different and much more tractable failure: both crashes
were **byte-identical**.

```
suspend-state failure on thread 0x81b06c08 ('<unnamed>'), state
    ASYNC_SUSPEND_REQUESTED, doing: nothing the port marks
FATAL Cannot read suspend state when target 0x81b06c08 is in the
    ASYNC_SUSPEND_REQUESTED state
```

Same thread pointer, same state, same message, in both runs, after all six stages. That
is deterministic, not a race that happens to be lost sometimes.

It is also the *same weakness* as the one already fixed in `suspend_sync_nolock`, at a
call site that was never patched. The port is cooperative-only, so a suspend can only be
*requested*: the target moves to `ASYNC_SUSPEND_REQUESTED` and stays there until its next
safepoint. `mono_thread_info_get_suspend_state` assumes the target has already stopped,
and calls `g_error` when it has not. The existing comment at that site even says the state
is "a legitimate intermediate state which the thread leaves at its next poll point" --
and then aborts on it anyway.

So it now waits for the poll point, bounded at 2 seconds, exactly as
`suspend_sync_nolock` does, and logs how long it waited. Only a thread that never polls
at all still fails, and it fails with the existing diagnostic rather than silently.

And the waits it logs settle the question of whether waiting was the right call:

```
monovita: thread 0x... took 25ms to reach a poll point after its suspend was requested
monovita: thread 0x... took 10ms to reach a poll point ...
monovita: thread 0x... took  1ms ...
monovita: thread 0x... took  3ms ...
monovita: thread 0x... took 11ms ...
```

One to twenty-five milliseconds, repeatedly, nowhere near the two-second bound. The
process was being aborted rather than waiting a few milliseconds for a thread that was
about to poll anyway.

And the distribution moved:

| `scripts/vita-loadtest.sh 192.168.87.86 3` | before the fix | after |
|---|---|---|
| reached all six load stages | 3 of 3 | 3 of 3 |
| completed loading (`DONE LOADING`) | **1 of 3** | **3 of 3** |

The two runs that used to die at the same point now finish. Judged the way this project
learned to judge intermittent failures -- by the distribution over repeated runs, not by
the run that happened to be watched.

### Open: an intermittent freeze after loading, audio still playing

Once loading completes, the run either settles at the title screen (15.2 fps, 24 draws,
5 scenes) or presents **one 411 ms frame and then no frames at all** while the mixer
carries on. That second outcome is exactly the symptom originally reported from the
device -- "it appears to just be stuck on one frame" with the audio continuing -- so it is
the same bug, not a new one, and it is not the crash that was just fixed: nothing fatal is
logged and the process stays alive.

The same shape appears during `LEVELS LOAD`, which presents zero frames for the whole
phase. Zero rather than slow means the main thread is blocked, not starved.

#### It is not the garbage collector, and it is not a mystery

Stop-the-world was the obvious suspect, so `ux0:data/Celeste/gc-log.txt` was added to
make SGen report every collection. It answered in one run, and the answer was no:

```
GC_MAJOR: (LOS overflow) time 199.56ms, stw 199.92ms  los size: 65540K
GC_MAJOR: (user request) time 246.02ms, stw 246.92ms  los size: 66564K
```

Two major collections in a whole run, about 450 ms of stop-the-world between them, and
**zero minor collections**. One of the two is Celeste's own `GC.Collect`. That accounts
neatly for the single 411 ms frame after loading, and not at all for 27 seconds. (It also
shows the Large Object Space carrying 65 MB, which is where all that map data lives.)

The real cause is thread priority, and the frame counts split exactly along the line a
strict-priority scheduler predicts. Celeste starts its loader as

```csharp
RunThread.Start (LoadThread, "GAME_LOADER", highPriority: true);   // GameLoader.cs
thread.Priority = ThreadPriority.Highest;                          // RunThread.cs
```

Mono maps `Thread.Priority` onto the OS scheduler through `pthread_setschedparam`, and the
Vita's scheduler is strict-priority: a runnable higher-priority thread gets the core. So:

| phase | what the loader is doing | frames presented |
|---|---|---|
| GFX / MTN / AUDIO / DIA-FONT LOAD | reading the memory card, blocking often | 28-50 fps |
| LEVELS LOAD (27 s) | pure CPU -- `BinaryPacker`, `MapData` for every area | **zero** |

The main thread runs only while the loader is blocked on I/O. In the one phase where the
loader never blocks, the main thread never runs. The mixer keeps playing throughout
because it is a native thread the port pins above both -- which is exactly the reported
symptom: a frozen picture with the music still going.

So on this platform Mono now declines managed priority changes outright rather than
mapping them. Every managed thread stays at the default, where the scheduler round-robins
and no thread can lock another out; the port's own native threads still set their
priorities explicitly, so only what the *game* asks for through `Thread.Priority` is
affected. Ignoring rather than clamping is deliberate: Mono's mapping from five managed
levels onto a platform range is not something this port has measured, and priority tuning
here has already cost a run -- the mixer at 0x40 starved loading so badly it went seven
minutes without a first stage.

**And the trade turned out to be free.** Measured on hardware, same content, before and
after:

| | loader at Highest | priority changes ignored |
|---|---|---|
| frames presented during `LEVELS LOAD` | **0** | ~30 fps throughout |
| `LEVELS LOAD` duration | 27692 ms | 27992 ms |
| `DONE LOADING` | 74161 ms | 74037 ms |

Loading is not measurably slower -- 300 ms on a 28 second phase, which is inside the
run-to-run spread -- and the loading screen animates the whole way through instead of
freezing for half a minute. The priority boost was buying nothing and costing every frame
in the phase that needed it most.

"nothing the port marks" is worth keeping in view: the stuck thread was not in the JIT and
not in the content hook. Since the driver stopped draining the GPU every frame, the most
likely unmarked blocking place is inside GXM -- the display queue wait, which is now where
the render thread spends 15 ms of every frame. If this recurs, marking the driver's
blocking waits GC-safe is the next thing to try, and `vita_thread_gc_safe_lock_mutex`
documents why that has to be done by safepoint polling rather than
`MONO_ENTER_GC_SAFE`.

## 7. Things investigated and rejected

- **`--with-orbis`** (Mono 6.12 does have PS4 hooks). It is only a BCL *profile*
  — a set of assemblies — not a runtime platform port. No shortcut.
- **Pretending to be Linux** (`--host=arm-unknown-linux-gnueabi`). Would make
  several configure checks pass, and would also enable `use_sigposix`,
  `-D_GNU_SOURCE` and the `/proc`-based code paths, none of which exist. Being
  an unknown platform and filling the gaps explicitly makes failures appear at
  the real problem.
- **`-D__TM_GMTOFF=tm_gmtoff`** to satisfy configure's timezone check. It would
  make our `struct tm` one field longer than the one `libc.a` was compiled
  with, so `localtime_r` would leave `tm_gmtoff` uninitialised — worse than not
  having the field. The check turned out to be vestigial anyway:
  `HAVE_TM_GMTOFF` and `HAVE_TIMEZONE` are referenced by **nothing** in the
  Mono 6.12 tree, so answering it in the cache is free.
- **Fetching Mono's submodules.** `fetch-mono.sh` used to pull `linker`,
  `corefx`, `corert` and `api-snapshot` "to be safe" — ~900 MB that a
  `--disable-mcs-build` runtime never reads.

---

## Judging an intermittent failure: scripts/vita-loadtest.sh

Every wrong conclusion this document records about the load stall came from a
single run, or from two runs that happened to agree: "the stall is deterministic on
one map", "the fast RLE decoder causes it", "the write bracket is not involved".
The failure is intermittent, so one run is not evidence.

`scripts/vita-loadtest.sh <ip> [runs] [seconds]` launches repeatedly and reports how
far each run got:

```
  run 1: timeout  stages=6/6 maps=-  [fast RLE decoder disabled]
  ...
  reached all six stages: N of M
```

It pushes nothing, so what it measures is exactly what was deployed. Judge a change
by whether it moves the distribution.

## The configuration currently on the device

So that "what was deployed" is never a question again. Values, and why each is what
it is:

| Setting | Value | Why |
|---|---|---|
| `_newlib_heap_size_user` | 24 MiB | Measured peak use is 14 MiB; the reserve is one memblock out of the partition the managed heap starves in |
| `max-heap-size` | 144m | The largest bound the partition can honour: 24 + 65 (driver) + 144 = 233 of 241 |
| `major` / `minor` | `marksweep` / `simple` | Serial; nothing has shown a reason to change it |
| Render-target pool | phycont | Was CDRAM, which is the pool that runs dry; phycont was 26 MiB idle for several sessions |
| Display buffers | CDRAM | Phycont tried and reverted: the targets already hold 18.5 of its 26 MiB |
| Static vertex buffers | CDRAM, then main RAM | Written once, GPU-read; they were paying 256 KiB per renamed slot before |
| Textures | CDRAM, then main RAM, suballocated | One memblock each cost 281.8 MiB for 78.8 MiB of pixels |
| Mixer thread | Vita thread, priority `0x60` | Runtime threads run at 128; `0x40` starved the loader badly |

Markers, all under `ux0:data/Celeste/` and all off unless stated:

| Marker | Effect |
|---|---|
| `state-probe.txt` | The state probe. **Off**: it destabilises the runs it observes |
| `fast-rle.txt` | Replaces Celeste's RLE decoder. Verified correct over 4010 cases; measured at about 1 s of a 73 s load, and confirmed not to destabilise |
| `defer-ending-art.txt` | Stubs ~24 MiB of ending/credits art. Frees the memory; those scenes render wrong |
| `dump-on-map-stall.txt` | Faults deliberately when load progress freezes, to capture a coredump |
| `use-interpreter.txt` | Interpreter instead of the JIT. Far too slow to be useful: zero load stages in 12 minutes |
| `gc-verify.txt` | SGen self-verification. Very slow; leave off unless chasing heap corruption |
| `dump-on-suspend-failure.txt` | Fault deliberately when a suspend-state read fails, so the coredump keeps every thread's registers |
| `autoinput.txt`, `autodie.txt`, `loadcount.txt` | Test harness hooks: replay input, die on purpose, count loads |
| `gc-log.txt` | SGen reports every collection and its stop-the-world time. Cheap enough to use for a run; one memory-card write per collection |
| `safe-composite.txt` | Restores a CPU wait before the frame's composite pass, at roughly 80 ms a frame. Only needed if render-target artefacts appear |
| `hires-half.txt` | Renders targets larger than the panel (the 1922x1082 HUD, the 1610x1000 journal pages) at 960x544. Measured +36% at the title screen; costs interface resolution, and removes the point-sampling the padded 1922 pitch forces |

## 8. How to resume

```bash
./scripts/fetch-mono.sh        # verifies the pin, applies patches/mono/*.patch
./scripts/build-mono.sh        # resumable; stamps in work/mono/build/.stamps
```

Force a phase: `MONOVITA_FORCE={autogen,configure,make,all}`.
**Change `CFLAGS`/`CPPFLAGS` → you must force `configure`.**

Build directory is `work/mono/build` (gitignored). Never `build/` — that is the
shared Vita CMake tree owned by another component.

Editing the Mono tree: change `ext/mono` directly, then regenerate the patch
with `git -C ext/mono diff -- <file>` and prepend a `Subject:` line.
`fetch-mono.sh` hard-resets `ext/mono`, so anything not in `patches/mono/` is
lost by design.

Adding native symbols from another component — no C is edited:

```cmake
set(MONOVITA_PINVOKE_DEFS ${MONOVITA_PINVOKE_DEFS}
    ${CMAKE_CURRENT_SOURCE_DIR}/fna3d_gxm.def CACHE INTERNAL "" FORCE)
```

Regenerating the full list from the user's install (output stays in the build
directory, never committed):

```bash
python3 src/monovita/defs_from_assembly.py work/mono/gen/game.def \
    "<install>/Celeste.exe" "<install>/FNA.dll"
```

The launcher includes **only** `mono_boot.h`:

```c
#include "mono_boot.h"
int main (int argc, char **argv) {
        /* bring up graphics/audio/input first — managed Main() calls into
           SDL2/FNA3D almost immediately */
        return monovita_run ("ux0:data/celeste", argc, argv);
}
```

`monovita_run` returns the managed exit code, or `-1` platform init failed,
`-2` `Celeste.exe` missing/not managed, `-3` `mono_jit_init_version` failed,
`-4` no entry point. It never returns 0 on failure.

## System.Native is required, and how to provide it

Managed execution now reaches Celeste's own static initialisers. The next
blocker is not optional and worth stating precisely, because it is easy to
assume otherwise: Mono 6.12's BCL routes **basic file I/O** through the corefx
`System.Native` shim, not through `MonoIO`. The failure is

    System.TypeInitializationException: type initializer for 'Sys'
      ---> System.DllNotFoundException: System.Native
      at Interop+Sys.LChflagsCanSetHiddenFlag()
      at Interop+Sys..cctor()
      at System.IO.FileSystem.FileExists(...)

`File.Exists` is enough to trigger it, so no part of the game can run without it.

### Why Mono's own build does not produce it

`configure` leaves `MONO_NATIVE_CC` (and every other `MONO_NATIVE_*` variable)
empty for this target, so `mono/native/Makefile` invokes libtool with no
compiler and fails with `unrecognised option: '-DHAVE_CONFIG_H'`. That error is a
symptom, not the problem: the subsystem was never configured for the Vita.

### The shape of the fix

The sources are present -- `ext/mono/external/corefx/src/Native/Unix/
System.Native`, 21 files, ~7500 lines, 187 `SystemNative_*` entry points -- so
this is a configuration and feature-detection job, not a reimplementation.

1. **Write `pal_config.h` by hand.** corefx generates it from
   `Common/pal_config.h.in` (89 `cmakedefine` entries) using its own CMake
   feature tests, which cannot run against a cross toolchain with no host to
   probe. Nearly all should be left undefined; `pal_io.c` alone consults about
   twenty (`HAVE_LSEEK64`, `HAVE_READDIR_R`, `HAVE_LCHFLAGS`, `HAVE_INOTIFY`,
   `HAVE_MMAP64`, ...). Undefined is the safe answer: each guards a fast path
   with a portable fallback.
2. **Compile the subset we need from our own CMake**, not through Mono's build
   system. `pal_io.c`, `pal_errno.c` and `pal_string.c` cover file I/O; add
   others only when a runtime `EntryPointNotFoundException` names one. This is
   the same approach already taken for termios (`src/monovita/vita_termios.c`
   plus a local `include/termios.h`).
3. **Register the entry points** in `src/monovita/vita_pinvoke.def` under a
   `System.Native` module. The table already handles this shape, and the
   whole-archive lesson from SDL applies: weak references do not pull members out
   of a static archive, so these objects must be linked in deliberately.

Work driven by the exact exception messages rather than by porting all 187 up
front; the runtime's `pinvoke-missing=N` line at startup tracks the remainder.

## Saving needs Mono's file-sharing emulation turned off

Celeste could not save. `Backups/0.celeste` held 14,511 bytes of correct XML and
`Saves/0.celeste` was zero bytes, with three of these per attempt in the log:

```
ERROR: System.IO.IOException: Sharing violation on path
  ux0:/data/Celeste/…/Saves/0.celeste
```

Mono emulates Windows file-sharing semantics, and the bookkeeping is a hash table
keyed on `(st_dev, st_ino)` — `share_allows_open` in `w32file-unix.c`. sceIo
reports neither. The launcher now stats two different files at startup and says
so out loud, because everything downstream depends on it:

```
stat: Celeste.exe -> rc=0 dev=0 ino=0 | FNA.dll -> rc=0 dev=0 ino=0
  -- IDENTICAL: Mono's share table cannot tell files apart
```

Every file hashes to one entry, so the share rules were enforced *between
unrelated files*: hold any file open for reading and opening any other file for
writing is refused. `UserIO.Save` does exactly that — write the backup, reopen it
to verify, then `File.Copy` it over the live save with the source still open.

`patches/mono/0017` skips the table on this platform and reports every open as the
first one. That gives up sharing emulation, which on a single-process console
protects nothing; what it was doing here was refusing legitimate opens. Entries
become standalone rather than table-owned, so `file_share_release` frees them
itself.

Verified end to end: `saving=True result=False` while in flight, then
`result=True`, no errors, and `Saves/0.celeste` parses as XML with the session in
it (`CurrentSession Level="0" Deaths="1"`, `Area ID="0" Mode="Normal"`). The state
probe in `src/contenthook/StateProbe.cs` reports `UserIO.Saving` and
`SavingResult`, which is what separated "the game never asked to save" from "the
write failed" — the first several runs looked like a save bug and were simply
runs that never reached a checkpoint.

## The prepended base directory cannot be fixed at the source

The paths in those errors carried the base directory prepended more than once
(`ux0:/data/Celeste/ux0:/data/Celeste/…`), which read like a bug in the port's
own path handling. It is not, and it cannot be tidied where it appears. The state
probe now measures it directly, once per run:

```
title='ux0:data/Celeste/'  base='ux0:/data/Celeste/ux0:data/Celeste/'  cwd='ux0:/data/Celeste'  (asset resolves)
```

`base` is `AppDomain.CurrentDomain.BaseDirectory` and it is doubled: the current
directory, plus the directory Mono derived for the domain. The cause is the one
`patches/mono/0012` fixes natively — `ux0:data/Celeste` is a rooted path, but only
a leading `/` or a Windows drive letter counts as rooted to
`System.IO.Path.IsPathRooted`, so `Path.GetFullPath` judges it relative and
prepends the working directory. `0012` teaches the *native* `g_path_is_absolute`
about device prefixes. The managed half of the same misjudgement lives in
mscorlib, which this port ships as the prebuilt binary from the official Mono
package, so there is no source to correct. Rebuilding the BCL to fix a string
that is already repaired downstream is not a trade worth making.

What makes it harmless is `patches/mono/0015`, at the point every path reaches
the OS: everything before the *last* device prefix was prepended and is dropped.
That is depth-independent, so a path doubled twice more still resolves. The
number of copies varies with how many managed layers touched the path, which is
why it has been seen as two and as four.

Two things follow, and both are load-bearing rather than cosmetic. `0015` is not
a workaround that could be removed once the "real" fix lands — it *is* the fix,
and the managed string will stay wrong. And `TitleLocation.Path` above is right
(`ux0:data/Celeste/`, single) only because FNA takes `SDL_GetBasePath` on this
platform rather than `BaseDirectory`; see `src/platformshims/sdl_basepath.c`. A
device build made before that override existed looked for
`app0:/Content/Monocle/MonocleDefault.xnb` and died on Celeste's first asset. The
probe prints both values so which one is in force is a fact in the log rather
than something inferred from a stack trace.

## Process.Start must not be allowed to fail

Celeste catches its own crashes: `Monocle.Engine.RunWithLogging` writes
`errorLog.txt` and then calls `Monocle.ErrorLog.Open()` to show it to the player,
which is `System.Diagnostics.Process.Start` on the file. A console has no shell,
no file associations and no `xdg-open`, so Mono's
`ves_icall_System_Diagnostics_Process_ShellExecuteEx_internal` reports failure and
the managed side turns that into `Win32Exception: Operation not supported`.

That throw happens inside the handler for the first exception, in the outermost
managed frame, so nothing catches it. The runtime takes the process down through
`mono_unhandled_exception_internal`, which on a device is reached as:

```
FATAL * Assertion: should not be reached at .../metadata/exception.c:1299
```

The result is that the diagnostic the player needs is replaced by one about the
diagnostic machinery, from an abort rather than a clean exit. This was observed
on hardware, not theorised.

`patches/mono/0018` answers the request with success and a log line and does
nothing else. The API has no way to say "acknowledged, but there is nothing to
show", and a courtesy the platform cannot perform is not worth a crash — the file
it wanted to open is beside the log anyway. The returned handle is
`INVALID_HANDLE_VALUE`, which is safe because `SafeProcessHandle` derives from
`SafeHandleZeroOrMinusOneIsInvalid` and so never tries to close it.

Because this path is only reached once the game has already crashed — the worst
moment to discover it is broken — the state probe exercises it deliberately, once
per run, on a file that certainly exists, and reports the outcome:

```
shellexec=ok
monovita: shell-execute ignored (no viewer on this platform): ux0:data/Celeste/launcher.log
```

## Partial unmaps: one live window was not enough (fixed)

A Vita memblock is allocated and freed as a unit — the kernel has no partial
free — so `src/monovita/vita_mmap.c` tracks, per block, which sub-ranges are
still considered mapped, and returns the block when nothing is. That tracking
used to be a single `[live_lo, live_hi)` window, which can express exactly two
shapes: a prefix cut and a suffix cut. Those are what `mono_valloc_aligned` does
with its over-allocate-then-trim idiom, and they were the only shapes any caller
produced during startup — which is as far as this had been exercised when it was
written.

The collector does something else. A 55-second Prologue run refused **89** unmaps
with `ENOSYS`:

```
monovita: vita_munmap: interior hole [0xa67dc000+65536) inside [0xa6770000,0xa67f4000) is not representable
```

Each was a distinct 64 KiB or 128 KiB piece of a roughly half-megabyte block —
SGen releasing major heap sections one at a time. The cost was not the
bookkeeping. Because a piece removed from the middle could not come out of the
window, the window never emptied, so a region SGen had released *in full* could
never reach the one condition that returns memory to the kernel.

The live set is now a small array of disjoint spans (`src/monovita/vita_span.h`,
eight per block, ~22 KiB of fixed BSS for the whole table). An unmap subtracts
from the set; the block goes back to the kernel when the set becomes empty,
whether that took one unmap or twenty. A contiguous cut can split at most one
span, so the space needed is bounded at a single slot and the only failure —
running out of slots — is decided before anything is modified, leaving the set
exactly as it was rather than half-applied. Exhaustion is still refused with
`ENOSYS` and is now counted, and `vita_mmap_refused_splits()` puts it in the
launcher's status line as `unmaps-refused=` when it is not zero.

The waste figure is now derived (`committed - live`) instead of accumulated, so
it cannot drift out of step with the table.

### What it changed, measured

Same scene, same script, before and after:

| | refused unmaps | heap | held but unused | blocks |
| --- | --- | --- | --- | --- |
| one window | 89 | 168836K | 16312K | 190 |
| span set | 0 | 168836K | 24440K | 190 |

Read that carefully, because two of those columns move the wrong way if you
expect a memory saving. **No block was returned during this run**, and the
reported waste went *up* by about 8 MB. Both are right. The 8 MB is the memory
that was being held all along: previously an interior unmap failed, so nothing
was recorded and the loss was invisible, and now it is tracked as freed-but-held
and shows up in the figure. The number got worse because it got honest.

What is fixed is that Mono is no longer told a `munmap` failed — 89 failures to
zero — and that a block whose pieces are all released now empties and is
returned. That no block did so in 55 seconds of steady-state play is expected: a
heap in use keeps some section of each block live.

### The held memory reaches a steady state (measured)

The open worry about this change was that the held-but-unused total, now that it is
counted honestly, might climb without bound — roughly 8 MB a minute was the
estimate implied by the refusal rate. It does not. Six consecutive once-a-minute
samples from a full five-minute soak, walking and jumping throughout:

```
monovita: engine=jit heap=24200K(+4120K slack,16 blk)    jit=128K/4096K(1 slab)
monovita: engine=jit heap=168840K(+23352K slack,189 blk) jit=3272K/4096K(1 slab)
   ... and the five samples after it are byte-identical to that second line
```

One reading during startup, one once the level is up, and then nothing moves: heap,
slack, block count and JIT usage are all identical across five minutes of
continuous play. So the pieces the collector releases are being reused rather than
accumulating, and the slack is a steady-state cost — about 23 MB against ~340 MB —
not a leak. That was the reading the change asked to be watched, and this answers
it.

### Why the interval algebra has a host test

`src/monovita/tests/spantest.c`, run by `run-host-test.sh` and by
`scripts/build.sh`. `vita_mmap.c` itself cannot be compiled on the development
machine — psp2 headers, a kernel mutex, a real allocator — but the span algebra
has no such dependency, which is why it is in a header of its own.

It is also the piece where a mistake does not announce itself. A wrong comparison
does not crash: it silently forgets that some pages are live, the set reaches
empty early, and the block is handed back to the kernel while the collector is
still using it — a use-after-free reached through the GC, on a console, with no
debugger. So the test compares against a byte-map model, where a byte is live if
no removal covered it, over every pair of removals in a small block (8281 cases)
and then over 20000 random sequences, checking the set's invariants as well as
its contents, under ASan and UBSan. Named cases cover the shapes and their
boundaries; the exhaustive pass covers the off-by-one nobody thinks to write down.

## Nothing on this platform has a working stderr, and it keeps costing time

Three separate subsystems in this port were writing diagnostics into a sink that
does not exist on the device, and each one was found the same way: by noticing
that a subsystem which was supposed to be loud had said nothing at all.

The platform fact is in `src/launcher/main.c`: there is no terminal behind the
standard descriptors, and vitasdk's `write(2)` cannot be replaced from the port --
both `printf` and `write` were probed and neither routes through a locally defined
`_write`. So `fputs(..., stderr)`, `printf`, and anything built on them are
discarded silently. Not buffered, not truncated: gone.

What that cost, in order of discovery:

| Subsystem | Wrote to | Consequence |
| --- | --- | --- |
| Mono's own `Console.WriteLine` | `write(2)` on fd 1 | Would have thrown `IOException` and killed any thread that logged. Fixed in `patches/mono/0015` by routing console writes to the log. |
| `src/fmodvita/` (`fv_logv`) | `stderr` | The entire audio layer was silent about itself, including `mixer: ... there will be no audio` and the missing Vorbis sidecar that was the actual blocker. Audio looked unimplemented for far longer than it was. |
| `src/platformshims/scripted_input.c` | `SDL_Log` (→ `stderr`) | Its truncation warning was invisible, so a 145-press script silently ran as 64 presses and a "five-minute soak" spent its last two and a half minutes idle while its header said otherwise. |

The working sinks are `monovita_logf` (the port's own line-oriented log, which the
launcher points at `ux0:data/Celeste/launcher.log`), `FNA3D_HookLogFunctions` for
the graphics driver, and `fv_set_log` for audio. **A new subsystem should be wired
to one of them before its first diagnostic is written**, not after someone
notices the silence. The launcher installs all three in `main`.

The general lesson is worth stating separately from the mechanism, because it is
the expensive part: on this platform a subsystem that reports nothing is
indistinguishable from one that is working. Every one of these was found by
asking "why is this quiet?" rather than by an error, and each had been quiet for
days.

## The measured hardware memory envelope

Every memory figure in this project came from the emulator until the first device
run. These come from `sceKernelGetFreeMemorySize` on a retail unit, sampled in the
launcher before the runtime starts and again inside the graphics driver:

| Pool | Free at launcher start | Notes |
| --- | --- | --- |
| `USER_RW` (main) | 148480 K (145 MiB) | after crt0 has already reserved the newlib heap |
| `USER_CDRAM_RW` | 114688 K (112 MiB) | untouched by the port until this session |
| `MAIN_PHYCONT_RW` | 26624 K (26 MiB) | unused |

The newlib heap is a **fixed up-front reservation out of `USER_RW`**, defaulting to
128 MiB when a program does not declare `_newlib_heap_size_user`
(`share/gcc-arm-vita-eabi/samples/newlib_heapsize_ctrl` documents this). The
launcher declared nothing and so took the default; the smoketest had always set it
explicitly, which is why the smoketest never hit any of this. Reducing it to 96 MiB
raised free `USER_RW` from 115712 K to 148480 K — **exactly 32768 K**, which
confirms both the mechanism and the arithmetic.

So the app's main-memory partition is about **241 MiB** (145 free + 96 reserved),
not the "~340 MB of usable RAM" that appears elsewhere in these documents. That
figure is a statement about the console, and it is not the number a design should
be checked against: what a design gets is one partition, minus whatever the C heap
is holding.

### Three consumers, one partition, no arbitration

The envelope only makes sense once you see what competes for it. `USER_RW` is the
only pool any of these can use, and until this session nothing bounded any of them:

| Consumer | Takes | Bounded by |
| --- | --- | --- |
| C heap (`_newlib_heap_size_user`) | 96 MiB, reserved up front | a constant in `src/launcher/main.c` |
| SGen's managed heap (via `vita_mmap`) | *everything left* | nothing, until `max-heap-size` was set |
| GXM's own driver memblocks | ~1 MiB, late | nothing — and it asks last |

The order matters: the graphics driver asks **after** Mono has started, so an
unbounded collector starves it. Free `USER_RW` was measured at **-2048K** by the
time `sceGxmCreateRenderTarget` wanted 944 KiB for its own driver memblock, which is
why the port could not create a graphics device at all.

A round trip worth recording, because it looked like the answer and was not.
Reducing the C heap 128 -> 96 MiB freed exactly 32768 K and let graphics init
succeed; the next fault landed in the JIT (`mono_regstate_new` from
`mini_method_compile`), suggesting the 32 MiB had come out of malloc's pocket. Since
GXM's two *large* consumers had by then moved to CDRAM, restoring 128 MiB seemed
safe — and it was not: `sceGxmCreateRenderTarget` failed again with
`SCE_GXM_ERROR_OUT_OF_MEMORY`. The reason is that its failing allocation is GXM's
own driver memblock, taken from `USER_RW` with `driverMemBlock =
SCE_UID_INVALID_UID`, which **no pool choice of ours can relocate**. Moving the
patcher buffer and the render-target surfaces to CDRAM was correct on its own merits
and freed ~42 MiB of the scarcest pool, but it could never have fixed this one.

So the C-heap size was never the real variable. The real one is that SGen had no
ceiling, and `MONO_GC_PARAMS=max-heap-size=` is the lever
(`src/monovita/mono_boot.c`). Trading the C heap against the driver is a symptom
treatment; capping the collector is the structural fix.

### The consequence, which is a design problem rather than a tuning one

The emulator's managed heap reached **168840 K (165 MiB)** in a level. The largest
`USER_RW` figure measured on hardware is **145 MiB**, and that is before the
graphics driver, the loaded assemblies or the atlas data take their share. The
managed heap as the emulator exercised it **does not fit**, and no amount of driver
tuning changes that.

Three things follow, and the third is the uncomfortable one:

* The atlas block-compression work (`src/contenthook/`) is more necessary than its
  own rationale claimed, not less — it was justified against 340 MB.
* CDRAM and phycont are nearly free and largely unusable for a managed heap: SGen
  scans constantly and uncached reads would be ruinous. They suit GPU-side data,
  which is why the shader patcher buffer and the render targets moved there.
* The port has never reached a frame on hardware, so **no hardware measurement of
  the managed heap under load exists yet**. The 165 MiB figure is what the emulator
  did with an unconstrained budget; the real requirement may be lower once the
  collector is under pressure. That is a measurement to take, not a hope to rely
  on.

`MAIN_GAME_RW`, per the note in `vita_mmap.c`, is a separate fixed partition sized
by the SFO's `ATTRIBUTE2`. That is the likelier memory lever and it has not been
tested; an `EBOOT_APP_MEMSIZE=128` experiment moved `USER_RW` not at all (the SFO
was pushed and the app relaunched, and the figure was byte-identical), which tested
the wrong pool rather than disproving the mechanism.

## SGen faults during sweep on hardware (open, well-characterised)

The port reaches asset loading on a device and then faults, reproducibly, in the
same place across three separate builds:

```
thread 0x400101fd
  pc : sweep_block_for_size <- ext/mono/mono/sgen/sgen-marksweep.c:1435
  lr : sweep_block          <- ext/mono/mono/sgen/sgen-marksweep.c:1518
```

Line 1435 is `MS_CALC_MARK_BIT`, immediately followed by `MS_MARK_BIT (block, word,
bit)` — mark-bit arithmetic derived from an object address, indexing into the
block's mark words. A fault there means `word` is out of range, i.e. the object
does not belong to the block being swept. Registers do not obviously incriminate
the block: `r3=0x893d4000` is 16 KiB-aligned as a block base should be, with
`r0=0x893d4e90` inside it.

The log stops at `preload: System.Xml`, so this is early asset loading, and the
launcher's other threads are healthy in every dump (`keepawake_thread` and
`watchdog_thread` both parked in `sceKernelDelayThread`), which also means neither
the watchdog nor the suspend-failure path produced these dumps — they are genuine
faults.

### Eliminated, each by a controlled test rather than by argument

* **Returning emptied memblocks to the kernel** (the one behaviour the span set
  added). `VITA_MMAP_RETURN_EMPTY_BLOCKS 0` keeps all tracking and frees nothing;
  the absence of any "returning block" line confirmed the gate held, and the fault
  reproduced unchanged. The switch is kept in `vita_mmap.c` for the next such
  suspicion.
* **A failed memblock allocation handed to SGen as a null block.**
  `sceKernelAllocMemBlock` failures were silent; they now log the request size, the
  error and all three pools' free space. None occurred before the fault.
* **`scenesPerFrame` / driver greed for the earlier graphics failure** — that was a
  different bug, fixed, and is recorded above.

Worth stating plainly because it shaped a whole session: the emulator exercises
almost none of this. A 55-second emulator soak under load returned **zero**
memblocks, while hardware returns them constantly during startup — 4 KiB up to
4.6 MiB. Every emulator result that made the span set look safe tested none of its
new behaviour. "The emulator is happy" is weakest exactly where a change is new.

### Where to look next

* **`madvise` zeroing is not a necessary condition** — tested, but read the result
  carefully. With `VITA_MMAP_ZERO_ON_DONTNEED 0` the fault reproduced identically,
  *and* the run logged not one skipped zeroing, meaning the path was never reached
  with `DONTNEED`/`FREE` on a tracked range. So a run in which nothing was ever
  zeroed still crashed in the same place, which eliminates zeroing as necessary
  without showing it is harmless when it does occur.

  Taken with the other two tests, **the whole mmap layer is now cleared as a
  necessary condition**: the fault reproduces with nothing unmapped, nothing zeroed
  and no allocation failure. Either something else corrupts SGen's block structure,
  or SGen is being run in a state it does not expect.

* **The leading remaining hypothesis is the suspend machinery**, which connects this
  to weakness 0 rather than treating them as separate bugs. SGen's sweep assumes the
  world is stopped. This port is known to have threads that fail to reach a
  safepoint — that is exactly what weakness 0 is — and its preemptive-suspend
  backend is a set of aborting stubs, so a *detected* failure is loud
  (`Cannot read suspend state ...`) while an undetected one is silent. A sweep
  running against still-live mutators would corrupt block structure and fault
  precisely where these dumps land. Both problems appear on hardware and are rare or
  absent on the emulator, which fits a timing-sensitive cause.

  **Weakened by reading the source, before spending a device run on it.**
  `sgen_unified_suspend_stop_world`'s retry loop (`sgen-stw.c`) breaks only when
  `restart_counter == 0`; there is no give-up path. It retries forever with a
  growing sleep, so a thread that never reaches a safepoint yields a *hang*, or the
  loud `Cannot read suspend state` abort — not a sweep quietly proceeding against
  live mutators. The observed symptom is a fault, so this mechanism does not fit.
  It is not fully excluded (the loud abort and this fault could share a root cause)
  but it is no longer the leading candidate.

* **Not `posix_memalign` / the C heap.** `mono-mmap.c` defines
  `mono_valloc_aligned` twice under `#ifdef`, and the fallback allocates SGen's
  memory from the malloc heap instead of via `mmap`. That would have relocated the
  entire investigation — and it is not what this build compiles: the object file
  (`work/mono/build/mono/utils/libmonoutils_la-mono-mmap.o`) references `mmap` and
  contains no `posix_memalign`. Confirm against the object, not the source, because
  the guards make the source ambiguous.

So SGen's memory does come through `vita_mmap`, whose three write and unmap paths
are each cleared as necessary conditions. That combination is the useful state of
this bug: the layer is implicated by construction and exonerated by test, which
points at *how* it is being used — alignment, the trimming idiom, or an assumption
SGen makes that this layer satisfies differently — rather than at the layer itself.
### The memory was mapped — read this before suspecting the mmap layer again

The coredump answers this without another device run. `MEM_BLK_INFO` carries the
kernel's memblock table at the moment of the fault, and the block SGen was sweeping
is inside a live mapping:

```
faulting block base (r3)   0x893d4000
covering memblock          0x89380000 + 524288 (512 KiB)  ->  [0x89380000, 0x89400000)
```

So this is **not** a reference to unmapped memory. That agrees with the three
controlled tests above and closes the question from the opposite direction: the
mapping existed, so no amount of auditing `vita_mmap`'s unmap or zero paths will
explain it. What remains is the *contents* or the *arithmetic* — a corrupt
`MSBlockInfo` (a garbage `obj_size` sends `sweep_block_for_size` walking past the
block's mark words) or a block address SGen derived incorrectly.

Two concrete things to check next, in this order because the first is free:

1. ~~`MS_BLOCK_SIZE` against what this port hands out.~~ **Checked, and it is
   correct.** `ms_block_size` is set from `mono_pagesize()` and then raised to
   `MS_BLOCK_SIZE_MIN`, so with this port's 4 KiB page it lands on **16 KiB**. The
   faulting block base `0x893d4000` is exactly 16 KiB-aligned, so the mask in
   `MS_BLOCK_FOR_OBJ` resolves correctly and the port's page size does not distort
   it. This also explains the 512 KiB memblock in the dump: marksweep allocates
   blocks in batches of 32, then releases individual 16 KiB pieces — which is the
   interior-hole pattern the span set exists to represent.

   Worth noting what this makes structurally important: `MSBlockInfo` lives *inside*
   the block memory (`MS_BLOCK_FOR_OBJ` casts the masked address to
   `MSBlockHeader*` and takes `->info`). So the header, including `obj_size` and the
   mark words, is in-band. Anything that writes to a block SGen still owns destroys
   exactly the fields whose corruption produces this fault. Both write paths in this
   layer have been tested and neither is necessary for it, but that is the shape of
   whatever the cause turns out to be.

2. **Ask SGen to check itself, before writing any more instrumentation.** The
   collector ships verification that is far better than anything hand-rolled here:
   `MONO_GC_DEBUG=check-at-collect`, `verify-before-collections`, and the
   `MONO_GC_PARAMS` knobs that select a different major collector or disable
   concurrency. These are run-time configuration, cost one launch each, and would
   either catch the corruption earlier with SGen's own diagnosis or narrow it to a
   specific collector path. Doing this before adding more logging is the cheaper
   order, and it was not tried.

3. **Only then** log allocations and trims with their alignment, and compare against
   the block address in the next dump. Descriptive, not another hypothesis.

How to read `MEM_BLK_INFO` at all, since `scripts/vita-crash.py` does not: it is a
`PT_NOTE` entry in the gunzipped core, and records appear as adjacent
`{base, size}` 32-bit pairs — searching for a pair whose range covers an address of
interest is enough to answer "was this mapped", which is the question that matters.
`SUMMARY_INFO` is only an index of the other notes and carries no fault reason;
`BUDGET_INFO` needs its struct layout before it is worth anything.
* The coredump carries far more than `scripts/vita-crash.py` reads — including
  `MEM_BLK_INFO`, which should contain the kernel's memblock table at the moment of
  the fault. That would say directly whether the faulting address was mapped, which
  is the question. `SUMMARY_INFO` is only an index of the other notes; `BUDGET_INFO`
  needs its struct layout before it is worth anything.
* Every build pushed to hardware must keep its unstripped ELF, or a dump cannot be
  symbolised. `scripts/deploy.sh` does this automatically; pushing by hand with
  `curl` does not, and five builds were pushed by hand before that was noticed.

## The interpreter path ends the run, and what that does not prove

Found while trying to test the JIT hypothesis on hardware, and both matter because
other conclusions lean on them.

### The interpreter path hangs at engine selection

`monovita_set_interp_mode (MONOVITA_INTERP_ALL)` is now selectable from the launcher
via `ux0:data/Celeste/use-interpreter.txt`. The switch works — the log confirms
`interpreter selected` — but the run then stops dead:

```
[celeste-vita] runtime: stage: engine selection
```

and never advances. No coredump, no further output, no growth over 20 seconds. That
stage is where `mono_jit_parse_options (1, { "--interpreter" })` runs, so either that
call or `mono_jit_init_version` behind it does not complete on this port.

The consequence for the investigation is that **the JIT hypothesis remains
untested**. The interpreter was chosen precisely because it never emits code and so
tests the VM-domain boundary without touching it (`mono_boot.h` recommends it for a
suspected codegen bug), but it cannot serve as a control while it hangs earlier than
the thing it was meant to bypass. Fixing this is worth doing for its own sake: the
header advertises the interpreter as the automatic fallback when the JIT cannot get
executable memory, and that fallback has evidently never run on hardware.

### Did it hang, or exit? Undetermined — and the watchdog's silence is the clue

The obvious reading was that `watchdog_thread` failed: it is armed to fault on
purpose after `WATCHDOG_STALL_US` (25 s) without a log line, precisely so a hang
becomes a symbolisable coredump, and no dump appeared. Reading the code does not
support that. The stall check sits *before* the once-a-minute status line, so it does
not depend on that branch running, and `g_game_running` cannot be gating it because a
run that never displays a frame stays watched by design.

If the watchdog thread was alive it should have faulted at about 26 seconds. It did
not — which is better evidence that **the process was no longer running** than that
the watchdog is broken. A clean exit produces exactly what was observed: the log
stops, no fault, no coredump.

Two things this does *not* establish, stated so the record is not overclaimed:

* It is not "the interpreter is not compiled in". `DISABLE_INTERPRETER` is undefined
  in `work/mono/build/config.h`, so the interpreter is present in this runtime.
* It is not confirmed that the process exited, only that exit fits the evidence
  better than a hang. Distinguishing them needs one cheap observation nobody has
  taken: whether the app is still foreground on the device after the log stops.

## The corruption is mode-independent — and inert guard pages are why it is silent

Patch 0020 made the interpreter selectable for the first time (see above), which
turned the JIT into a testable variable rather than an assumption. The result argues
against the JIT being the cause:

| Configuration | Faulting location |
| --- | --- |
| JIT + `marksweep-conc` | `sweep_block_for_size`, sgen-marksweep.c:1435 |
| JIT + `marksweep` (serial) | `mono_regstate_new` / `mono_compile_is_broken`, in `mini_method_compile` |
| Interpreter + `marksweep` | `sweep_block_for_size` again, plus `mono_arch_get_ftnptr_arg_trampoline` |

The sweep fault occurs with **both** collectors and with **code emission removed
entirely**. So the JIT crash in the middle row was a secondary manifestation —
whichever subsystem happened to touch the damaged block structure first — and
weakness 1 (VM-domain semantics) is no longer the leading explanation. The
interpreter run did get roughly 50% further through startup (9034 bytes of log
against 6170), which is worth having, but it did not change the failure.

What survives all of this is narrow and specific. SGen's `MSBlockInfo` lives *in-band*
at the start of each block (`MS_BLOCK_FOR_OBJ` masks the object address and casts),
so `obj_size` and the mark words share pages with ordinary data. Something writes
into a block SGen still owns. Everything this port could plausibly be doing to cause
that has been eliminated by controlled test: unmapping (gated off, fault persisted),
zeroing (gated off, fault persisted), failed allocations (logged, none), alignment
(`ms_block_size` is 16 KiB and the block base is 16 KiB-aligned), and the address
being unmapped (`MEM_BLK_INFO` shows a live 512 KiB memblock covering it).

**The likely enabler is weakness 3, and it explains the silence rather than the
corruption.** `mprotect` does not change hardware permissions here, so SGen's guard
pages are inert. On a normal target an overrun into a guard page traps at the
instruction that did it; here it writes through and is discovered much later, in a
sweep, with no trace of the culprit. That reframes the problem usefully: the bug to
find is an overrun *somewhere*, and this port has disabled the mechanism that would
have named it.

Two things follow for whoever picks this up:

* Chasing the sweep is chasing the symptom. The productive move is to restore a real
  trap — even crudely, e.g. leaving a poisoned unmapped page between SGen regions —
  so the next overrun faults at its source instead of at the next collection.
* SGen's own verification (`MONO_GC_DEBUG=check-at-collect`,
  `verify-before-collections`) is still untried and costs one launch each. It would
  narrow *which* structure is damaged and when, which is strictly better than another
  hypothesis about who damaged it.

### SGen's own verification was enabled and said nothing

`ux0:data/Celeste/gc-verify.txt` now turns on `check-at-collect` and
`verify-before-collections` (`src/monovita/mono_boot.c`). A hardware run confirmed it
was active — `SGen self-verification enabled` appears in the log — and SGen reported
no corruption at all before faulting in the same place.

Do not read that as "the heap is clean". Both options validate **at a collection**,
so silence is equally consistent with no collection having completed before the
fault. Distinguishing those needs one more observation: log each collection as it
starts, and see whether any finish before the crash. Until that is done this run
rules out nothing, and it is recorded here mainly so the next person does not spend a
second launch discovering the same ambiguity.

The switch is worth keeping either way — it costs one file on the card, and once the
port survives its first collections it becomes the cheapest way to catch heap damage
close to its source.

### The sweep runs BEFORE any collection — this reframes the whole bug

The single most useful fact found, and it invalidates the framing every earlier
attempt used. With `MONO_GC_DEBUG=1,...` SGen logs every collection start
(`sgen-gc.c`, level 1). On hardware:

```
collections that ran before the fault: 0
```

Yet the fault is inside `sweep_block_for_size`. That is only consistent with SGen's
**lazy sweep**: `sweep_block` is called on demand from the allocator, not solely from
a collection. So the crash happens while sweeping a block that has **never been
collected**, whose contents are whatever its initial setup left there.

Two consequences:

* **Every "corruption over time" hypothesis was aimed at the wrong phase.**
  Unmapping, zeroing, allocation failure, alignment, JIT code emission and collector
  mode were all tested as things that might damage a block *during use*. None of them
  can matter if the structure was never right to begin with, which explains a long
  run of negative results.
* **The earlier verification silence was vacuous.** `check-at-collect` validates *at*
  a collection; with zero collections it never executed. That result rules out
  nothing, and would have been badly misread as "the heap is clean" without the
  collection counter.

Checked since, and all correct — so the initial structure is not obviously the port's
fault either: the batch request is
`sgen_alloc_os_memory_aligned (ms_block_size * alloc_num, ms_block_size, ...)` with
`ms_block_size` = 16 KiB; the observed memblock base is 16 KiB-aligned and the
faulting block is exactly its 21st slot; and `vita_mmap` unconditionally
`memset`s every allocation to zero because `sceKernelAllocMemBlock` makes no such
promise.

So the next step is narrow: instrument SGen's own block setup (`ms_alloc_block` and
the loop above it) and compare the header it writes against what the lazy sweep later
reads. That is a real piece of work rather than another guess, and it is the first
step in this investigation aimed at the correct phase.

### The block header is sane — the fault is in the walk, not the metadata

`patches/mono/0021` validates `block->obj_size` at the point the lazy sweep reads it
(non-positive, larger than a block, or misaligned all report, bounded to eight, silent
when healthy). A hardware run faulted with **nothing reported**, so `obj_size` is
plausible and `count = MS_BLOCK_FREE / block->obj_size` is therefore a sensible
number. The header was written correctly.

That clears the last "the metadata is wrong" theory and leaves the loop itself. Inside
`sweep_block_for_size`, line 1435 is `MS_CALC_MARK_BIT` followed immediately by
`MS_MARK_BIT (block, word, bit)` and then `MS_OBJ_ALLOCED (obj, block)`. Only the last
of those touches memory outside the block header: it dereferences the *object*. So the
next thing to separate is whether the fault is the mark-word read (in-band, and hard to
fault with a sane header) or the object dereference (out-of-band, and the only pointer
in the loop derived from arithmetic rather than from the block).

Recording the state of the eliminations, because they now form a fairly tight box:

| Candidate | Status |
| --- | --- |
| Unmapping emptied blocks | Cleared by test (gated off, fault persisted) |
| `madvise` zeroing | Cleared as necessary (never ran, fault persisted) |
| Failed allocation → null block | Cleared (logged, none occurred) |
| Address not mapped | Cleared (`MEM_BLK_INFO` shows a live 512 KiB memblock covering it) |
| Block alignment / `ms_block_size` | Cleared (16 KiB, base aligned, block is slot 21) |
| Initial zeroing | Cleared (`vita_mmap` memsets unconditionally) |
| JIT code emission / VM domain | Cleared as necessary (interpreter faults identically) |
| Collector mode | Cleared (fault under both `marksweep` and `marksweep-conc`) |
| Corrupt `obj_size` in the header | Cleared (0021 reports nothing) |

What that leaves is narrow and specific, which is the useful part: a sane block, a sane
count, and a walk that still goes wrong. Instrument `sweep_block_for_size` itself —
log `obj`, `word` and `bit` for the first iterations of the first block swept — and the
answer is one run away.

### The sweep may be a bystander — the faulting thread was never identified

Read this before continuing the investigation above, because it undermines its
premise.

`patches/mono/0021` now checks, on every iteration of the sweep walk, that the mark
word index is within `MS_NUM_MARK_WORDS` and that the object lies inside the block.
A hardware run faulted with **neither ever flagged**, on top of `obj_size` being
plausible. So the loop's arithmetic is correct, its accesses are in bounds, and the
memory is inside a mapped memblock (`MEM_BLK_INFO`) — and it still crashed.

The likeliest explanation is not a subtler bug in the sweep. It is that **the sweep
thread never was the faulting thread.** A psp2 coredump records every thread, and
`scripts/vita-crash.py` prints them all without saying which one crashed. A GC worker
parked in `sweep_block_for_size` while a different thread faults looks identical to a
GC worker that faulted. That was assumed, not established, and it was assumed for a
dozen runs because the frame recurred.

It also explains the pattern that should have been suspicious: nine candidate causes
eliminated in a row, each by a controlled test, none of them wrong about anything. If
the sweep is a bystander, all nine were correct answers to the wrong question.

What the eliminations are still worth: each one legitimately clears a subsystem —
unmapping, `madvise`, allocation failure, mapping, alignment, initial zeroing, JIT
emission, collector mode and the block header are all now known good. That is real,
and it does not depend on which thread crashed.

**The first thing to fix is the tool, not the runtime.** `vita-crash.py` should name
the faulting thread instead of leaving a reader to infer it from which frame looks
interesting. Where to find it: the dump's filename carries a hex field
(`psp2core-<time>-<hex>-eboot.bin.psp2dmp`) whose meaning is not yet established, and
the notes include `THREAD_INFO` and `SUMMARY_INFO` alongside the `THREAD_REG_INFO` the
tool already parses. Until a dump can say "this thread faulted", every conclusion drawn
from these dumps — including the ones above — rests on a guess about which registers
matter.

Corollary worth keeping: the JIT frames seen under the serial collector
(`mini_method_compile`, `mono_arch_create_specific_trampoline`) were dismissed as
secondary manifestations on the same reasoning. They may equally have been the real
fault, with the sweep as the bystander. The interpreter run does not settle it either,
since it still showed a sweep frame.

### Naming the faulting thread: what works, and what does not

`scripts/vita-crash.py` now labels every thread from the dump's `THREAD_INFO` note,
which it previously ignored. Records are `0x60` bytes — `{u32 status, u32 size,
u32 thread_id, char name[32], ...}` — and are located by scanning for plausible
thread ids rather than by a fixed offset, so a layout change degrades to "no names"
instead of to wrong names. Output now reads:

```
--- thread 0x40010003 [CVSM00001]
--- thread 0x4001010b [cv_watchdog]   <-- running code from this module
--- thread 0x400101fb [pthread]       <-- running code from this module
```

The marker's wording changed too. It said `in this module`, which reads as "this is
the faulting thread" and was taken that way for a dozen runs. It now says what it
actually means.

**The status word is not a fault flag.** Compared across six dumps: the main thread
reads 6, 7 or 8 in every one, every other thread reads 0, and the values do not track
where the crash was. It is a thread-state field. Do not re-test this.

So a definitive "this thread faulted" indicator is still missing. What remains
untried is the hex field in the dump filename
(`psp2core-<time>-<hex>-eboot.bin.psp2dmp`), whose meaning is unknown — the observed
values (`0x000a832b55`, `0x0008942c69`, `0x0008912643`) are too wide for a thread id
and do not match any register seen so far.

Until that exists, treat every frame in a dump as "where this thread happened to be",
and prefer instrumentation that reports from inside the code under suspicion over
inference from a register dump. That is the lesson the sweep investigation paid for:
nine subsystems were cleared by controlled test — all correct answers — while the
premise that the sweep thread was the faulter was never checked.

### Why the faulting thread cannot be identified here, and what follows

`src/monovita/vita_mono_platform.c` supplies `mono_dump_native_crash_info`, which
would log the signal and has a `MonoContext *` for the faulting thread. **It is never
called.** No run's log contains `[monovita] native crash:` — because Mono reaches that
handler through signal delivery, and this platform has none (the reason the whole
preemptive-suspend backend is a set of aborting stubs, weakness 1).

So both routes to "which thread faulted" are closed:

* **From inside the process** — impossible. No signal delivery means no fault handler,
  so the process dies without Mono or the port learning anything.
* **From the dump** — not found. The `THREAD_INFO` status word is a thread-state field
  (checked across six dumps), and only the filename's hex field remains unexplained.

That leaves one workable strategy, and it is the one that has actually produced
results: **instrument each suspect site to report before it faults.** `0021` does this
for the sweep and reported nothing across two runs, which clears that site — a real
finding, and one no register dump could have given.

The untested candidates are therefore the other frames the dumps showed, which were
dismissed as "secondary" on the assumption that the sweep was the faulter — an
assumption now known to be unsupported:

```
main    mono_compile_is_broken <- mini_method_compile      (mini.c:3464)
main    mono_regstate_new      <- mini_method_compile      (mini-codegen.c:2765)
worker  mono_arch_create_specific_trampoline               (tramp-arm.c:487)
worker  mono_arch_get_ftnptr_arg_trampoline                (tramp-arm.c:593)
```

All four are JIT or trampoline emission, all four write to executable memory, and
weakness 1 predicts exactly that region breaking if `sceKernelOpenVMDomain`'s real rule
differs from the documented one. The interpreter run does not clear them: it still
creates trampolines (`get_ftnptr_arg_trampoline` appeared in it), so code emission was
never actually removed — only method compilation was.

That last point matters and was missed at the time: the interpreter was chosen because
"it never emits code", which is not true of trampolines. So the JIT/VM-domain hypothesis
was never tested as cleanly as claimed.

### Ready-to-run: log the JIT sites so the last log line names the crash site

The four undismissed frames are all JIT or trampoline emission. Instrumenting them is
the only route left, because this platform cannot identify a faulting thread (no signal
delivery, so `mono_dump_native_crash_info` never fires; and no dump field flags it).

Two mechanisms were considered. Reading `vita_thread_mark` values back out of the dump's
memory image is the more elegant one and the mark codes exist for it already
(`VITA_THREAD_MARK_JIT_COMPILE`, `..._TRAMPOLINE` in `vita_thread.h`), but it needs
`vita-crash.py` taught to locate the table in a `PT_LOAD` segment. The simpler mechanism
needs no new tooling at all: **log on entry at each site, unbounded, and read the last
line of `launcher.log`.** The run dies in a few seconds, the log is small, and the final
line names where it got to. Crude, decisive, no dump parsing.

The detail that cost a false start, so it does not cost another: `tramp-arm.c` defines
these functions **twice**. The live definitions are at lines **448**
(`mono_arch_create_specific_trampoline`) and **580**
(`mono_arch_get_ftnptr_arg_trampoline`); the pair near line 1032 sit inside the
`#else` of a `DISABLE_JIT` guard and are `g_assert_not_reached ()` stubs. Patching the
wrong pair compiles cleanly and does nothing, which is exactly the sort of silent
no-op this port has been bitten by before.

The third site is `mini_method_compile` (`mini.c`), where the dumps showed
`mono_regstate_new` (`mini-codegen.c:2765`) and `mono_compile_is_broken`
(`mini.c:1037`).

Do this before any further hypothesis about the cause: it converts "one of four frames,
on a thread that may not even be the faulter" into a single name.

**Done, as `patches/mono/0022` — and it is too heavy to be useful as written.** Logging
every entry to all three sites means a synchronous file write per method compilation.
A hardware run reached 1050 compiles and 1524 trampoline emissions, produced 200 KB of
log, and had still not reached the point earlier runs died at, because startup now
grinds. It also never faulted, which proves nothing: the instrumentation changed the
timing so much that a timing-sensitive bug would simply not fire.

Refine it before rerunning, in one of two ways:

* **Trampolines only.** Drop the `mini_method_compile` line -- method compilation is by
  far the highest-volume site and the least suspicious of the three, since the dumps'
  compiler frames (`mono_regstate_new`, `mono_compile_is_broken`) are plausibly just
  where the main thread was parked.
* ~~**Leave the marks for a coredump to carry.**~~ **Tried, and it cannot work here.**
  `vita-crash.py` now does read the marker table (`read_marks`, locating `g_names` via
  the ELF symbol plus the relocation offset), and it correctly finds nothing: a psp2
  coredump does **not** contain the app's BSS. A real dump held 43 `PT_LOAD` segments,
  all 4-8 KiB of stacks and system regions, none covering the table's address. So any
  scheme that expects a dump to carry the port's own globals is dead on this platform,
  and that is worth knowing before someone builds tooling around it. The reader is kept
  because it costs nothing and degrades quietly; it will start working the moment a dump
  does include that memory, and it already proves it does not.

* **The design that does work: mark cheaply, log rarely.** Keep the `vita_thread_mark`
  calls (one int store, invisible in a hot path) and have the *watchdog* thread print
  every thread's name and mark once every couple of seconds. The pieces all exist
  already -- `vita_thread_name_of_pthread`, `vita_thread_mark_of_pthread`, and a watchdog
  that already logs periodically. That gives one log line per interval instead of one per
  method compilation, so it does not distort the timing, and the last line before the
  process dies says what each thread was doing within a couple of seconds of the end.
  Two-second granularity is coarse, but the failure is not a slow drift -- it is
  reproducible within roughly ten seconds of startup.

  **Built, and it works with one bug left.** `vita_thread_snapshot`
  (`src/monovita/vita_thread.c`) formats every marked thread, and the watchdog logs it
  when it changes. The timing is undisturbed -- the run died at the usual point with a
  6342-byte log against a 6283-byte baseline, so marking really is free, unlike the
  logging version. But it produced exactly one line:

  ```
  threads: (unnamed)=compiling a method (JIT)
  ```

  because **`patches/mono/0022` sets marks on entry and never clears them.** Once the
  first thread entered method compilation the snapshot stopped changing, so "log on
  change" logged nothing further. What that line proves is that the plumbing works
  end to end; what it does not show is the state at death, which was the point.

  Only the second fix was applied -- the watchdog now prints each tick -- because
  clearing marks on exit means touching every return path of `mini_method_compile`, and a
  missed one leaves a stale mark and silently recreates this bug. Sticky marks plus an
  unconditional line is weaker but has no such trap.

  **Result, and read the strength of it carefully.** Timing stayed intact (6581-byte log
  against a 6283 baseline, dying at the usual point), and five snapshots appeared:

  ```
  threads: (unnamed)=emitting a trampoline (JIT)
  threads: (unnamed)=compiling a method (JIT)     <- last three, up to death
  ```

  Exactly one thread is ever marked. Since this table is filled by
  `mono_native_thread_set_name`, which the main thread never reaches, "(unnamed)" is
  almost certainly the main thread -- and its last marked activity before the process
  died was method compilation.

  That **mildly corroborates** the JIT, and no more than mildly. Marks are sticky, and
  method compilation is by far the highest-volume instrumented site, so a sticky mark
  lands there by frequency alone. What raises it above coincidence is the independent
  agreement: two of the three main-thread frames seen across dumps
  (`mono_regstate_new`, `mono_compile_is_broken`) are inside `mini_method_compile`, and
  the third (`mono_internal_hash_table_lookup`) is plausibly called from it. Two weak
  signals pointing the same way is worth more than either alone, but it is still not a
  crash site.

  **Made conclusive, and the conclusion is that this test cannot answer the question.**
  The sticky-mark problem was fixed without touching exit paths at all: both functions
  have exactly one call site (`mini.c:4079`, `mini-trampolines.c:1333`), so the mark is
  set immediately before and cleared immediately after, with no path between them that
  can escape. A mark now genuinely means "currently inside".

  Every sample then read the same thing, including the last before death:

  ```
  threads: (unnamed)=compiling a method (JIT)      x4 of 4 samples
  ```

  Which is methodologically sound and **almost uninformative, because of the base
  rate**. Four samples out of four means the main thread is inside
  `mini_method_compile` essentially all of the time during startup -- unsurprising when
  the JIT is compiling thousands of methods -- so observing it there at the moment of
  death barely discriminates between "dies in the JIT" and "dies anywhere at all, and
  the JIT is simply where this thread always is".

  This is worth recording as a method note, not just a result. A measurement can be
  correctly built and still carry no information if the thing it detects is nearly always
  true. To discriminate here, the instrument would have to be something the base rate
  does not swamp: mark a *narrow* window inside code emission (the actual write to
  executable memory, not the whole compile), or count compilations and see whether the
  death always lands on a particular one, or instrument the content hook's texture path
  instead -- `content hook: detour entered` is the last thing the log reports before
  every death, and unlike the JIT it is not a near-permanent state.

The general lesson, which this port has now paid for twice: an instrument heavy enough
to change the behaviour under test is not a measurement. The earlier case was a 20 Hz
managed probe that provoked a suspend race; this is the same mistake in a different
subsystem.

One more observation from the marks-only run, which matters more than the instrumentation
did. The main thread's frame has now been *different in every dump*:
`mono_regstate_new`, `mono_compile_is_broken`, and now
`mono_internal_hash_table_lookup`. A genuine crash site does not wander like that. It is
strong support for the conclusion above -- these frames record where each thread happened
to be, not where the process died -- and it means the four "JIT frames" singled out
earlier were probably never candidates at all.

## Read-ahead under the managed file layer: three attempts, no win

Celeste's load spends a lot of time in `read`. The io accounting added to
`mono_w32file_read` showed, during `LEVELS LOAD`, windows like **1220 reads,
5119 KiB, 3640 ms** -- about 4.2 KiB per read and 3 ms per read. That looks
exactly like per-call overhead dominating, so the obvious move is to read a
larger block once and serve the small reads from it.

It was tried three times. **It never produced a measurable win, and it is not in
the tree.** What each attempt cost is worth recording, because two of the three
failures were avoidable by thinking rather than by deploying.

**Attempt 1 wedged the console.** 64 KiB of buffer *per file handle*, against a C
heap of 24 MiB already sitting at ~15 MiB. Celeste holds many handles open during
a load. This needed no device to predict: the buffer was per-handle and the heap
figure was already in the log.

**Attempt 2 corrupted reads** -- `System.Xml.XmlException: Invalid character in
the given encoding. Line 1, position 1`, which is one file's first bytes arriving
in place of another's. The cache keyed on the **raw fd number**, and *fds are
reused*: file A caches at offset 0, A closes, B opens onto the same fd, a read at
offset 0 "hits", and B receives A's bytes. With hundreds of files opened per load
this was not a rare race; it fired on the first run. Also predictable without
hardware.

**Attempt 3 was correct and pointless.** A close-generation counter (bumped in the
`FileHandle` destructor, compared on every hit test) fixed the aliasing, the load
completed with no exception, and `c-heap 14532K/24576K` confirmed the single
shared 32 KiB buffer was not a memory problem. The load took **72759 ms** against
a four-run baseline of **72477 / 73061 / 73054 / 72540 ms** -- dead centre of the
distribution. No effect.

### Why the instrument could not settle it

The read counts in the log did not move, but *they could not have*: the accounting
counts calls to `mono_w32file_read`, which is the layer **above** the read-ahead.
Read-ahead reduces `pread` syscalls underneath that point. So the log cannot
distinguish "the cache hit and saved syscalls that were not the cost" from "the
cache never hit at all", and this was not chased further because the user's chosen
focus is gameplay frame rate, not load time.

The likely explanation, unverified: .NET's `FileStream` already buffers at 4096
bytes, which is exactly the 4.2 KiB average arriving at `mono_w32file_read`. A
second buffer beneath an existing one only helps if the syscall itself is the
expense -- and at 3 ms for 4 KiB the cost looks like the memory card's own latency
and bandwidth, which no amount of buffering removes.

### The rule this earns

Two of three failures were reasoned-out afterwards from figures **already in the
log** -- the per-handle buffer against a known heap ceiling, and fd reuse against
a known open-file count. A device round trip is ~12 minutes here; reading one's
own instrument first is free. And a baseline must be a *distribution*: "72040 ms"
was quoted as known-good for several turns when it was the fastest of four runs
spanning 72.5-73.1 s, which would have made a 700 ms regression out of noise.

## Frame rate here is a staircase, not a curve

`GXM_INTERNAL_DisplayCallback` calls `sceDisplayWaitVblankStart` when vsync is on,
and Celeste uses the default presentation interval, so it always is. A frame can
therefore only be presented on a vblank boundary: **the only achievable rates are
60/N -- 60, 30, 20, 15, 12 fps.** Every figure this port has ever measured fits
that, which should have been noticed earlier:

| measured | step | implied CPU work per frame |
|---|---|---|
| 51-58 fps (menus) | 60 | <= 16.7 ms |
| 28.7 fps | 30 | 16.7-33.3 ms |
| 19.7 fps (gameplay) | 20 | 33.3-50 ms |
| 15.7 fps (title) | 15 | 50-66.7 ms |

### Why this changes what is worth doing

**Milliseconds only matter when they cross a boundary.** Shaving 5 ms off a 48 ms
frame changes nothing at all -- still above 33.3, still 20 fps. Shaving 1 ms off a
34 ms frame is a 50% frame-rate gain. So "we got 8% faster" is not a result; the
only question is which side of a 16.67 ms multiple the frame lands on.

This retroactively explains why several earlier changes here measured as real
improvements and produced no visible gain: they were real, and they landed inside
the same step.

**And fps is the wrong thing to measure.** It is the output of the staircase, so it
compresses exactly the information needed. The driver now reports the input
instead:

```
GXM: work 35921us/frame -> 60/3 = 20fps step (13081us spare in this step; cut 2588us to reach 60/2 = 30fps)
```

### Where the port actually stands (26 post-load windows, hardware)

Work per frame: min 9.3 ms, p25 19.8, **median 35.9**, p75 46.9, max 260.

The median sits **2.6 ms above the 33.3 ms boundary**. Two distinct regimes:

| regime | draws | scenes | driver | other (game+Mono) | work |
|---|---|---|---|---|---|
| menus/title | 4-5 | 1 | 3.4-23.1 ms | 4.0-17.0 ms | 9.3-35.9 ms |
| gameplay | 23-29 | 5 | 9.2-17.6 ms | 23.6-60.5 ms | 32.8-76.9 ms |
| hitch | 22-29 | 4-5 | 137-147 ms | 54-179 ms | 200-260 ms |

So gameplay sits at the 15-20 fps steps.

### The driver's share was mostly the profiler measuring itself

The first reading of that table said the driver -- the port's own code -- was 27% of a
gameplay frame at a median 11.6 ms across ~24 draws, i.e. ~480 us per draw, "far too
much to be submitting a quad". That conclusion was wrong, and the way it was caught
is the point.

Attributing driver time per entry point (`__func__` at the lock, one bucket per
function) put essentially all of it in one place:

```
SwapBuffers 35600us/f x1, SetRenderTargets 712us/f x5, VerifySampler 502us/f x17,
SetVertexBufferData 441us/f x11, DrawIndexedPrimitives 177us/f x12
```

Subtracting the blocking present wait left ~14.6 ms of apparently real CPU inside
`SwapBuffers`, and the next hypothesis was ready to go: `sceGxmEndScene` blocking on
GPU backpressure, which would have meant the GPU was the bottleneck and the fix was
to cut render passes. Instead of testing that by cutting passes, the inside of
`SwapBuffers` was sub-bucketed first -- including a bucket for the profile report
itself:

```
SwapBuffers 9267us/f x1, ~profreport 5020us/f x0, ~EndScene 168us/f x1,
VerifySampler 110us/f x3, DrawIndexedPrimitives 40us/f x3
```

**`~profreport` is 5-26 ms per frame.** `~EndScene` is 0.17-1.3 ms. The driver's
"cost" was the profile's own `FNA3D_LogInfo` calls -- each an sceIoOpen / sceIoWrite /
sceIoClose against the memory card -- charged to `SwapBuffers` because that is where
they happen.

Two consequences, one of them shipping:

1. **The report had no gate.** It ran for every player, so every run paid 5-26 ms of
   log I/O concentrated in the single frame that closes each one-second window: a
   dropped frame every second. It is now behind `profile.txt`, and the off-path
   closes the window without writing.
2. **Every driver measurement taken before this was inflated**, including the
   "27% / 480 us per draw" figure above and the earlier decomposition that summed
   game+Mono+GPU+driver to ~50 ms. The driver's genuine per-frame CPU looks like
   1-3 ms once its own logging is removed, but that needs re-measuring rather than
   arithmetic on numbers now known to be contaminated.

The general lesson is the same one this port keeps relearning in new costumes, and
it is worth stating as a rule: **an instrument that runs inside the region it
measures must measure itself, or it will hand you a mechanism that does not exist.**
The `finish 0us x0` episode was a counter that read zero because nothing wrote it;
this was a counter that read high because the reporter was billed to the subject.
Both produced a confident and wrong attribution.

### Things that were measured and are NOT the problem

* **Vertex upload: ~0.4 ms/frame** (90 KiB in 11 calls). `profUploadUs` had been
  declared and zeroed for a long time with *nothing ever incrementing it*, so this
  was unmeasured rather than small -- the same class of mistake as the `finish 0us`
  episode. It is now wired to the real copy sites, and it is genuinely small.
* **Mono's JIT optimisation flags.** The embedding default (`DEFAULT_OPTIMIZATIONS`)
  already includes `inline`, `loop`, `intrins`, `float32`, `simd`, `cmov` and
  `alias-analysis`; `mono_parse_default_optimizations` is what `mono_jit_init` uses,
  so an embedder is not getting a weaker set than the `mono` CLI. Checked, not
  assumed. What is *not* in it: `abcrem`, `sched`, `leaf` (all safe) and `unsafe`
  (not). Those are now selectable at runtime through `jit-opt.txt`.
* **Mono's sampling profiler, during gameplay.** It reports `no samples` for the
  entire play session: `mono_threads_state_poll` only runs when a suspend is
  pending, and steady-state play has none. The 73 samples/10 s seen earlier were
  load-phase GC traffic. Managed hot-method ranking needs a different trigger, so
  the Update/Draw split is derived from driver-side timestamps instead -- every
  draw call arrives during the game's Draw, so present-to-first-draw is Update.

## A frozen log is not evidence of a frozen program

A run stopped producing output about 30 seconds in. Both vitacompanion ports kept
answering, the log stayed at 14381 bytes across repeated fetches 15 minutes apart,
and **no coredump was written**. The last three lines were the audio mixer starting,
a sampler report, and a Mono warning about a prematurely finalized thread. The
watchdog's own `threads:` line had appeared 9 times and then stopped.

The obvious reading is "the process wedged". But `log_raw` -- the only thing that
writes the log -- used to do this:

```c
SceUID fd = sceIoOpen (LAUNCHER_LOG, ... | SCE_O_APPEND, 0777);
if (fd < 0)
        return;                 /* silently */
```

So a failure to *open the log* and a failure of the *program* produce the identical
observable: the file stops growing. With hundreds of files opened during a load,
running out of descriptors is not a remote possibility. The diagnosis could not be
made from the available evidence, and stating it as a hang would have been a guess
dressed as a finding.

`log_raw` now counts dropped lines and reports the count on the first line that
gets through, so a gap in the log says which of the two it was.

### What the frozen log did show

Two facts survive regardless, from the last lines that were written:

* The final `threads:` snapshot was `(unnamed)=decoding a texture (content hook)`.
* The final `mem:` line ended `free USER_RW 83968K CDRAM 0K` -- **CDRAM completely
  exhausted**, with 98304K held by the driver and 22552K of that in texture slabs.

CDRAM exhaustion during texture decoding is worth chasing on its own, and it fits
the separate observation that post-load texture creation costs about 36 ms per
texture (`create 108ms (3 textures)` in a gameplay window), producing 200-260 ms
frames. Whether it is also what stopped this particular run is exactly the question
the drop counter was added to answer, and it has not been answered yet.

### The watchdog gap found while reading this

`vita_thread_force_fault` is armed by two watchers in `src/launcher/main.c`, and both
are written as:

```c
if (pv != lastProgress) { ... }
else if (pv != 0) { progressStalls += 1; ... }
```

The `!= 0` guard means **a counter that never starts never arms the watchdog**. A
stall before the state probe's first tick is therefore invisible to the exact
mechanism built to capture it. That did not cause this incident -- the watchdog had
already logged 9 times, so its counters were live -- but it is a hole in the safety
net and is recorded here rather than fixed blind.

## The port's own logging cost 8.5 seconds of a 72-second load

`log_raw` in `src/launcher/main.c` wrote every log line as
`sceIoOpen` + three `sceIoWrite` calls + `sceIoClose`, against the memory card. The
port logs heavily during startup. Collapsing the three writes into one assembled
buffer, gating the GXM profile report behind `profile.txt`, and halving its cadence
took `DONE LOADING` from a four-run band of **72477 / 73061 / 73054 / 72540 ms** to
**64038 ms** -- about **8.5 seconds, 12%**.

This is worth putting next to the read-ahead entry above, because the two were
chased in the same session:

| attempt | target | device round trips | result |
|---|---|---|---|
| read-ahead under `mono_w32file_read` | the game's file reads | 3 (one wedge, one corruption) | **nothing**, within the baseline band |
| one `sceIoWrite` per log line | the port's own writes | 0 (found while reading the profiler) | **-8.5 s** |

The load was slow partly because of the instrument watching it. Nothing in the
read-ahead work was wrong in principle -- the reads really are ~3 ms for ~4 KiB --
but the measurable win was sitting in the port's own diagnostic path the whole time,
and it was found by asking what the *profiler* costs rather than what the *game*
costs.

### The same fix, in the frame loop

The GXM profile report was several `FNA3D_LogInfo` calls per one-second window, each
an open/write/close, all inside `SwapBuffers`. Charged to its own bucket it came to
**5-26 ms per frame**, concentrated in the single frame that closed each window --
a dropped frame every second, **with no gate, for every player**. After gating it
behind `profile.txt`, folding five report lines into two, moving to a two-second
window and the single-write change, the same bucket reads **~900 us**: a 6-29x
reduction.

The frame numbers moved accordingly. Gameplay work per frame now straddles the
33.3 ms vsync boundary instead of sitting well above it:

```
work 33003us/frame -> 60/2 = 30fps step (331us spare)
work 32412us/frame -> 60/2 = 30fps step (922us spare)
work 33758us/frame -> 60/3 = 20fps step (cut 424us for 60/2 = 30fps)
work 44265us/frame -> 60/3 = 20fps step (cut 10931us for 60/2 = 30fps)
```

Some gameplay windows now reach the 30 fps step, and one missed it by **424
microseconds**. That is the staircase argument made concrete: the remaining work is
not "make it faster in general", it is "find 1-11 ms so the 20 fps windows stop
being 20 fps".

## Patching game code for performance: what works, and why MonoMod is not the tool

The question asked was whether game code could be patched -- "maybe with something
like MonoMod" -- for performance. Short answer: **patching works, is already in use,
and just produced a real frame-rate gain. MonoMod itself is the wrong instrument
here.**

### MonoMod does not fit this port

MonoMod either rewrites assemblies ahead of time or installs runtime detours via
`MonoMod.RuntimeDetour`, and the runtime path needs reflection-emit and dynamic
methods -- i.e. another writer into JIT memory. This port is unusually hostile to
that: `sceKernelOpenVMDomain` has exactly one owner thread on hardware, only that
thread may write executable memory, and the port already carries a code-write lock
with takeover and leak detection to manage that single privilege. Adding a general
detour library on top is a large amount of new machinery aimed at a problem the port
already solves in eight bytes.

`install_content_hook` writes an absolute jump over a method's prologue:

```
ldr pc, [pc, #-4]   ; 04 F0 1F E5   (or DF F8 00 F0 in Thumb)
<target address>
```

That is the whole mechanism. It already replaces `Celeste.RunLengthEncoding.Decode`
and `Monocle.VirtualTexture.Reload`.

### The constraint that decides what can be patched

The port may not reference `Celeste.exe` or `FNA.dll`. A *replacement* method's
signature therefore cannot name a game type. `FastRle.Decode (byte[] -> string)` was
possible because it is BCL types only. `BloomRenderer.Apply (VirtualRenderTarget,
Scene)` cannot be replaced that way -- the substitute would have to name two game
types, or reach every field through per-call reflection, which for a per-frame method
costs more than it saves.

**A no-op has no signature problem at all.** It never touches its arguments, so there
is nothing to type. For a `void` method, `bx lr` in the prologue is ABI-safe for any
argument list: the caller sets up and cleans up, and there is no return value to
produce. Two bytes in Thumb, four in ARM.

That turns "cut this effect" into a two-instruction patch, which is exactly the trade
this port was authorised to make -- cutting effects is acceptable if it buys frame
rate. It is now `cut-effects.txt`.

### Measured: cutting these passes changed nothing

`Celeste.BloomRenderer.Apply` is a two-pass 9-tap gaussian blur plus a
`Strength`-times additive redraw. No-oping it:

| configuration | n | min | median | windows <= 30 fps step |
|---|---|---|---|---|
| A: profiler self-billing, no cutting | 11 | 32783 us | **46949 us** | 1/11 |
| B: profiler fixed, **no cutting** | 10 | 25277 us | **32412 us** | 7/10 |
| C: profiler fixed, bloom cut | 10 | 24996 us | 31738 us | 7/10 |
| D: profiler fixed, bloom + displacement | 11 | 25943 us | 33094 us | 6/11 |

**Cutting the passes bought nothing.** A to B -- fixing the profiler -- is the whole
improvement. B to C to D is flat inside run-to-run noise.

### The wrong control, made twice in one session

The first write-up of this said bloom cutting moved gameplay from 2 of 5 windows at the
30 fps step to 5 of 8, and called it a real gain. That comparison used run **A** as the
no-cut arm: the run whose profiler was still charging itself 5-26 ms per frame. Against
the correct control -- run B, same build, `cut-effects.txt` absent -- the difference
disappears.

This is the *same mistake* as the one documented two sections above, committed within
the hour, against data that was already in hand. The rule that was written down there
("an instrument that runs inside the region it measures must measure itself") is not
sufficient on its own; the operational form is narrower and worth stating separately:

**A control arm must differ from the test arm in exactly one thing. If the build
changed, the old run is not a control.**

The `cut-effects` mechanism is kept: it works, it is the honest answer to whether game
code can be patched for performance, and it costs nothing when the marker is absent.
These two passes are simply not where the remaining milliseconds are.

### What this says about the managed side generally

The driver-side phase split (present-to-first-draw is the game's Update, the rest is
Draw) puts Draw at 28-36 ms and Update at 18-35 ms of a gameplay frame. Update is
Celeste's entity and physics logic spread over hundreds of methods -- the worst
possible shape for detour-based optimisation, because there is no single hot method to
replace. Draw is where the passes are, and passes can be cut wholesale.

So the productive direction is **cutting whole passes, not optimising managed
methods** -- and note that Mono's sampling profiler cannot help find hot methods here
anyway: it reports `no samples` for the whole gameplay session, because
`mono_threads_state_poll` only runs when a suspend is pending and steady-state play
has none.

### A bug in the first version of this, kept as a note

The displacement entry was written as `DisplacementRenderer.Render(Scene)`. That
method does not exist -- the class has `BeforeRender(Scene)`, and the `Render()` found
by eye belongs to the nested `Burst` class. The patcher logged
`Celeste.DisplacementRenderer.Render/1 not found; left alone` and carried on, which is
the right failure mode, but it is still a silently skipped optimisation. Method names
taken from a decompilation need their arity and declaring class checked, not just
their name.

## The freeze, finally named: an unreleased code-write lock in IMT trampoline construction

Two runs this session stopped producing output partway in. The first was called a hang
on the evidence that the log stopped, which -- as recorded above -- is not evidence of
anything, because a failure of the log looks identical from outside. The second one
settled it, because by then the log counted its own dropped lines:

```
=== dropped log lines: 0
```

The log never failed to open. The program really did stop. And a coredump written
**151 seconds** before it was looked for named the site exactly:

```
--- thread 0x40010003 [CVSM00001]
    pc : sceKernelDelayThread
    lr : vita_thread_gc_safe_code_lock <- src/monovita/vita_thread.c:932
      write_lock <- src/monovita/vita_codeman.c:169 <- vita_codeman_begin_write <- :646
      mono_arch_build_imt_trampoline <- ext/mono/mono/mini/mini-arm.c:6968
      initialize_imt_slot / build_imt_slots <- ext/mono/mono/metadata/object.c:1644
```

The main thread is inside Mono building an **interface method table trampoline**, which
is a JIT code write, so it calls `vita_codeman_begin_write` and then polls
`vita_codeman_try_write_lock` in a `sceKernelDelayThread` loop -- forever. This is the
second code-write-lock leak path that was already an open question; it now has a
reproducer shape (interface dispatch on a type whose IMT slot is built during
gameplay) and a stack.

### Why the safety net was silent both times

```
--- thread 0x4001010b [cv_watchdog]
    lr : mono_jit_info_table_find_internal <- ext/mono/mono/metadata/jit-info.c:295
```

**The watchdog calls into Mono.** `mono_jit_info_table_find` takes Mono's own locks, so
the thread whose entire purpose is to notice a Mono deadlock is blocked by it. That is
why both freezes produced no `threads:` line, no stall message and no deliberate fault
-- the detector deadlocks alongside the subject.

This is a design rule, not a bug to patch narrowly: **a watchdog must not acquire any
lock reachable from the code it watches.**

The offending call was found and fixed: `vita_prof_report` in `src/monovita/vita_prof.c`
resolved each sampled IP through `mono_jit_info_table_find` + `mono_method_full_name`,
and the launcher's watchdog calls that report every 10 s while profiling. Symbolisation
is now **off by default** behind `prof-symbols.txt`; the report prints raw IPs, which
still carry the useful part (which addresses are hot and how concentrated) and cannot
block.

Note what is *not* claimed here: raw IPs cannot be resolved offline either, because
JIT-generated code is not in the ELF -- that is precisely why the original code asked
Mono. So this trades method names for a watchdog that survives, rather than getting
both. Names remain available by creating the marker, which is reasonable when the
runtime is known healthy and unreasonable while hunting a deadlock.

### And the diagnostic that should have caught it had never once run

`vita_codeman_write_state` reports depth, waiter count and owner, and the watchdog
logged it only every 15 ticks (30 s) *and* only when already contended. Across every
run in this project it printed **zero times**. By the moment contention became
permanent the watchdog was itself stuck, so the owner was never recorded. It is now
sampled every tick, which costs one line per two seconds while contended and nothing
otherwise.

Three separate instruments failed here in three different ways, and it is worth
listing them together because the pattern is the point:

| instrument | failure |
|---|---|
| `profUploadUs` | declared and zeroed, never incremented -- read zero, meaning "unmeasured" |
| GXM profile report | ran inside the region it measured -- read high, and invented a mechanism |
| `code-write bracket` | sampled too rarely and only when already broken -- never ran at all |

## A noise floor, and three optimisations that did not clear it

Everything tried against gameplay frame cost this session, scored the same way --
gameplay windows only (5 scenes, >=20 draws), work per frame, against the *same build*
with the switch absent:

| configuration | load | n | min | median | windows <= 30 fps step |
|---|---|---|---|---|---|
| A: profiler still charging itself | 74492 ms | 11 | 32783 us | **46949 us** | 1/11 |
| B: **control** -- profiler fixed, all defaults | 64038 ms | 10 | 25277 us | **32412 us** | 7/10 |
| C: + `cut-effects=bloom` | 63572 ms | 10 | 24996 us | 31738 us | 7/10 |
| D: + `cut-effects=bloom,displacement` | 63791 ms | 11 | 25943 us | 33094 us | 6/11 |
| E: + `jit-opt=abcrem` | 63216 ms | 20 | 25522 us | 34876 us | 8/20 |

**The medians of three effectively-equivalent configurations span 1.4 ms.** That is the
noise floor of this measurement, and it is the most useful number in the table: any
single-run difference smaller than about 1.5 ms of median work is not a result. This
project has repeatedly drawn conclusions from differences well inside it.

Against that floor:

* **Cutting bloom and displacement: no effect.** The passes work (the patch is verified
  by its own log line) and they are simply not the bottleneck.
* **`abcrem`: no effect, possibly negative.** Mono's array-bounds-check removal needs SSA
  to prove a check redundant, and Celeste's hot path evidently does not give it many
  opportunities. Note E has twice the sample count, so it covers more of the level and
  its median is not strictly comparable to B's -- but nothing in it suggests a gain.
* **Only A -> B moved anything**, and that was removing the measurement's own cost.

All three switches are kept, because a negative result that is cheap to re-run is worth
more than a deleted branch, and `cut-effects` in particular is the demonstration that
game code *can* be patched for performance under this port's constraints. The markers are
off by default and absent from the device.

### What this leaves

The remaining spread is the target, not the median: the worst gameplay windows are
36-62 ms (the 20 and 15 fps steps) while the best are 25 ms (comfortably 30 fps). A
median already below 33.3 ms with a tail reaching 62 ms is a *consistency* problem, and
the known candidate is texture creation during play -- `create 108ms (3 textures)`, about
36 ms each, with `free CDRAM 0K` forcing allocation into RAM slabs. Chasing the tail is
worth more than shaving the median.

## The safepoint sampler is useless as a profiler and accidentally excellent as a freeze alarm

After gating symbolisation off, a verification run reported `no samples` ten times out of
ten. That looked like a broken sampler -- earlier runs had reported 41 and 72 samples per
10 s -- so the obvious reading was "the edit broke it". It did not. Checking every run
collected this session:

| run | outcome | reports with samples | reports with none |
|---|---|---|---|
| gameplay-A | **froze** | 1 | 3 |
| hang2 | **froze** | 1 | 7 |
| baseline, final, cut, owner, abcrem, verify | all healthy | **0** | 71 |

**Every sample this project has ever collected came from a run that was in the process of
wedging.** Six healthy runs produced nothing across 71 reports.

The mechanism was already known -- `vita_prof_tick` hangs off `mono_threads_state_poll`,
which only executes when a suspend is pending, and the JIT's inline check otherwise falls
through -- but the consequence was not drawn. A healthy gameplay frame never suspends, so
the sampler is silent. A run with a thread stuck in `vita_thread_gc_safe_code_lock` drives
everything else through safepoints repeatedly, so the sampler wakes up.

Two things follow.

**As a profiler it is finished.** It cannot rank managed methods during gameplay, which is
the only thing it was wanted for, and no amount of fixing symbolisation changes that. Any
future attempt at managed hot-method ranking needs a different trigger entirely -- a timer
thread that suspends and walks the target, which is a much larger and riskier piece of work
on this platform.

**As a liveness signal it is free and already deployed.** A non-zero sample count means
threads are being forced through safepoints, which on this port has meant the code-write
lock is contended. That is a cheaper early warning than waiting for a 90-second heartbeat
timeout or a coredump, and it is one grep:

```
prof: last 10s -- N samples      # N > 0 on this port has so far meant: about to wedge
```

**And the raw-IP path remains untested.** It only executes when there are samples, which so
far means only during a freeze. Stated plainly rather than assumed working: the next freeze
will exercise it, and that is also the run where its addresses will be worth reading.

## The gameplay tail is texture allocation, and it is 150x slower after loading

The median gameplay frame now sits below the 33.3 ms vsync boundary, so what is left is
not the median but the **spread**: the best gameplay windows are 25 ms of work and the
worst are 62 ms, with occasional 200-260 ms frames. A frame budget with that shape is a
consistency problem, and chasing the tail is worth more than shaving the middle.

The suspect was texture creation during play -- `create 109ms (3 textures)`, about 36 ms
each -- and the zero-fill inside `create` is separately instrumented and is not it. Two
paths in `GXM_SubAlloc` enter the kernel: a **direct memblock** when the request is large
enough to own one, and **`slab_new`** when no existing slab has room. Both end in
`sceKernelAllocMemBlock` plus a GPU mapping. Rather than pick the likelier one, both were
counted:

| phase | direct memblock | per call | new slab | per call |
|---|---|---|---|---|
| loading | 130903 us x18 | 7.3 ms | 50589 us x105 | **0.48 ms** |
| gameplay hitch | 35919 us x1 | 35.9 ms | 69346 us x1 | **69.3 ms** |
| gameplay hitch | 48608 us x2 | 24.3 ms | 74788 us x1 | **74.8 ms** |

**The same `slab_new` call costs 0.48 ms during loading and 69-75 ms during gameplay** --
about 150x, on identical code. And the arithmetic closes: `35919 + 69346 = 105 ms` against
a reported `create 109ms` in the same window, so the hitch *is* the allocation, not the
copy, the swizzle or the zero-fill.

### What changed between the two phases

The watchdog reports `free USER_RW 38912K CDRAM 0K` by then: **CDRAM is completely
exhausted.** Texture allocation tries CDRAM first and falls back to main RAM, so every
post-load allocation plausibly pays a slow *failing* CDRAM request before succeeding
elsewhere.

Plausibly -- and **wrong**. Failed attempts were counted separately, and the hitch windows
say:

```
hitch:  direct memblock 35980us x1,  new slab 71878us x1,  FAILED attempts 0us x0
hitch:  direct memblock 49976us x2,  new slab 76450us x1,  FAILED attempts 0us x0
load:   direct memblock 131280us x17, new slab 46738us x11, FAILED attempts 2900us x95
```

**No failing CDRAM request is involved in a hitch at all.** During loading, failures were
cheap (2900 us over 95 of them, ~30 us each -- the kernel refuses a doomed request fast),
and *successes* were 7.7 ms per direct memblock and 4.2 ms per slab. In a gameplay hitch
the failure count is zero and a single **successful** allocation costs 36 ms (direct) or
72-76 ms (slab).

So the same successful `sceKernelAllocMemBlock` + GPU mapping is 10-17x slower later in the
run, and the reason is visible one line away in the watchdog output:

```
free USER_RW 7168K CDRAM 0K
```

**Both pools are nearly exhausted** -- CDRAM at zero and main RAM down to 7 MiB free, from
84 MiB earlier in the same run. Allocating from a nearly-full, fragmented partition is
where the time goes. The hitch is a *symptom of memory exhaustion*, not of a wrong pool
preference.

### What that means for the fix

* **Skipping doomed CDRAM calls: pointless.** That was the plan an hour ago. Failures cost
  effectively nothing; the measurement killed the idea before any code was written.
* **Pre-warming the slab pool during loading** is the fix the data supports: the same bytes
  get allocated, just while the partition is still roomy and cheap, so gameplay never
  enters the kernel. Footprint-neutral by construction.
* **Reducing total texture residency** is the root cause (905 live textures, 93 MB of pixel
  data; `defer-ending-art.txt` already saves ~20 MB) and the only thing that addresses *why*
  the partition is full.

**Not implemented, deliberately.** With `USER_RW` at 7 MiB free, changes to allocation
timing and layout on this port have historically produced OOM deaths and unexplained hangs,
and this was reached at the end of a long session. The measurement is the deliverable here;
the change wants its own session with a memory trace either side of it.

### A constraint on whichever fix lands: CDRAM-first is load-bearing

The obvious-looking fix -- stop preferring CDRAM -- would undo a change that was made for
a measured reason. Celeste's two biggest atlases (`Gameplay0`, `Gui0`) are 4096x4096 DXT5
at exactly 16 MiB each, main RAM is the contended partition (C heap, managed heap and
driver all share it), and CDRAM sat at ~98 MiB largely unused. Allocating textures from
main RAM was spending the scarce pool to protect the abundant one, and hardware runs died
with `out of memory allocating a 4096x4096 texture` while CDRAM was idle. The fallback to
main RAM exists only because total atlas residency can exceed CDRAM.

This matters even though the failing-attempt theory turned out to be wrong: CDRAM reaching
zero is what pushes every later allocation into the contended partition, so a future fix
will be tempted to change the preference. It should not. The preference is why the port
stopped dying with `out of memory allocating a 4096x4096 texture`; the problem is that
total residency exceeds CDRAM, and the answer is fewer or smaller resident textures, or
allocating them earlier -- not sending them back to the pool that was already full.

## Pre-warming the slab pool: works, and does not help, because there is nothing spare

The tail measurement said a successful 4 MiB slab allocation costs ~4 ms during loading and
72-76 ms during gameplay, so the obvious move is to reserve the slab while it is cheap. That
was implemented behind `prewarm-slabs.txt`, fired when the loading overlay ends, and the
argument for trying it did not depend on the reservation being fast: **a 72 ms stall on the
loading screen is invisible and the same stall in a gameplay frame is a hitch, so moving it
is the entire benefit even if it costs the same.**

It reserved what it was asked for, cheaply, without running the partition out:

```
GXM: prewarm -- asked 2 slab(s), made 2, took 19017us   (9.5 ms each)
```

And the hitches did not move at all:

```
post-load:  direct memblock 34257us x1, new slab 70016us x1, FAILED attempts 0us x0
post-load:  direct memblock 51348us x2, new slab 75011us x1, FAILED attempts 0us x0
```

### Why, and why it is not a tuning problem

`free USER_RW 4096K CDRAM 0K`. **Main RAM is down to 4 MiB free by the time gameplay starts.**
The two 4 MiB slabs reserved at overlay-end were consumed by the loading that continues after
the overlay stops drawing, and the obvious response -- reserve more -- has nowhere to reserve
from. Raising the count would simply move the failure from "hitch" to "out of memory", which
this port has died of before.

So the tail is not an allocation-*timing* problem that pre-warming can shift. It is a
consequence of **total residency**: 905 live textures and 93 MB of pixel data, against a
CDRAM pool at zero and a main-RAM partition at 4 MiB. Any allocation that happens after that
point is expensive no matter when it is scheduled, because there is no cheap memory left to
allocate from.

The switch is kept (it is opt-in, it does what it says, and it would be the right lever if
residency ever came down), and this is the fourth thing measured and rejected on frame cost
this session -- after bloom cutting, displacement cutting, and JIT `abcrem`. The list of
things that did *not* work is now considerably more useful than the list that did, because
each one removes a plausible-sounding direction that would otherwise get retried.

### What the tail actually needs

Lower texture residency, not smarter allocation. Concretely, in rough order of expected
return: unload atlases the current level cannot reference; drop the load-time-only surfaces
once loading finishes; and downsample the largest atlases at load time (the port may not ship
modified assets, but it may decide what to keep in memory). None of these are attempted here
-- they are recorded so the next session starts from residency rather than re-deriving the
allocator conclusion.

## A log line costs 18-45 ms, and that was 24% of the load and all of the stutter

A player reported the splash screen running at "basically 60 with pretty bad stutters",
eyeballed at **every ~0.7 seconds**, with 20-30 fps on the mountain and ~20 in a level.
The periodicity was the useful part: almost nothing in a game loop is periodic on that
scale, but this port's logging is.

`log_raw` was one `sceIoOpen` + write + `sceIoClose` per line against the memory card. It
now measures itself:

```
log cost: 83 lines, 3170729us total, 38201us per line
log cost: 84 lines, 1519189us total, 18085us per line
```

**18-45 ms per line -- one to two whole frames at 60 fps.** The port was written as though
logging were free.

### What was actually stuttering

The GXM frame trace. It describes every scene and every draw of one frame (~40 lines for a
gameplay frame) and fired on `frameIndex % 120` -- **every 2 s at 60 fps** -- with no gate
at all, in every build a player would run. Forty lines at ~25 ms is roughly **a second of
stall inside a single frame**, on a fixed sub-second-to-2-second cadence.

That is the third ungated expensive diagnostic found in one day, after the GXM profile
report (5-26 ms/frame) and the watchdog/mixer status lines (2 s and 1 s cadences). Three
instances of one root assumption, not three bugs.

### Load time, step by step

| change | load | delta |
|---|---|---|
| original | 72500 ms | -- |
| one `sceIoWrite` per line, profile report gated | 64027 ms | **-8.5 s** |
| GXM frame trace gated behind `gxm-trace.txt` | 62153 ms | **-1.9 s** |
| buffered output, bounded in time | 55469 ms | **-6.7 s** |
| `vita_munmap` aggregated (185 lines -> 6) | 55172 ms | -0.3 s (noise) |

**72.5 s -> 55.2 s, 24%, none of it in the game.** For contrast, three device round trips
earlier the same day went into read-ahead beneath `mono_w32file_read` -- the game's own file
reads -- and produced nothing measurable.

### Bytes are free; the open/close pair is not

That last row is the instructive one. Once output is buffered, cost is per **flush**, not
per line: deleting 179 lines removed ~16 KiB of buffered text, about four flushes, ~0.15 s.
So further log-volume reduction is not worth pursuing for load time, and the aggregation is
kept only because it makes the log readable and adds a running total that was not visible
before (`23284 KiB returned so far`).

### What buffering trades, and how it bit

A hard crash loses whatever is still buffered, and this port's open bugs are a fault and a
freeze. The first fault after buffering landed **swallowed the log tail**, which is the part
that says what happened. So the buffer is bounded in time (500 ms) as well as size (4 KiB),
the watchdog flushes every tick, and anything about to deliberately fault flushes first.
The lock is held only to copy bytes, never across a 25 ms write -- a stall inside the logger
is how a diagnostic channel becomes the bug.

An earlier draft of the time bound decided whether a line was already buffered by reading
`g_log_len` outside the lock, which would have duplicated lines. Replaced with an explicit
flag, and checked rather than assumed: a duplicate scan found 148 consecutive duplicates,
all of them the same `vita_munmap` message, which genuinely repeats. The first comparison
against an older log was confounded (1510 lines with tracing on against 382 with it off),
so the check that settled it looked at *which* lines duplicated, not the rate.

### `vita_munmap`, and the emulator lying again

That message was **185 of 366 load-time lines, 51%**. Its comment justified logging
unconditionally: *"Rare enough to log unconditionally: a 55-second emulator run under load
freed none at all."* On hardware it fires 185 times in one load. That is the same
emulator-is-more-permissive pattern as CDRAM granularity, VM-domain ownership and thread
priorities -- here disguised as **a hot path looking cold**.

It was aggregated rather than silenced, because a coredump taken the same day again had a
thread inside `sweep_block_for_size` and this line is what correlates a free with an SGen
sweep fault. First four blocks log individually; then every 64th, with running totals.

## The port's top bug is now Mono's vtable/trampoline path, and it looks like corruption

Two hardware failures in one day, in the same subsystem, with different signatures.

**A freeze**, caught by coredump:

```
thread [CVSM00001]  pc sceKernelDelayThread
    lr vita_thread_gc_safe_code_lock <- write_lock <- vita_codeman_begin_write
       <- mono_arch_build_imt_trampoline <- initialize_imt_slot <- build_imt_slots
```

**A fault**, caught by coredump the same day:

```
thread [CVSM00001]  pc pte_osTlsGetValue   lr __getreent_for_thread
    r0=0x81b326c0 r3=0xb4e49f97 r4=0x8ccd89a5
    (scanned frames, heuristic: mono_domain_get, mono_class_setup_vtable,
     mono_class_get_vtable_entry, mono_vcall_trampoline)
```

Interface-method-table construction in the first, vtable setup in the second. Both are
virtual/interface dispatch being built at runtime.

### What the second dump actually proves

`pte_osTlsGetValue` disassembles to a walk of a singly-linked TLS list:

```
r0 = vitasdk_get_tls_data (0)        ; head
loop:  r0 = [r0 + 0]                 ; next
       if (r0 == 0) return NULL
       if ([r0 + 4] == key) return [r0 + 8]
```

`mov r4, r0` at entry copies the **incoming key argument** into r4, and the dump has
`r4 = 0x8ccd89a5`. A pthread TLS key is a small integer; this is garbage. So the caller
passed a corrupt key, which makes this **memory corruption surfacing in a TLS lookup**, not
a fault in the TLS layer itself.

Two hypotheses that this rules out, cheaply and before any device time was spent on them:

* **TLS key exhaustion.** `PTHREAD_KEYS_MAX` is 128 on this SDK and Mono declares five
  (`mono_tls_key_thread`, `_jit_tls`, `_domain`, `_sgen_thread_info`, `_lmf_addr`).
* **A Vita-specific TLS bug.** The function is a plain list walk; with a sane key and an
  intact list it cannot fault.

### A methodological note on reading these dumps

`scripts/vita-crash.py` prints pc and lr, which come from the thread's saved registers and
are **reliable**, followed by a *stack scan* of "return-address candidates". Those candidates
are a heuristic: plausible code addresses found on the stack, in no guaranteed call order,
and some are stale. The earlier freeze was diagnosed largely from scanned frames, which was
justified there because the entire chain was one coherent code path. Here the scanned frames
(`mono_class_setup_vtable`, `mono_vcall_trampoline`) are consistent with the freeze's
subsystem and with each other, but they are corroboration, not proof. The proof of corruption
is the garbage key in r4.

### What to do next, and why it is not done here

The corruption hypothesis is testable with a switch this port already has: **`gc-verify.txt`**
turns on SGen self-verification, which is the standard way to catch a heap being scribbled on.
That is one run. Beyond it, logging the class name at entry to `mono_class_setup_vtable`
would say whether one specific type triggers this.

Neither is attempted in this session because the device is running a build the player is
testing for stutter, and restarting it would discard that test. Recorded so the next session
starts from `gc-verify.txt` rather than re-deriving the dump.

This bug now outranks frame rate. A median gameplay frame of 32.4 ms against a 33.3 ms
boundary is worth chasing, but a crash and a freeze in the dispatch path are worth more.

## Audio skipping: the audio thread was doing file I/O on a 21 ms deadline

A player described the audio as crackling, and this port's first answer was **wrong**. The
mixer's accounting showed clipping -- 18 windows, up to 1618 samples at once, excursion to
60% over full scale -- so a soft limiter went in and the report said "fixed". The player's
correction is the whole entry:

> when i say crackles i mean it's actually like skipping. not that theres too much gain.
> it crackles less when less is happening. if i stand still it's fine, when i start moving
> it crackles. it gets reaallly bad at the last section of the first level

Skipping that tracks scene activity is starvation, not distortion. The clipping was real and
incidental; the loudness of the mix had nothing to do with the gaps.

### The mechanism, which the port introduced itself

`FV_LOG` is called from `mix_thread`. The mixer's grain is 1024 frames at 48 kHz --
**21.3 ms** -- and a log line on this hardware costs **18-45 ms**. One line from the mix
thread therefore misses the output deadline and the hardware runs dry.

And the mixer's lines fire *when the mix is loud* (clipping, limiting), so the skipping
tracks exactly what the player described: quiet is fine, movement is bad, a busy screen is
worst. The soft limiter added that same day made it no better -- it introduced another
condition on which the mixer logs.

Buffering, added the same day for load time, had also changed the shape of the problem
without fixing it: before, every mixer line was a 25 ms write; after, a mixer line could
trigger a 4 KiB flush. Either way the audio thread was doing file I/O on a 21 ms deadline.

**Fix:** a caller at realtime priority (the mixer runs at 96, the game thread at 159, lower
being higher here) may append to the log buffer but may never flush, and a line that does
not fit is **dropped and counted**. Audio continuity beats a status line.

### The counter that made this hard to see

`g_underruns` reported **zero** for an entire session of audible skipping, and that zero was
quoted back to the player as evidence that starvation was not the problem. It counts a
*voice* running out of source data. It says nothing about the *output* missing its deadline,
which is the failure that is audible. "Zero underruns" never meant "no gaps"; it meant this
was never measured.

That is the fourth instrument in this port to read zero or wrong, each for a different
reason, and the list is worth keeping together because the pattern is the lesson:

| instrument | how it lied |
|---|---|
| `profUploadUs` | declared and zeroed; nothing ever incremented it |
| GXM profile report | ran inside the region it measured, and was billed to it |
| `code-write` waiters | non-atomic `+= 1` / `-= 1` from many threads; drifted to **-1** |
| mixer `g_underruns` | measured voice starvation, never output starvation |

A real counter now exists: an iteration taking more than 1.5 grains is a missed output
deadline, reported ahead of clipping (`N LATE BLOCK(S) ... the output ran dry`) with its
worst case in milliseconds, because that is the number that says whether the cause is I/O or
scheduling.

### Still open on audio, and one guess retracted

The limiter is kept -- 60% over full scale into a hard clamp is a genuine defect -- but it
was not the crackle and should not have been presented as the fix.

The guess offered alongside it was that the port "is not applying a master or bus volume
that real FMOD would". **That was unfounded and is retracted.** Buses and VCAs are
implemented (`FV_M_VCA`, `FV_VCA_MAX_BUSES`, VCAB chunk decoding in `bank.c`), and
`inst_compute` multiplies the instance volume by `route_gain(sys, busPath, ...)`, which walks
the bus path. The `route 1.000` in the log is a value that was read, not a value that was
skipped.

The next guess after that was a missing constant-power pan law, on the evidence that
`inst_pan` gives a centred sound `1.0/1.0` where FMOD's default would give ~0.707. That is
**also not a bug**: the function's own comment says gains are clamped so that "a panned event
is never louder than the same event played 2-D", and at t=0 it deliberately matches 2-D
playback while cutting the far channel as it pans. Changing it would make every 3-D sound
3 dB quieter to satisfy a convention this mixer does not follow.

So why the mix reaches 1.6 is **not diagnosed**. Two voices of uncorrelated audio at unity
can legitimately sum past full scale, and the honest position is that this needs a comparison
against what the same content measures on desktop FNA/FMOD before anything is changed.
Guessing twice in a row at a gain-structure bug -- in a subsystem where the fix would quietly
make everything quieter -- is how a real defect gets papered over. The limiter stops it
sounding broken; the question stays open.

## Auditing the code-write lock after the waiter counter drifted

`code-write: depth=0 waiters=-1 owner=0x00000000` -- a negative waiter count on an unheld
lock -- turned out to be `g_write_waiters += 1` / `-= 1`: a non-atomic read-modify-write
performed by every thread that wants to emit code. Two concurrent increments read the same
old value and write the same new one, so updates are lost and the counter drifts. Now
`__sync_fetch_and_add` / `_sub`.

Finding one bug of that class is a reason to look for siblings, so the rest of the lock's
shared state was audited. **There are none**, and the reason is worth writing down because
it is a real distinction rather than luck:

| state | guard | verdict |
|---|---|---|
| `g_write_holder` | `__atomic_compare_exchange_n` acquire/release | correct |
| `g_write_nesting` | plain `int`, **owner-private** | correct |
| `g_write_owner` | `volatile`, written by owner, read for logging | correct |
| `g_write_waiters` | was plain `+=`, touched by **non-owners** | **was wrong** |

`g_write_nesting` is incremented only after `write_lock()` has returned, and the one read
from a non-owner path sits inside `__atomic_load_n (&g_write_holder) == me` -- so every
access is by the thread that holds the lock, and its comment ("Only the holder of the
recursive mutex touches these") is accurate. Non-atomic is the right choice there.

`g_write_waiters` is the opposite: its whole purpose is to be incremented by threads that do
**not** hold the lock. That is why it was the only one that drifted, and it is the rule worth
carrying: *shared counters touched by non-owners need atomics; state confined to the owner
does not.* An audit that changed all four to atomics would have hidden this distinction and
added cost to three correct paths.

### What this does and does not tell us about the freeze

The counter is an **instrument**, not the mechanism. `depth=0 owner=0` at the time said the
lock was free, so nothing was stuck at that moment -- the negative number was purely lost
bookkeeping. The freeze in `mono_arch_build_imt_trampoline` remains unexplained; what changed
is that the instrument for diagnosing it can now be trusted, which it could not be before.

## A crash during a save leaves the live file zero-length (and how the data came back)

A player's run behaved oddly and the log opened with:

```
ERROR: System.InvalidOperationException: There is an error in XML document (0, 0).
  ---> System.Xml.XmlException: Root element is missing.
  at Celeste.UserIO.Deserialize / Celeste.UserIO.Load
```

On the card:

```
ux0:data/Celeste/Saves/settings.celeste     0 bytes
ux0:data/Celeste/Saves/0.celeste            0 bytes
```

**Both the settings and the save slot were empty.** The game recovered (`GAME DISPLAYED
(in 18452ms)`, `DONE LOADING (in 53950ms)`) because Celeste falls back to defaults, but the
save was gone as far as the live file was concerned.

### The mechanism, and the part Celeste gets right

`Celeste.UserIO.Save` is careful: it writes to `Backups/<name>.celeste`, then **reads the
backup back to verify it parses**, and only then does
`File.Copy(backupHandle, handle, overwrite: true)`.

That final copy is the hole. `File.Copy` with overwrite truncates the destination before
writing it, and it is not atomic -- so a crash during the copy leaves the **live** file empty
while the **verified backup** survives. One of this session's crashes landed exactly there.

Which is also why the data was recoverable:

```
ux0:data/Celeste/Backups/settings.celeste   4866 bytes
ux0:data/Celeste/Backups/0.celeste         14718 bytes
```

Both were restored by copying them back over the live files, after checking the bytes really
were XML rather than trusting the size.

### What the port could do about it

Nothing in the game needs changing; Celeste's backup-and-verify is sound. The remaining
window belongs to `File.Copy`, which reaches the port through Mono's `CopyFile` in
`w32file-unix.c`. Implementing that as *copy to a temporary name in the destination
directory, then rename over the target* would make the replace atomic, so a crash leaves
either the old file or the new one and never a truncated one. **Not done here** -- rename
semantics over an existing file need checking on this filesystem first, and a wrong answer
there converts "empty file" into "missing file", which is not obviously better for a save.

Recorded because it is the highest-consequence bug found in this session: every crash this
port still has is also a chance to zero a player's save, and the port crashes.

### Two mistakes of mine worth keeping

**The exception was blamed on the wrong change.** `XmlException` was the exact signature of an
fd-reuse bug shipped earlier the same day in a read-ahead cache, so the first instinct was
that a *new* audio read cache had done it. What separated them was checking *where* it fired
(at `entering managed Main`, before any audio decoding) and *whether the run continued* (it
did). Matching signatures are not matching causes.

**And a monitor threw away a good measurement.** It treated any `XmlException` in the log as
a failed run and exited, losing the audio result from a run that had loaded perfectly well.
"An exception appeared" is not "the run failed", and a watchdog that cannot tell the
difference will keep discarding valid data.

## Decoupling audio decode from output: works at one voice, unproven under load

The audio skipping was measured to be an output-thread problem: compute at 12-17 ms of a
21.3 ms grain (57-80% utilisation) *and* roughly 20 ms per late iteration where the thread
simply was not running. Two earlier fixes (log I/O off the audio thread, and a read cache
that cut 88-96 card reads per second to 3-6) removed real costs and neither was the cause.

So decode and output were split: `mix_thread` decodes and mixes into a 6-slot ring,
`out_thread` does nothing but `sceAudioOutOutput`. The producer waits only when the ring is
nearly full, so it can run ahead instead of being paced by the blocking output call.

### The result, and what it does not cover

```
ring empty 0 time(s), min fill 3/6; compute worst 13ms of a 21ms grain
```

**Output starvation: zero events.** The hardware never ran dry. But two qualifications matter
more than the headline:

* the minimum fill across all windows was **1/6**, not 3/6 -- so something stalls the producer
  long enough to drain three of four buffered grains, and most of the margin is being spent;
* **every sampled window had one voice.** This was a quiet scene. The reported failure was
  worst on a busy screen (the first level's collapsing bridge), which this run never reached.

So: starvation is eliminated at one voice, and unproven under load. If it starves in a heavy
scene the log will now say `ring empty N`, which distinguishes throughput from scheduling --
and the lever is a deeper ring (6 -> ~10 slots), paid for in latency (~85 ms -> ~170 ms of
buffered audio), which is perceptible on abrupt sound cutoffs in a platformer.

### A trap this created, worth recording

Splitting the threads silently invalidated the existing late-block counter. It times
`mix_thread`'s loop, which before the split was paced by `sceAudioOutOutput` blocking -- so a
long iteration really did mean the hardware ran dry. Afterwards the same loop is paced by its
own polling wait, and the counter kept printing "the output ran dry" while measuring nothing
of the kind. It reported 115 late windows on the first ring-buffer run and that was very
nearly read as "the ring did not help".

That is the fifth instrument in this port to measure the wrong thing, and the first one broken
*by* a change rather than found already broken: **moving code out from under a counter breaks
the counter, even when neither the counter nor the code looks touched.** The honest metric
after a producer/consumer split is on the consumer side -- does it ever want work and find
none -- which is what `ring empty` now counts.

## The code-write stall is a lock-order inversion, not an abandoned lock

For a long time this port's diagnosis of its worst bug was written into the log line that
reported it:

```
code-write lock looks ABANDONED after 5s (owner thread 0x...). Mono unwinds with longjmp,
which skips the cleanup handler that releases it. Taking it over so the process can
continue; emitted code MAY be racy from here.
```

That sentence asserts a cause it never checked, and reading it back as evidence produced two
wrong fixes. The chain that unpicked it:

**1. The takeover is followed by a crash in JIT memory.** A player pressed Climb, the game
froze about five seconds, then crashed. The dump had the main thread faulting at
`pc=0x83505308` -- above the module base, i.e. inside JIT-generated code. So "emitted code MAY
be racy" was not a caveat, it was the mechanism.

**2. Sometimes the owner really is dead.** In that dump the owner thread (0x40020441) was
absent entirely: it had exited. A thread that *terminates* holding the lock never unwinds, so
the release hook on `mono_restore_context` could not fire -- exception unwind and thread death
are different escapes and only one was covered. Releasing in the thread wrapper closed that
one.

**3. But usually the owner is alive.** Asking the kernel instead of assuming:

```
code-write lock owner 0x40070473 is STILL ALIVE (status 0x00000008, prio 159)
after 5s with a bracket open
```

Priority 159 is the game thread, and the watchdog had already sampled `depth=1 waiters=1` with
the same owner across ten ticks -- twenty seconds with a bracket open. So the common case is
not an abandoned lock at all, and the force-release is taking a lock away from a thread that
is still inside an emitter.

**4. And it is blocked in the kernel.** Faulting deliberately at the stall
(`dump-on-lock-stall.txt`) rather than stealing the lock put the holder's registers in a dump:

```
thread 0x40020445   pc=0xe000dfb4  lr=0xe0012607     (both system-module space)
                    r0=0x400101d7  r1=0x00000001
```

`pc` in system space with a UID in r0 and a count of 1 is the shape of
`sceKernelLockMutex`/`sceKernelWaitSema`, and 0x400101d7 is not any thread in the dump, so it
is a synchronisation object rather than `WaitThreadEnd`.

### What that means

**A thread holds the code-write lock and then blocks acquiring a Mono synchronisation object.**
Presumably something else holds that object and wants the code-write lock; the five-second
takeover breaks the cycle by force and pays for it in corrupt JIT code.

So the fix is not better leak detection. It is either:

* **never block while holding the code-write bracket** -- narrow the bracket so it covers only
  the stores, with any lock acquisition outside it; or
* **take the two locks in a consistent order** everywhere, which requires knowing which object
  0x400101d7 is.

Identifying it is the next step and is cheap: at stall time, try `sceKernelGetThreadInfo` on
the UID (to rule out a thread) and log what the holder's `r0` refers to, or add a bracket-entry
trace so the emitter that owns the stall is named.

### The rule this earns

The port's comment justifying the bracket said the brackets "wrap individual emitter calls,
which contain no managed code, so a managed exception cannot originate inside one". That
reasoning is sound about *exceptions* and silent about *blocking*, and the bug lives in the
gap. **A lock that may be taken around a call into a runtime must be documented against what
that call can block on, not only against what it can throw.**

## Saving never worked, and the reason was fchmod

A player reported "Save Failed" and both `Saves/settings.celeste` and `Saves/0.celeste` at
**0 bytes**, while `Backups/` held fresh, valid content. The first diagnosis here was that a
crash had caught `File.Copy` mid-write. **That was wrong**: the failure is deterministic, and
Celeste writes and verifies the backup successfully every single time.

The managed stack named the layer:

```
System.IO.IOException: Invalid argument
  at Interop.ThrowExceptionForIoErrno / Interop.CheckIo
  at System.IO.FileSystem.CopyFile
  at System.IO.File.Copy
  at Celeste.UserIO.Save[T]
```

Note `System.IO.FileSystem.CopyFile` and `Interop.Sys` -- the corefx PAL, **not** Mono's
classic `MonoIO`. An earlier attempt instrumented `CopyFile` in `w32file-unix.c` and its
diagnostics never fired, which is what revealed the wrong layer had been guessed.

The real code is `SystemNative_CopyFile` in
`external/corefx/src/Native/Unix/System.Native/pal_io.c`:

```c
// Copy permissions.  This fchmod() needs to happen prior to writing anything into
// the file to avoid possibly leaking any private data.
while ((ret = fchmod(outFd, sourceStat.st_mode & (S_IRWXU|S_IRWXG|S_IRWXO))) < 0 && errno == EINTR);
if (ret != 0) return -1;
```

**The memory card has no POSIX permission bits, so `fchmod` fails** -- and because it runs
*before* any data is written, the caller has already truncated the destination. Every
`File.Copy` over an existing file therefore returned EINVAL and left a zero-length file. The
same trap sits at the end of the function with `futimens`/`futimes` for timestamps.

Upstream Mono had already carved out Android from both checks, for the identical reason
("On Android, we are not allowed to modify permissions, but the copy should still succeed").
The Vita now gets the same exemption. Failing to propagate metadata is not a reason to
discard a file whose contents copied correctly.

Confirmed fixed on hardware: a settings change persisted across a restart.

## The code-write stall was stop-the-world deadlocking on the codeman's second lock

Documented above as a lock-order question; the answer turned out to be simpler and worse.
`vita_codeman` has **two** locks: an atomic write-ownership word (`g_write_holder`) and a
kernel mutex (`g_lock`) that `vita_codeman_alloc` and `vita_codeman_flush_icache` take
*underneath* the write bracket. Faulting deliberately at the stall
(`dump-on-lock-stall.txt`) instead of stealing the lock produced the holder's registers:

```
thread 0x40020445  pc=0xe000dfb4  lr=0xe0012607   (system-module space)
                   r0=0x400101d7  r1=0x00000001
```

That is `sceKernelLockMutex(uid, 1, NULL)`, and the UID is not any thread in the dump, so it
is a synchronisation object. **A thread parked in sceKernelLockMutex is GC-unsafe and not at
a safepoint**, so stop-the-world cannot complete while it waits -- and this port had already
discovered exactly that hazard for the *write* lock and solved it, writing down why
`MONO_ENTER_GC_SAFE` cannot be used (blocking regions do not nest;
`mono_threads_transition_do_blocking` reaches `mono_fatal_with_history`). The solution there
is try-the-lock, poll a safepoint, retry.

That treatment had never been applied to `g_lock`. It is now, via
`vita_thread_gc_safe_mutex_lock`. On the first run afterwards the stall did not recur and
gameplay was reached.

**What made this hard to find was a log line that asserted its own diagnosis.** The takeover
message said "Mono unwinds with longjmp, which skips the cleanup handler that releases it" --
a guess, written as fact, for months. It was read back as evidence twice and produced two
fixes aimed at leaks: one already present, one real but for a different escape route (a
thread *terminating* while holding the lock, which no unwind hook can catch). Neither could
fix a live thread blocked in the kernel. **A diagnostic must report what it observed, not what
someone assumed.**

## Frame rate: the driver is not the problem, and six attempts say the lever is residency

With the profiler finally honest about its own cost, the map of a gameplay frame is:

| component | cost |
|---|---|
| GXM driver CPU | **270 us** |
| present wait (vsync) | ~9 ms, legitimate |
| typical work per frame | 28-35 ms, straddling the 33.3 ms boundary |
| the tail | one `new slab` at **72 ms**, plus a direct memblock at ~37 ms |

The driver figure deserves emphasis because an earlier reading of the same bucket produced
"the driver is 27% of frame time, 480 us per draw". `SwapBuffers` raw is ~9.4 ms, of which
**9.15 ms is the present wait**; the report now prints that split so the raw number cannot be
misread again.

### Measured and rejected against the tail

| attempt | result |
|---|---|
| cutting bloom / displacement passes | no change beyond the ~1.4 ms noise floor |
| JIT `abcrem` | no change |
| slab pre-warm at loading-overlay-end | reserve consumed by the rest of the load |
| whole-memblock recycling cache | **recycled 0 (missed 1)** -- nothing of that size is freed first |
| a spare slab alongside each demanded one | hitch **doubled** to 143 ms; no second demand to absorb it; USER_RW free 4096K -> 3072K |
| audio grain 1024 -> 2048 | worse on every axis (see mixer.h) |

Both shapes of "allocate it earlier" are now excluded, and the reason unifies them: **the
72 ms is slow because the partition is nearly full.** The identical call averages **0.48 ms**
during loading. So the lever is total residency, not scheduling.

### What residency actually consists of

15 large textures hold **63 MB of the 93 MB** live:

* 2 x 4096x4096 -- **16 MB each, 32 MB together** (`Gameplay0`, `Gui0`, DXT5)
* 4096x2048 and 2048x4096 -- 8 MB each
* two 1920x1080 targets -- 4 MB and 2 MB
* about nine ~1.7k x 330 strips at ~1 MB

Halving the two big atlases would free 24 MB and take USER_RW from ~3 MB free to ~27 MB,
which is the difference between a 72 ms allocation and a 0.48 ms one. But Celeste draws
sprites 1:1 into its 320x180 internal buffer, so atlas pixels map straight to gameplay
pixels: halving the atlas halves sprite resolution visibly. That is a quality trade for the
owner of the port to make, not a decision to slip into an optimisation commit.

## Portrait origin: the .meta was halved in pixels but not in geometry

A player reported dialogue portraits drawn "off to the northwest, almost as if the center is
anchored to the top left corner". Both halves of that description turned out to be exactly
right, and the fix was one file.

`package.py` halves the portrait atlases to save memory and compensates the DRAW SCALE by
writing `size="80"` into `Portraits.xml`, because `Textbox.cs` computes
`portraitScale = 240f / xml.AttrInt("size", 160)`. That part works. But `Portraits.meta` was
copied **byte-identical**, and it carries `realWidth`/`realHeight` -- the untrimmed frame size
that Monocle's `<Center />` centres on. So the origin stayed 80 for an 80x80 texture, while
`Textbox.cs` hardcodes

```csharp
portraitSprite.Position += new Vector2 (120f, 272f * tween * 0.5f);
```

on the assumption that `origin * scale == 120`. At scale 3.0 the origin contributed 240, so the
portrait landed exactly 120 units up and left -- half its own size.

### How it was actually pinned down

Reading the code produced three plausible causes and no decision. What settled it was making
the port capture its own framebuffer on demand (`capture.txt` now also polls for the word
`now`, since a textbox waits for input and stays on screen) and then *measuring the image*: the
portrait was ~130 px wide where a correct 240-unit portrait in the 1922->960 HUD space is
~120 px. **Correct size, wrong position** -- which eliminated every scale theory at once.

Then one cheap experiment discriminated the rest: setting `size="160"` (scale 1.5) put the
portrait exactly where it belonged at half size. That only works if the origin is 80, because
80 x 1.5 == 120.

### The fix

The `.meta` format, reversed from the bytes:

```
int32 version | string command | float stamp | int16 pageCount
  string pageName | int16 spriteCount
    per sprite: 7-bit-length name, then 8 x int16:
      x, y, width, height, offsetX, offsetY, realWidth, realHeight
```

verified against `final1` -> `0,0,1920,1080, 0,0,1920,1080`. Halving all eight fields for the
687 sprites in the 10 portrait directories fixes it, confirmed on hardware.

**The tool refuses to write unless a no-op pass reproduces the input byte for byte.** That
check is the only reason the result was trustworthy: a binary asset rewriter that merely
produces plausible numbers is indistinguishable from one that works, until something renders
wrong hours later.

**Still to do:** this is patched on the device only. `package.py` copies the `.meta` unchanged,
so a re-stage reintroduces the bug -- the halving belongs in `stage_portrait_scale()`, which
already reasons carefully about scale and simply never considered origin.

## Dialogue talking noises: narrowed to a contradiction, parked

The same report included missing character dialogue noises. That one is **not fixed**, and what
is known is worth recording because it took five diagnostics to get here.

Ruled out by measurement:

* **The event is not missing from the banks.** `FMOD_Studio_System_GetEvent` is never called
  with a `char/dialogue` path at all -- the string appears nowhere in a full session log.
* **It is not an event that resolves to no wave.** The pre-existing
  `event '%s' resolves to no sample` log never fires either.
* **It is not a null/empty path reaching the audio layer.** Instrumented explicitly; silent.
* **The portrait data is present.** A reflection probe reports
  `SpriteData has 11 entries` and `portrait_madeline has 1 source(s), 1 with XML`.

Celeste's `Audio.GetEventDescription` skips FMOD entirely when the path is null
(`if (path != null && !ret)`), so `Portrait.SfxEvent` must be null. But `SfxEvent` is assigned
from exactly that XML, which the probe shows is available -- and `Textbox` reads the same
element successfully at render time (proven, since `portraitScale` comes from it and the
portrait is now correctly placed).

**So the data is present and the assignment still does not happen.** Resolving that needs
observation at FancyText *parse* time, and the probe cannot reach it: it ticks on the texture
Reload hook, whose rounds 0-4 land during boot (bank still NULL) and round 5 after
(bank populated). Parse time falls between.

### Why further managed instrumentation is expensive here

Two shapes of probe died with `ExecutionEngineException` before printing anything: an anonymous
delegate (closure class), then a plain `ThreadStart`. Only the third shape -- no thread, no
timer, no closure, running on a code path the content hook already proves it can compile --
worked. **This port's JIT cannot be assumed to compile ordinary C# constructs**, which is a
real constraint on debugging it from the managed side and fits the other JIT findings (the
code-write deadlock, the IMT-trampoline stall).

## The code-write takeover was the crash, and it took three occurrences to accept that

Three crashes in one evening, all with the same shape, and two fixes of mine that were each
correct about the mechanism and insufficient about the extent.

Every occurrence logged this first:

```
code-write lock owner 0x........ is STILL ALIVE (status 0x00000008, prio 159)
after 5s with a bracket open. Taking the lock over ...
```

and was followed by a fault inside **JIT-generated code** -- addresses far above the module
base, where Mono's code manager allocates:

| crash | fault site |
|---|---|
| 1 | `pc=0x83505308` (raw JIT address) |
| 2 | `pc=0x83588a74` (raw JIT address) |
| 3 | `pthread_getspecific` from `mono_tls_get_lmf_addr_extern` (mono-tls.c:199) |

The third is the most legible: a TLS lookup dying inside pthread is what executing a
half-written method looks like, and it matches an earlier crash that faulted in
`pte_osTlsGetValue` with a **garbage TLS key in r4** (0x8ccd89a5). Those were read at the time
as evidence of general heap corruption. They are not: they are corrupted *code*.

### The two incomplete fixes

**First:** the takeover message asserted its own cause -- "Mono unwinds with longjmp, which
skips the cleanup handler" -- so the first fix released the lock when a thread *exits*. That
closed a real hole (one dump genuinely had a dead owner) and could never fix this one.

**Second:** asking the kernel showed the owner was **alive**, and a deliberate fault at the
stall caught it blocked in `sceKernelLockMutex`. So `vita_codeman`'s mutex was made
suspendable via safepoint polling. The very next crash was identical -- because there are
**two** blocking mutexes reachable from inside the write bracket, and the code manager
allocates through the other one (`vita_mmap`). Fixing one moved the stall to the other.

### What was actually wrong

With both mutexes acquiring through `vita_thread_gc_safe_mutex_lock`, the takeover's entire
justification is gone. It existed because a thread parked on a raw `sceKernelLockMutex` is
GC-unsafe, so stop-the-world could never finish and the process wedged *permanently* --
stealing the lock was the lesser evil against a certain hang. Now a waiter polls a safepoint
between attempts, stays suspendable, and a collection always completes. **Nothing is
deadlocked by waiting.**

Which leaves the takeover doing nothing but handing a second writer into memory the first is
still emitting. It is removed. The wait now reports itself every five seconds, including
whether the owner is *gone* (a real leak, still worth knowing) or merely *alive and slow*.

### And "status 0x8" was over-read

`status 0x00000008` is simply "waiting". After the mutexes became safepoint-polling, that
includes waiting inside the retry loop -- which sleeps 100 us between attempts. So the same
status value that once meant "blocked in the kernel holding a bracket" now also means
"politely retrying". Reading it as the former after the fix was a mistake; the honest reading
needs the holder's stack, which is what `dump-on-lock-stall.txt` is for.

### The remaining question, and the likely answer

Why is the mutex held for more than five seconds at all? The most plausible answer, untested:
an SGen **major collection** on a 444 MHz Cortex-A9 with a ~166 MB managed heap takes seconds,
and a thread suspended mid-collection while holding the mmap or codeman mutex cannot release
it until the world resumes. That is benign under the new arrangement -- the waiter is
suspendable, the collection finishes, the holder resumes and releases -- and it predicts the
new log line will report a few seconds of waiting and then continue.

`gc-log.txt` would confirm it by correlating collection pauses against the wait messages. Not
run yet, because the player is testing and the marker costs log volume.

## LOCATED: the hardware blocker is managed `Thread.Start()`

After the graphics and memory blockers were cleared, every hardware run died at the same
place, and it is not any of the frames the coredumps showed. A step trace through the
content hook and then through `StateProbe.Start` narrows it to one statement:

```
content hook: detour entered            (native stub, src/monovita/mono_boot.c)
[cvtx]  step: entered managed Reload
[cvtx]  step: StateProbe.Start
[probe] step: new Thread                 ok
[probe] step: IsBackground               ok
[probe] step: set Name                   ok
[probe] step: Start                      <-- dies here, "started ok" never printed
```

So constructing a `Thread` is fine, and **setting `Thread.Name` is fine** -- which clears
`mono_native_thread_set_name` and the name-table rework, the obvious suspect. The fault is
in `Thread.Start ()`, i.e. actually creating and launching an OS thread, which on this port
runs through `mono_threads_platform_create_thread` in `src/monovita/vita_thread.c` and
`mono_gc_pthread_create` underneath it.

### Why this took so long, and what it invalidates

The diagnostic that localised it had been in the tree the whole time. The native stub
logs `detour entered` before calling managed code and `managed replacement returned`
after, and its comment states plainly that this separates "the detour never fired" from
"the managed replacement crashed". Every run showed the first and never the second. That
was visible in the first hardware log and went unread for a dozen runs while the
investigation chased coredump frames instead.

It also explains the whole shape of that investigation. If the process dies launching a
thread, then every thread captured in a dump is a bystander -- which is exactly what the
evidence was saying: the main thread's frame differed in all three dumps
(`mono_regstate_new`, `mono_compile_is_broken`, `mono_internal_hash_table_lookup`), and
the recurring `sweep_block_for_size` frame was simply where an SGen worker sat. Ten
subsystems were eliminated by controlled test against a premise that was never
established. Those eliminations remain individually valid; they were answers to the wrong
question.

Two method notes worth keeping, because both cost real time here:

* A cheap trace inside the suspect code beat every inference from a register dump. The
  loop that found this was a 23 KiB managed DLL push -- no Mono rebuild, no launcher
  rebuild -- and it took two iterations.
* Prefer instruments whose base rate is low. The JIT marker was correctly built and
  nearly uninformative because the main thread is inside `mini_method_compile` almost
  always; this trace fires once, on the first texture, and so discriminates.

### Narrowed again: creation SUCCEEDS, the new thread dies on entry

Bracketing `mono_gc_pthread_create` settles which half of `Thread.Start ()` fails:

```
[probe] step: Start
monovita: thread: creating #2, stack 1048576 bytes
monovita: thread: created #2 -> rc=0        <-- creation succeeded
(process dies; no further output)
```

So the pthread is created and reports success, and the process dies immediately after.
The fault is in the **new thread as it begins executing**, not in creating it. Every
failure path in `mono_thread_platform_create_thread` returns `FALSE` rather than faulting,
which is consistent: none of them was taken.

That is a much smaller target. What runs on a fresh managed thread before any user code:
Mono's start wrapper attaches the thread to the runtime, registers its stack bounds with
SGen so the collector can scan it, and registers it with the suspend machinery. Three
things in that sequence are known-weak on this port:

* **Stack bounds.** The stack is a 1 MiB `sceKernelCreateThread` reservation committed up
  front. Whatever bounds get registered with SGen must match it, and this port has already
  been caught reporting stack geometry the platform disagreed with
  (`vita_thread_stack_remaining` exists because a guard page cannot be relied on here).
* **Guard pages are inert** (weakness 3): `mprotect` does not change hardware permissions,
  so a stack overrun on thread entry does not trap where it happens -- it corrupts and
  dies elsewhere, which is exactly the shape seen all session.
* **Suspend registration** (weakness 0): a new thread must enter the cooperative-suspend
  state machine correctly, and this port's suspend handling is the one subsystem with a
  known, unexplained race.

Cheapest next step, in the same style that got here: log from inside the new thread's very
first instruction -- at the top of the `thread_fn` wrapper the port passes to
`mono_gc_pthread_create` -- and again after Mono's attach completes. One line each. That
separates "the thread never runs a single instruction" (stack/entry problem) from "it runs
and dies during attach" (SGen or suspend registration), and those need entirely different
fixes.

Note this is the first managed thread the port has created **on hardware**. Everything the
emulator verified about threading was verified against a far more permissive
implementation, which is the same pattern as CDRAM, memblock churn and VM-domain semantics.

### Where the older notes pointed

`vita_thread.c`'s `mono_threads_platform_create_thread` is the entry point. It sets a
stack size, clamps to `PTHREAD_STACK_MIN`, and calls `mono_gc_pthread_create`. Things
worth checking in order, cheapest first:

* The requested stack size against what the platform accepts. This is the first managed
  thread the port has ever created **on hardware** -- the emulator is far more permissive
  about thread limits and stack sizes, so this is precisely the class of difference that
  showed up in CDRAM and memblock churn already.
* Whether `mono_gc_pthread_create` is reached at all, and its return value. A trace or a
  log line either side of that call resolves it, in the same style that found this.
* Thread count and per-thread stack reservation against the ~145 MiB `USER_RW` budget.
  SGen workers, the finalizer, the display queue and the port's own two threads already
  exist by this point.
