/* mono_boot.h — the ONLY header the launcher includes.
 *
 * Everything else in src/monovita is an implementation detail: the mmap
 * emulation, the JIT code manager, the P/Invoke table and the threading layer
 * are all reached by Mono itself, not by the launcher. Keeping this surface at
 * three functions means the launcher never needs Mono's headers, never needs
 * config.h, and cannot accidentally depend on a Mono internal that changes.
 *
 * Usage from the launcher:
 *
 *     #include "mono_boot.h"
 *
 *     int main (int argc, char **argv)
 *     {
 *             // ... bring up graphics/audio/input first, because Celeste's
 *             // managed Main() will call into SDL2/FNA3D almost immediately ...
 *             return monovita_run ("ux0:data/celeste", argc, argv);
 *     }
 */

#ifndef MONOVITA_MONO_BOOT_H
#define MONOVITA_MONO_BOOT_H

#ifdef __cplusplus
extern "C" {
#endif

/* Engine selection for managed code. */
typedef enum {
	/* JIT everything. Fastest, and the default. Requires the VM domain
	 * (sceKernelOpenVMDomain) to be available. */
	MONOVITA_INTERP_OFF = 0,
	/* Interpret everything. Roughly 5-10x slower than the JIT on typical
	 * managed code. This is the automatic fallback when the JIT cannot get
	 * executable memory, and is also the right setting when debugging a
	 * suspected codegen bug. */
	MONOVITA_INTERP_ALL = 1,
} monovita_interp_mode;

/* Choose the engine. Must be called BEFORE monovita_run(); calling it
 * afterwards has no effect and says so on stderr, because Mono commits to an
 * engine during mono_jit_init_version().
 *
 * If the JIT is requested but vita_codeman_init() fails (no VM domain), the
 * runtime does NOT silently continue with a broken JIT: monovita_run()
 * downgrades to MONOVITA_INTERP_ALL and logs the downgrade. */
void monovita_set_interp_mode (int mode);

/* Boot the runtime and run the game.
 *
 *   runtimeRoot  where the port's OWN managed files live: the BCL and the
 *             Steamworks stub, shipped inside the VPK, so "app0:". Must contain
 *             a "mono/4.5" subdirectory
 *             with the class libraries; see docs/mono-port.md on where the BCL
 *             comes from and why its MONO_CORLIB_VERSION must match this
 *             runtime exactly (1A5E0066-58DC-428A-B21C-0AD6CDAE2789 for the
 *             pinned mono-6.12.0.199).
 *   argc/argv passed through to the managed entry point. argv[0] is replaced
 *             with the assembly path, which is what Mono expects.
 *
 * Returns the managed Main()'s exit code, or a negative value if the runtime
 * could not be started:
 *
 *   -1  platform layer failed to initialise (mmap/threads/codeman)
 *   -2  Celeste.exe not found or not a managed assembly
 *   -3  mono_jit_init_version failed
 *   -4  the assembly has no entry point
 *
 * It does NOT return 0 on failure. A launcher that only checks for nonzero is
 * correct; one that prints this value gives a user something actionable. */
/* Where the runtime's diagnostics go.
 *
 * Not stderr: on a retail console nothing reads it, and redirecting it to a file
 * with freopen() reports success while the writes go nowhere. The embedder
 * passes a sink it knows works -- the launcher uses the same sceIo path as its
 * own log. Without this, a runtime that dies during startup is completely
 * silent. */
typedef void (*monovita_log_fn) (const char *line);
void monovita_set_log (monovita_log_fn fn);

/* Log through that sink from anywhere in the runtime. Falls back to stderr when
 * no sink is installed (host builds and tests). */
void monovita_logf (const char *fmt, ...);

int monovita_run (const char *runtimeRoot, const char *gameRoot,
                  int argc, char **argv);

/* Human-readable one-line status for the on-screen overlay / log banner:
 * engine in use, JIT memory, emulated-mmap memory, and how many P/Invoke
 * entries are declared but not linked. Writes at most `len` bytes including
 * the NUL. Safe to call before monovita_run(). */
void monovita_status_line (char *buf, unsigned int len);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_MONO_BOOT_H */
