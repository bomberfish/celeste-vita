/* Platform hooks the Mono runtime expects its host to provide, plus the handful
 * of POSIX calls newlib does not have.
 *
 * Mono normally gets these from mini-posix.c (signals, stat profiler, crash
 * reporting) or mini-windows.c. Neither fits a Vita: the kernel does not deliver
 * SIGSEGV/SIGPROF to user code, there is no process table and no syslog. Rather
 * than patch Mono to stop referencing them, the port supplies them here — which
 * is also where the honest behaviour is documented.
 *
 * SIGNATURES: these are declared locally rather than by including Mono's
 * internal headers (mini-runtime.h and friends need config.h and a large slice
 * of the tree). Every parameter is a pointer or an int, so the declarations are
 * ABI-identical to Mono's on ARM EABI. If a signature here ever drifts from
 * Mono's, the link still succeeds and the mismatch is silent — so keep the
 * comment next to each one saying what Mono's header says.
 */

#include <errno.h>
#include <stddef.h>
#include "mono_boot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int mono_gboolean;

/* ------------------------------------------------------- signal handling */

/* mini-runtime.h: void mono_runtime_install_handlers (void);
 *
 * On a desktop this installs SIGSEGV/SIGABRT/SIGFPE handlers so that null
 * dereferences and division by zero become managed exceptions. The Vita kernel
 * does not deliver those signals to user code, so there is nothing to install:
 * a null dereference in managed code will fault the process rather than raise
 * NullReferenceException. That is a real behavioural difference and it is
 * recorded in docs/mono-port.md. */
void mono_runtime_install_handlers (void)
{
}

/* mini-runtime.h: void mono_runtime_cleanup_handlers (void); */
void mono_runtime_cleanup_handlers (void)
{
}

/* mini-runtime.h: gboolean MONO_SIG_HANDLER_SIGNATURE (mono_chain_signal);
 * which expands to (int _dummy, MONO_SIG_HANDLER_INFO_TYPE *_info, void *context).
 * Returning FALSE means "this signal was not handled here", which is correct:
 * we install no handlers to chain to. */
mono_gboolean mono_chain_signal (int _dummy, void *_info, void *context)
{
	(void) _dummy; (void) _info; (void) context;
	return 0;
}

/* mini-runtime.h: void mono_runtime_setup_stat_profiler (void);
 * The statistical profiler samples via SIGPROF on an interval timer. No signals,
 * so no sampling. Profiling is also already off via --enable-minimal=profiler. */
void mono_runtime_setup_stat_profiler (void)
{
}

/* mini-runtime.h: void mono_runtime_shutdown_stat_profiler (void); */
void mono_runtime_shutdown_stat_profiler (void)
{
}

/* ------------------------------------------------------- crash reporting */

/* mini-runtime.h: void mono_init_native_crash_info (void); */
void mono_init_native_crash_info (void)
{
}

/* mini-runtime.h: void mono_cleanup_native_crash_info (void); */
void mono_cleanup_native_crash_info (void)
{
}

/* mini-runtime.h:
 *   void mono_dump_native_crash_info (const char *signal, MonoContext *mctx,
 *                                     MONO_SIG_HANDLER_INFO_TYPE *info);
 * Mono's version walks native frames with a helper process. We only report,
 * because the Vita already writes a psp2core dump that scripts/vita-crash.py
 * can symbolise — which is strictly more useful than anything we could print. */
void mono_dump_native_crash_info (const char *signal, void *mctx, void *info)
{
	(void) mctx; (void) info;
	monovita_logf ("[monovita] native crash: %s -- see ux0:data/psp2core-*.psp2dmp",
	       signal ? signal : "(unknown signal)");
}

/* mini-runtime.h:
 *   void mono_post_native_crash_handler (const char *signal, MonoContext *mctx,
 *                                        MONO_SIG_HANDLER_INFO_TYPE *info,
 *                                        gboolean crash_chaining);
 * Must not return: Mono calls this once the runtime is known to be unrecoverable. */
void mono_post_native_crash_handler (
	const char *signal,
	void *mctx,
	void *info,
	mono_gboolean crash_chaining
) {
	(void) mctx; (void) info; (void) crash_chaining;
	monovita_logf ("[monovita] unrecoverable: %s", signal ? signal : "(unknown)");
	abort();
}

/* mini.h:
 *   gboolean mono_thread_state_init_from_handle (MonoThreadUnwindState *tctx,
 *                                                MonoThreadInfo *info,
 *                                                void *sigctx);
 * Captures another thread's register state for stack walking, which needs either
 * signal-based suspension or a kernel debug interface. We use cooperative
 * suspension and have neither, so cross-thread stack walks are unavailable.
 * FALSE is the documented "could not capture" answer, so callers degrade rather
 * than read garbage registers. */
mono_gboolean mono_thread_state_init_from_handle (void *tctx, void *info, void *sigctx)
{
	(void) tctx; (void) info; (void) sigctx;
	return 0;
}

/* ------------------------------------------------------------- filesystem */

/* w32file.h:
 *   gboolean mono_w32file_get_file_system_type (const gunichar2 *path,
 *                                               gunichar2 *fsbuffer,
 *                                               gint fsbuffersize);
 * Reached by DriveInfo.DriveFormat. gunichar2 is UTF-16. The memory card is
 * exFAT and ur0 is a Sony format we have no name for, so report exFAT rather
 * than failing: a wrong-but-plausible drive format is harmless, whereas
 * returning FALSE makes DriveInfo throw. */
mono_gboolean mono_w32file_get_file_system_type (
	const unsigned short *path,
	unsigned short *fsbuffer,
	int fsbuffersize
) {
	static const char name[] = "exfat";
	int i;

	(void) path;
	if (fsbuffer == NULL || fsbuffersize < (int) sizeof(name))
	{
		return 0;
	}
	for (i = 0; name[i] != '\0'; i += 1)
	{
		fsbuffer[i] = (unsigned short) name[i];
	}
	fsbuffer[i] = 0;
	return 1;
}

/* ---------------------------------------------------------------- logging */

/* mono-logger-internals.h:
 *   void mono_log_open_syslog (const char *, void *);
 *   void mono_log_write_syslog (const char *, GLogLevelFlags, mono_bool, const char *);
 *   void mono_log_close_syslog (void);
 * There is no syslog. Route to stdout, which Net Logging Manager forwards over
 * UDP and which the launcher also captures. */
void mono_log_open_syslog (const char *ident, void *userData)
{
	(void) ident; (void) userData;
}

void mono_log_write_syslog (
	const char *domain,
	int level,
	int hdr,
	const char *message
) {
	(void) level; (void) hdr;
	monovita_logf ("[mono:%s] %s", domain ? domain : "?", message ? message : "");
}

void mono_log_close_syslog (void)
{
}

/* ------------------------------------------------------- missing POSIX bits */

/* newlib has no symlinks. EINVAL is what POSIX specifies for "not a symlink",
 * which is the truth for every path on this system. */
int readlink (const char *path, char *buf, size_t bufsiz)
{
	(void) path; (void) buf; (void) bufsiz;
	errno = EINVAL;
	return -1;
}

/* No user database. NULL with no errno set means "no such user". */
struct passwd;
struct passwd *getpwnam (const char *name)
{
	(void) name;
	return NULL;
}

struct passwd *getpwuid (unsigned int uid)
{
	(void) uid;
	return NULL;
}

/* Declared by newlib but not implemented. Mono only reaches this through the
 * handler installation above, which does nothing, so failing is consistent. */
int sigaction (int signum, const void *act, void *oldact)
{
	(void) signum; (void) act; (void) oldact;
	errno = ENOSYS;
	return -1;
}

/* No child processes exist, so there is never anything to wait for. */
int waitpid (int pid, int *status, int options)
{
	(void) pid; (void) status; (void) options;
	errno = ECHILD;
	return -1;
}
