/* celeste-vita launcher — the eboot entry point.
 *
 * Responsibilities, in order:
 *   1. Verify the player actually copied their game files in, and say exactly
 *      what is missing if not. This is the single most likely failure mode for
 *      anyone installing the port, so it gets a real diagnostic rather than a
 *      black screen.
 *   2. Create the directories the runtime writes to.
 *   3. Point FNA at the GXM backend.
 *   4. Hand control to the Mono runtime, which loads the user's own
 *      Celeste.exe and calls its entry point.
 *
 * Paths worth knowing, all of which fall out of how the game resolves things
 * rather than from anything we impose:
 *   - Monocle resolves content as Path.Combine(dirname(Celeste.exe), "Content"),
 *     so loading the assembly from ux0:data/Celeste/ makes Content/ resolve
 *     there too.
 *   - Celeste's UserIO asks SDL_GetPrefPath for its save directory on any
 *     platform that is not Windows/Linux/macOS, so saves land under
 *     ux0:data/Celeste/ without us overriding anything.
 */

#define SDL_MAIN_HANDLED
#include <FNA3D.h>
#include <SDL.h>

#include <psp2/kernel/processmgr.h>
#include <psp2/power.h>
#include <psp2/kernel/modulemgr.h>
#include <psp2/sysmodule.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/io/dirent.h>
#include <psp2/appmgr.h>
#include <psp2/ctrl.h>

#include <stdarg.h>
#include <stdint.h>
#include <malloc.h>
#include <stdio.h>

/* Defined below, next to the rationale for its size. Declared here because the
 * watchdog reports demand against it and sits earlier in the file. */
extern unsigned int _newlib_heap_size_user;
#include <unistd.h>
#include <string.h>
#include <sys/stat.h>

#include "gxm_mem.h"
#include "gxm_suballoc.h"
#include "mono_boot.h"
#include "../common/audio_format.h"
#include "vita_codeman.h"
#include "vita_thread.h"
#include "fmodvita_log.h"


/* Weak: a build without the official-FMOD dispatch simply reports nothing. */
extern int vita_fmod_official_mem (unsigned int *cur_k, unsigned int *max_k,
                                   unsigned int *pool_k) __attribute__((weak));
#define DATA_ROOT     "ux0:data/Celeste"
#define RUNTIME_ROOT  "app0:"
#define LAUNCHER_LOG  DATA_ROOT "/launcher.log"

static volatile uint64_t g_last_log_us = 0;
/* The watchdog's own thread id.
 *
 * The stall detector was defeated by its own instrumentation: the watchdog logs a
 * thread snapshot every tick, launcher_log stamps g_last_log_us, and the
 * "nothing logged for 25 seconds" test could therefore never become true. A real
 * hang was invisible -- the process sat resident with a frozen log and produced no
 * coredump, which is precisely the state that needs diagnosing. Lines written BY
 * the watchdog no longer count as progress. */
static volatile SceUID g_watchdog_tid = -1;
/* Set while a log line is being written by something that keeps running whether
 * or not the game is making progress. The mixer logs once a second, so counting
 * its lines as progress makes the stall detector blind to the case that actually
 * happens: a wedged loader with healthy audio. Observed -- maps=3/11 and a static
 * heap for four minutes while the mixer logged 13 times and the watchdog never
 * fired. */
static volatile int g_log_is_heartbeat = 0;
static volatile int g_game_running = 0;

#define WATCHDOG_STALL_US (25 * 1000 * 1000)

/* src/monovita/vita_prof.c */
extern int  vita_prof_enabled(void);
extern void vita_prof_report(const char *what, int topN);
extern void vita_io_report(const char *what);

/* The only thing that actually touches the log file. sceIo only: no stdio, so
 * it cannot re-enter _write below. */
/* Lines lost because the log file could not be opened.
 *
 * WHY THIS IS COUNTED. This function used to `return` silently when sceIoOpen
 * failed, which makes a failure of the log indistinguishable from a failure of the
 * program: the file stops growing either way. That cost real time -- a run was
 * diagnosed as a 15-minute hang on the evidence that the log froze, with no
 * coredump and no watchdog output, which is *exactly* what a silently broken log
 * looks like from outside.
 *
 * The count is reported on the first line that gets through, so a gap in the log
 * is self-describing rather than ambiguous. */
static volatile unsigned int g_log_dropped;
/* Opt-in debug logging. Each of these is a memory-card write on a fixed cadence, and
 * a cadence of writes is a cadence of stutters. */
static int g_log_threads;

static int marker_present(const char *path)
{
	SceUID fd = sceIoOpen(path, SCE_O_RDONLY, 0777);
	if (fd < 0)
	{
		return 0;
	}
	sceIoClose(fd);
	return 1;
}

static uint64_t g_log_us;
static unsigned int g_log_lines;

/* Buffered log output.
 *
 * MEASURED REASON THIS EXISTS. Every line used to be its own sceIoOpen + write +
 * sceIoClose against the memory card, and the accounting added alongside this measures
 * that at **18-38 ms per line**. The port emits ~445 lines while loading, so 8-17 s of a
 * 62 s load was the log rather than the game -- and any periodic line became a periodic
 * multi-frame stutter, which is what a player reported on the splash screen.
 *
 * Bytes are cheap here; the open/close pair is what costs. So lines accumulate in memory
 * and go out in one call per bufferful, which turns hundreds of open/close pairs into a
 * handful.
 *
 * WHAT THIS TRADES. A hard crash loses whatever is still buffered. That matters on a port
 * whose remaining bugs are freezes and faults, so: the watchdog flushes every tick, and
 * anything about to deliberately fault flushes first. Buffered-but-unwritten is a real
 * risk, taken deliberately and bounded to about two seconds.
 *
 * The lock is held only to copy bytes, never across the write itself -- a 25 ms write with
 * a lock held would stall every other logging thread, and putting a stall in the logger is
 * how a diagnostic channel becomes the bug. */
#define LOG_BUF_BYTES 4096

static char           g_log_buf[LOG_BUF_BYTES];
static unsigned       g_log_len;
static uint64_t       g_log_lastFlushUs;
static volatile unsigned int g_log_rt_dropped;
static volatile unsigned int g_log_lock;

static void log_lock(void)
{
	while (!__sync_bool_compare_and_swap(&g_log_lock, 0u, 1u))
	{
		sceKernelDelayThread(50);
	}
}

static void log_unlock(void)
{
	__sync_lock_release(&g_log_lock);
}

/* The only thing that actually touches the log file. sceIo only: no stdio, so it
 * cannot re-enter _write below.
 *
 * THE HANDLE IS HELD OPEN, and that is the whole point of this function's shape.
 *
 * It used to sceIoOpen(..., SCE_O_APPEND) / write / sceIoClose on every flush. Opening
 * a file for append costs the filesystem a seek to the end, and on the official Sony
 * memory card that cost grows with the file. Measured over one play session, from the
 * launcher's own "log cost" heartbeat:
 *
 *     47695us per line -> 54505 -> 82916 -> 227549 -> 333078us per line
 *
 * A THIRD OF A SECOND to emit one line, and 7 seconds of wall clock spent logging in a
 * single heartbeat period. That is not instrumentation overhead any more, it is the
 * dominant cost in the frame -- and it degrades as you play, which is exactly what a
 * player reports as the game getting worse the longer a session runs.
 *
 * Holding the descriptor turns every flush into a bare write. The file is still opened
 * with O_APPEND so concurrent readers (FTP, another tool) see a consistent tail, and a
 * failed write drops the handle so the next call reopens -- which covers a card being
 * pulled or the file being deleted underneath us, both of which happen on this desk. */
static SceUID g_log_fd = -1;
/* Separate from the buffer lock on purpose.
 *
 * log_flush copies the buffer under the buffer lock and then RELEASES IT before writing,
 * so that a slow card never blocks a thread that only wants to append a line. That means
 * two threads can be inside this function at once -- which was fine while each opened its
 * own descriptor, and became a race the moment they started sharing one: both could see
 * g_log_fd < 0 and open (leaking one), or one could close it on a failed write while the
 * other was mid-sceIoWrite. I introduced that when I made the handle persistent and did
 * not fix it, so it is fixed here.
 *
 * Its own lock rather than the buffer lock: holding the buffer lock across file I/O is
 * exactly what the split above exists to avoid. */
static volatile int g_log_io_lock;

static void log_io_lock(void)
{
	while (__sync_lock_test_and_set(&g_log_io_lock, 1))
	{
		sceKernelDelayThread(50);
	}
}

static void log_io_unlock(void)
{
	__sync_lock_release(&g_log_io_lock);
}

static void log_write_direct(const char *buf, unsigned n)
{
	uint64_t logT0;
	int written;

	if (n == 0)
	{
		return;
	}
	log_io_lock();
	logT0 = (uint64_t) sceKernelGetProcessTimeWide();
	if (g_log_fd < 0)
	{
		g_log_fd = sceIoOpen(LAUNCHER_LOG,
		                     SCE_O_WRONLY | SCE_O_CREAT | SCE_O_APPEND, 0777);
		if (g_log_fd < 0)
		{
			g_log_dropped += 1;
			log_io_unlock();
			return;
		}
	}
	written = sceIoWrite(g_log_fd, buf, (SceSize) n);
	if (written < 0)
	{
		/* Card pulled, file removed, handle stale: let the next line reopen rather
		 * than silently logging into nothing for the rest of the run. */
		sceIoClose(g_log_fd);
		g_log_fd = -1;
		g_log_dropped += 1;
		log_io_unlock();
		return;
	}
	g_log_us += (uint64_t) sceKernelGetProcessTimeWide() - logT0;
	g_log_lines += 1;
	log_io_unlock();
}

/* Push whatever is buffered to the card. Safe to call from any thread. */
/* Let the runtime force the buffer out before it faults on purpose.
 *
 * MEASURED REASON. Deliberate faults exist so a coredump captures the wedged thread --
 * and the line explaining WHY the fault happened is written through the same buffered
 * log, so faulting immediately afterwards discarded it. That is not theoretical: the
 * captured lock stall (run 4 of the hunt) and the first fail-fast a player hit both
 * left a log ending mid-diagnostic, with the explanation lost. A deliberate fault whose
 * reason is unreadable is just a crash. */
void monovita_host_log_flush(void);

static void log_flush(void)
{
	char local[LOG_BUF_BYTES];
	unsigned n;

	log_lock();
	n = g_log_len;
	if (n != 0)
	{
		memcpy(local, g_log_buf, n);
		g_log_len = 0;
	}
	g_log_lastFlushUs = (uint64_t) sceKernelGetProcessTimeWide();
	log_unlock();
	log_write_direct(local, n);
}

void monovita_host_log_flush(void)
{
	log_flush();
}

static void log_raw(const char *prefix, const char *text)
{
	char line[704];
	unsigned n = 0;
	size_t np = strlen(prefix);
	size_t nt = strlen(text);
	int mustFlush = 0;
	int appended = 0;

	if (np + nt + 2 > sizeof(line))
	{
		np = 0;                       /* pathological: drop the prefix, keep the text */
		if (nt + 2 > sizeof(line))
		{
			nt = sizeof(line) - 2;
		}
	}
	if (np != 0)
	{
		memcpy(line, prefix, np);
		n += (unsigned) np;
	}
	memcpy(line + n, text, nt);
	n += (unsigned) nt;
	line[n++] = '\n';

	/* THE AUDIO THREAD MAY NEVER WAIT ON THE LOG.
	 *
	 * MEASURED REASON. The mixer's grain is 1024 frames at 48 kHz = 21.3 ms, and a
	 * log line costs 18-45 ms. So a single line emitted from the mix thread misses
	 * the output deadline and the hardware runs dry -- an audible skip. The mixer's
	 * lines fire when the mix is loud (clipping, limiting), so the skipping tracks
	 * scene activity exactly, which is how a player described it: fine standing
	 * still, bad while moving, worst on a busy screen.
	 *
	 * The mixer runs at priority 96 and the game thread at 159 (lower is higher
	 * here), so priority identifies it without any plumbing. Such a caller appends
	 * if there is room and otherwise DROPS the line -- audio continuity beats a
	 * status message, and the drop is counted so the loss is visible.
	 *
	 * Note this was made worse by the buffering added earlier today: before it,
	 * every line was a 25 ms write; after it, a line can trigger a 4 KiB flush.
	 * Either way the audio thread was doing file I/O on a 21 ms deadline. */
	if (sceKernelGetThreadCurrentPriority() < 120)
	{
		int fitted = 0;
		log_lock();
		if (g_log_len + n <= LOG_BUF_BYTES)
		{
			memcpy(g_log_buf + g_log_len, line, n);
			g_log_len += n;
			fitted = 1;
		}
		log_unlock();
		if (!fitted)
		{
			g_log_rt_dropped += 1;
		}
		return;
	}

	log_lock();
	if (g_log_dropped != 0 && g_log_len + n + 96 < LOG_BUF_BYTES)
	{
		/* Say so in-band: a gap in the log is otherwise indistinguishable from a
		 * gap in the program, which cost real time to learn once already. */
		int w = snprintf(g_log_buf + g_log_len, LOG_BUF_BYTES - g_log_len,
		                 "[celeste-vita] log: %u line(s) were dropped -- the log "
		                 "file could not be opened, the program was still "
		                 "running\n", g_log_dropped);
		if (w > 0)
		{
			g_log_len += (unsigned) w;
		}
		g_log_dropped = 0;
	}
	if (g_log_len + n > LOG_BUF_BYTES)
	{
		mustFlush = 1;
	}
	else
	{
		memcpy(g_log_buf + g_log_len, line, n);
		g_log_len += n;
		appended = 1;
	}
	{
		/* HOW MUCH LOG A CRASH MAY EAT.
		 *
		 * Buffering is what makes logging affordable (an open/close pair costs
		 * 18-38 ms; the bytes cost nothing), but this port's open bugs are a fault
		 * in Mono's vtable setup and a freeze on the code-write lock -- and the
		 * first fault after buffering landed lost the tail of the log, which is
		 * the part that says what happened.
		 *
		 * So the buffer is bounded in TIME as well as size. Loading emits ~7
		 * lines/second, so a 500 ms window still coalesces several lines per
		 * open/close while capping what a crash can take to half a second.
		 * The watchdog's per-tick flush remains the backstop for idle periods. */
		uint64_t nowUs = (uint64_t) sceKernelGetProcessTimeWide();
		if (g_log_lastFlushUs == 0)
		{
			g_log_lastFlushUs = nowUs;
		}
		else if ((nowUs - g_log_lastFlushUs) >= 500000)
		{
			mustFlush = 1;
		}
	}
	log_unlock();

	if (mustFlush)
	{
		log_flush();
		if (appended)
		{
			/* The time rule fired on a line that is already in the buffer, so the
			 * flush above wrote it. Re-appending here would duplicate it -- which
			 * an earlier draft of this did, by inferring "was it appended?" from
			 * g_log_len read outside the lock. */
			return;
		}
		log_lock();
		if (g_log_len + n <= LOG_BUF_BYTES)
		{
			memcpy(g_log_buf + g_log_len, line, n);
			g_log_len += n;
			log_unlock();
		}
		else
		{
			log_unlock();
			log_write_direct(line, n);   /* single line bigger than the buffer */
		}
	}
}

/* Logs to the debug port and to a file next to the game data, because on a
 * retail console the debug port is usually not being watched. */
static void launcher_log(const char *fmt, ...)
{
	char line[512];
	va_list args;
	SceUID fd;

	va_start(args, fmt);
	vsnprintf(line, sizeof(line), fmt, args);
	va_end(args);

	/* Deliberately no printf: stdout is captured by _write below, which would
	 * re-enter this function and recurse until the stack ran out. */
	/* Only progress from somewhere other than the watchdog counts. */
	if (sceKernelGetThreadId () != g_watchdog_tid && !g_log_is_heartbeat)
		g_last_log_us = sceKernelGetProcessTimeWide();

	/* Celeste's own message for "the first frame is on screen". After that the
	 * stall watchdog has to stand down: from here on the game logs only when
	 * something happens, so a quiet title screen is normal and used to be
	 * mistaken for a hang -- a healthy run was being killed 25 seconds in. */
	if (!g_game_running && strstr(line, "GAME DISPLAYED") != NULL)
	{
		g_game_running = 1;
	}

	{
		/* log-times.txt: prefix each line with milliseconds since launch and the
		 * calling thread, to find where time goes (load stalls). Off by default. */
		static int stamp = -1;
		if (stamp < 0)
		{
			SceUID fd = sceIoOpen("ux0:data/Celeste/log-times.txt", SCE_O_RDONLY, 0);
			stamp = fd >= 0;
			if (fd >= 0) sceIoClose(fd);
		}
		if (stamp)
		{
			char prefix[64];
			snprintf(prefix, sizeof(prefix), "[celeste-vita %7u %08x] ",
			         (unsigned) (sceKernelGetProcessTimeWide() / 1000u),
			         (unsigned) sceKernelGetThreadId());
			log_raw(prefix, line);
		}
		else
			log_raw("[celeste-vita] ", line);
	}
}

static int path_exists(const char *path)
{
	SceIoStat stat;
	SDL_memset(&stat, 0, sizeof(stat));
	return sceIoGetstat(path, &stat) >= 0;
}

/* No _write override, and no way to catch output that way.
 *
 * Neither native printf NOR write(2) routes through a _write defined here --
 * both were probed and neither appeared, so vitasdk's own implementation is not
 * overridable. Managed Console output is captured instead by aliasing
 * SystemNative_Write in the P/Invoke table to our own implementation; see
 * src/monovita/vita_system_native.c. */

/* ------------------------------------------------------------- keep awake */

/* Hold off the console's idle timers for as long as the process lives.
 *
 * The Vita dims the screen, then turns it off, then suspends, after a couple of
 * minutes without button input. That timer is reset by play -- Celeste is all
 * sticks and face buttons -- but not by a long load, not by a cutscene, and
 * never at all while the port is being driven from a desk with nobody touching
 * the device. A suspend mid-run is worse than an idle screen: it stops the GXM
 * display queue with scenes in flight, so what comes back is not a paused game
 * but an unexplained hang to diagnose.
 *
 * sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT) cancels all three timers at
 * once -- dimming, OLED-off and auto-suspend (psp2common/kernel/processmgr.h) --
 * so a slow heartbeat is all this needs. Two seconds against a timeout measured
 * in minutes is three orders of magnitude of margin.
 *
 * This used to be a side job of the watchdog thread, which is the wrong owner
 * twice over: the watchdog is armed only once startup has got as far as
 * SDL_Init, leaving the file verification and the whole of SDL and GXM bring-up
 * uncovered, and it is a diagnostic -- something that exists to be changed or
 * removed. Holding the screen on is not a diagnostic. It is its own thread,
 * started first, and it never returns.
 *
 * sceKernelPowerLock would be stronger -- no heartbeat at all -- but it also
 * defers the player's own suspend requests until it is released, so a Vita in a
 * bag with this app running would refuse to sleep. A tick declines exactly one
 * thing, the idle timeout, which is what a running game should decline. */
static volatile int g_helpers_run = 1;

/* Registered with atexit in main; see the comment at the registration. */
static void launcher_atexit(void)
{
	log_flush();
	launcher_log("CRT exit reached (exit() path, not a return from monovita_run) "
	             "-- stopping audio before the heap is torn down");
	log_flush();
	fmodvita_stop_audio();
	g_helpers_run = 0;
}

static int keepawake_thread(SceSize args, void *argp)
{
	(void) args; (void) argp;

	while (g_helpers_run)
	{
		sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
		sceKernelDelayThread(2 * 1000 * 1000);
	}
	return 0;
}

/* --------------------------------------------------------------- watchdog */

/* A hang is much harder to diagnose than a crash: a crash leaves a coredump
 * carrying every thread's registers, which scripts/vita-crash.py can symbolize,
 * while a hang leaves only whatever reached the log. So turn one into the other.
 *
 * The watchdog watches the log itself: startup logs steadily, and a hang stops
 * it. If nothing has been logged for a while and the game has not started, it
 * faults deliberately. The dump then contains the *main* thread's PC and LR --
 * i.e. exactly where the runtime is stuck -- because psp2 dumps record all
 * threads, not just the faulting one. */
static int watchdog_thread(SceSize args, void *argp)
{
	/* Read once, not per tick: a marker check is itself a file open. */
	g_log_threads = marker_present("ux0:data/Celeste/log-threads.txt");

	g_watchdog_tid = sceKernelGetThreadId ();
	(void) args; (void) argp;
	unsigned int ticks = 0;
	unsigned int lastHeartbeat = 0;
	unsigned int heartbeatStalls = 0;
	unsigned int lastProgress = 0;
	unsigned int progressStalls = 0;
	const int dumpOnLoadStall = path_exists(DATA_ROOT "/dump-on-map-stall.txt");

	while (g_helpers_run)
	{
		/* Bound how much buffered log a crash can take with it. */
		log_flush();
		sceKernelDelayThread(2 * 1000 * 1000);

		/* Every ten seconds, name the hottest managed methods.
		 *
		 * This is the input to deciding what to replace: the port can detour an
		 * individual managed method (install_content_hook already does it twice),
		 * and managed code is 27-30 ms of a 50 ms gameplay frame plus nearly all of
		 * the 28 second LEVELS LOAD. Reported from here because the watchdog
		 * already ticks and because this thread is not the one being sampled. */
		if (vita_prof_enabled() && (++ticks % 5) == 0)
		{
			vita_prof_report("last 10s", 12);
			vita_io_report("last 10s");
		}

		/* The runtime's heap and JIT figures once a minute.
		 *
		 * The GXM driver reports its own memory every ten seconds, which covers
		 * the textures and render targets -- the managed side had no equivalent,
		 * so a slow leak in the heap or the JIT slabs would only show up as an
		 * out-of-memory on hardware, where there is no headroom to absorb it.
		 * One line a minute is cheap enough to leave on. */
		/* What every marked thread is doing, when it changes.
		 *
		 * This is the only workable way to get thread markers off the device. Logging
		 * at each marked site perturbs the timing badly enough to hide the fault it is
		 * looking for (a run reached 1050 method compiles and 200 KB of log without
		 * getting as far as an uninstrumented one), and a psp2 coredump does not
		 * contain the marker table at all -- its PT_LOAD segments are stacks and system
		 * pages, verified against a real dump.
		 *
		 * So: marking stays free (one int store, invisible in a hot path) and this
		 * thread, which already wakes on a slow timer, reports it. Only on change, so a
		 * steady state costs nothing and a transition is visible. The last such line
		 * before the process dies says what each thread was doing within two seconds of
		 * the end -- coarse, but the failure reproduces within about ten seconds of
		 * startup, not after a long drift. */
		{
			static char last[256];
			char now[256];

			/* Every tick, not only on change.
			 *
			 * "On change" was tried and gave exactly one line: marks are set on
			 * entry and never cleared (patches/mono/0022), so once the first thread
			 * entered method compilation the snapshot stopped changing. That proved
			 * the plumbing and answered nothing.
			 *
			 * Clearing marks on exit would make a mark mean "currently inside", but
			 * mini_method_compile has many return paths and a missed one leaves a
			 * stale mark -- reintroducing this bug silently. Sticky marks plus an
			 * unconditional line are weaker but safe: each snapshot shows the most
			 * recent site every thread entered, and the last one before the process
			 * dies is what matters. One line per two seconds is affordable; the
			 * per-site logging that perturbed the timing was one line per method. */
			/* Quiet by default.
			 *
			 * This fired every tick -- one memory-card write every 2 s for the whole
			 * run -- on the reasoning that "one line per two seconds is affordable".
			 * That predates knowing what a line costs, and a player reported stutter
			 * on a cadence matching this and the mixer's per-second line rather than
			 * anything in the game. It is a debugging aid, so it is now opt-in. */
			(void) last;
			if (g_log_threads && vita_thread_snapshot(now, sizeof(now)) > 0)
				launcher_log("threads: %s", now);
		}

		{
			int wn = 0, ww = 0;
			unsigned int wo = 0;

			vita_codeman_write_state(&wn, &ww, &wo);
			if (wn != 0 || ww != 0)
			{
				launcher_log("code-write: depth=%d waiters=%d owner=0x%08X",
				             wn, ww, wo);
			}
		}

		/* Managed-side liveness, which "something logged recently" cannot see.
		 *
		 * A stop-the-world that never completes freezes every managed thread while
		 * audio and this watchdog keep running, so the log keeps moving and the
		 * stall timer never trips. The heartbeat is bumped from the state probe's
		 * loop, so it stops exactly when the managed world does. */
		/* Loading progress, reported by the state probe and watched here.
		 *
		 * Distinct from the heartbeat: the heartbeat says "managed code is running",
		 * which stays true while the loader alone is wedged. This says "loading is
		 * advancing", which is the thing that actually stops. Marker-gated, since it
		 * kills a process that looks alive from outside. */
		if (dumpOnLoadStall)
		{
			unsigned int pv = vita_thread_managed_progress_value();

			if (pv != lastProgress)
			{
				lastProgress = pv;
				progressStalls = 0;
			}
			else if (pv != 0)
			{
				progressStalls += 1;
				if (progressStalls == 60)   /* 2s per tick = 2 minutes */
				{
					launcher_log("load progress frozen at %u for 120s -- faulting to "
					             "capture the coredump", pv);
					log_flush();
					vita_thread_force_fault();
				}
			}
		}

		{
			unsigned int hb = vita_thread_managed_heartbeat_count();

			if (hb != lastHeartbeat)
			{
				lastHeartbeat = hb;
				heartbeatStalls = 0;
			}
			else if (hb != 0)
			{
				heartbeatStalls += 1;
				/* 2s per tick. 45 = 90 seconds with every managed thread frozen,
				 * which no healthy load pause approaches. */
				if (heartbeatStalls == 45)
				{
					launcher_log("managed heartbeat frozen at %u for 90s -- every "
					             "managed thread is stopped while native threads "
					             "run. Faulting to capture the coredump.", hb);
					log_flush();
					vita_thread_force_fault();
				}
			}
		}

		ticks += 1;
		if ((ticks % 15) == 0)
		{
			/* How much of the C heap is actually in use.
			 *
			 * _newlib_heap_size_user reserves its whole size as one memblock at
			 * startup, used or not, out of the same USER_RW partition the managed
			 * heap and the graphics driver compete for. The current 96 MiB was
			 * picked empirically when graphics init was failing for reasons since
			 * traced elsewhere, so it has never been checked against demand. This
			 * prints demand, so the figure can be chosen rather than guessed.
			 *
			 * arena is what newlib has taken from the system; uordblks is what is
			 * actually allocated inside it. */
			struct mallinfo mi = mallinfo();

			SceKernelFreeMemorySizeInfo fm;
			size_t cu = 0, cr = 0, lu = 0, lr = 0;
			int cs = 0, ls = 0;

			GXM_SubStats(GXM_MEM_CDRAM_RW, &cu, &cr, &cs);
			GXM_SubStats(GXM_MEM_LPDDR_RW, &lu, &lr, &ls);
			fm.size = sizeof (fm);
			if (sceKernelGetFreeMemorySize (&fm) != 0)
				fm.size_user = fm.size_cdram = fm.size_phycont = 0;

			/* One line with every consumer, because the three of them share one
			 * partition and a number from any single one has repeatedly been
			 * misleading on its own. SIGNED: size_user goes negative when the
			 * partition is over-subscribed. */
			{
				int wn = 0, ww = 0;
				unsigned int wo = 0;

				vita_codeman_write_state (&wn, &ww, &wo);
				if (wn != 0 || ww != 0)
					launcher_log("code-write bracket: depth=%d waiters=%d owner=0x%08X",
					             wn, ww, wo);
			}
			{
				int ntex = 0;
				size_t texb = 0;
				int bufferSlots = 0;
				size_t bufferBytes = 0, dynamicBytes = 0;

				GXM_TextureResidency (&ntex, &texb);
				GXM_BufferResidency(&bufferSlots, &bufferBytes, &dynamicBytes);
				if (g_log_rt_dropped != 0)
			{
				launcher_log("log: %u line(s) dropped from a realtime thread "
				             "(audio continuity wins over a status line)",
				             g_log_rt_dropped);
				g_log_rt_dropped = 0;
			}
			if (g_log_lines != 0)
			{
				launcher_log("log cost: %u lines, %uus total, %uus per line",
				             g_log_lines, (unsigned) g_log_us,
				             (unsigned) (g_log_us / g_log_lines));
				g_log_us = 0;
				g_log_lines = 0;
			}
			launcher_log("textures: %d live, %uK of pixel data%s",
				             ntex, (unsigned) (texb / 1024),
				             GXM_MemAccountingSuspect ()
				                 ? " (pool figures UNTRUSTED: block table overflowed)"
				                 : "");
			launcher_log("buffers: %d copies, %uK total, %uK dynamic",
				bufferSlots, (unsigned) (bufferBytes / 1024),
				(unsigned) (dynamicBytes / 1024));
			}
			launcher_log("mem: c-heap %uK/%uK | driver LPDDR %uK unc %uK CDRAM %uK phycont %uK"
			             " | tex-slabs CDRAM %uK/%uK(%d) RAM %uK/%uK(%d)"
			             " | free USER_RW %dK CDRAM %dK phycont %dK",
			             (unsigned) (mi.uordblks / 1024),
			             (unsigned) (_newlib_heap_size_user / 1024),
			             (unsigned) (GXM_MemAllocated (GXM_MEM_LPDDR_RW) / 1024),
			             (unsigned) (GXM_MemAllocated (GXM_MEM_LPDDR_RW_UNCACHED) / 1024),
			             (unsigned) (GXM_MemAllocated (GXM_MEM_CDRAM_RW) / 1024),
			             (unsigned) (GXM_MemAllocated (GXM_MEM_PHYCONT_NC_RW) / 1024),
			             (unsigned) (cu / 1024), (unsigned) (cr / 1024), cs,
			             (unsigned) (lu / 1024), (unsigned) (lr / 1024), ls,
			             (int) (fm.size_user / 1024), (int) (fm.size_cdram / 1024),
			             (int) (fm.size_phycont / 1024));

			/* Only when the official engine is actually in use. The peak is the
			 * figure that should set FMOD_POOL_DEFAULT_MB; see task notes and
			 * vita_fmod_official_mem. */
			if (vita_fmod_official_mem != NULL)
			{
				unsigned int cur = 0, max = 0, pool = 0;

				if (vita_fmod_official_mem(&cur, &max, &pool))
				{
					launcher_log("fmod: pool %uK of %uK used, peak %uK (%u%% of the "
					             "pool at its high-water mark)",
					             cur, pool, max,
					             pool ? (max * 100u) / pool : 0u);
				}
			}
		}
		/* Every ten seconds while profiling, not once a minute: the JIT figure in
		 * this line is the cheapest way to ask whether LEVELS LOAD is dominated by
		 * compiling code rather than running it, and a once-a-minute sample cannot
		 * resolve a 28 second phase. If jit= climbs steeply across that phase the
		 * answer is precompilation, not replacing individual methods. */
		if ((ticks % 30) == 0 || (vita_prof_enabled() && (ticks % 5) == 0))
		{
			char status[256];
			monovita_status_line(status, sizeof(status));
			launcher_log("runtime: %s", status);
		}

		if (g_game_running)
		{
			/* Startup is over, so stop watching for a stall -- but keep
			 * ticking, because that is needed for as long as the game runs. */
			continue;
		}
		if (g_last_log_us != 0 &&
		    (sceKernelGetProcessTimeWide() - g_last_log_us) > WATCHDOG_STALL_US)
		{
			launcher_log(
				"watchdog: nothing logged for %d seconds during startup;"
				" faulting on purpose so the coredump captures every thread's"
				" registers (the main thread's PC is the hang)",
				(int) (WATCHDOG_STALL_US / 1000000)
			);
			/* Deliberate null write. Nothing recovers from here; that is the
			 * point -- the alternative is a console that just sits there. */
			*(volatile int *) 0 = 0xDEAD;
			return 0;
		}
	}
	/* g_helpers_run went false: a clean shutdown. Falling off the end of a non-void
	 * function left the thread's exit code undefined -- harmless in practice because
	 * nobody reads it, but it is the kind of thing that makes a real fault here look
	 * like noise. */
	return 0;
}

/* FNA3D's three log levels, into the launcher log. */
/* fmodvita's diagnostics. One prefix so audio lines are greppable on their own:
 * the audio layer is deliberately loud and its output should be separable from
 * the graphics driver's. */
static void fmodvita_log_line(const char *line)
{
	/* A heartbeat, not progress: see g_log_is_heartbeat. */
	g_log_is_heartbeat = 1;
	launcher_log("audio: %s", line);
	g_log_is_heartbeat = 0;
}

static void fna3d_log_info(const char *msg)  { launcher_log("fna3d: %s", msg); }
static void fna3d_log_warn(const char *msg)  { launcher_log("fna3d warn: %s", msg); }
static void fna3d_log_error(const char *msg) { launcher_log("fna3d ERROR: %s", msg); }

/* The runtime's diagnostics, through the sink that is known to work. */
static void runtime_log_line(const char *line)
{
	launcher_log("runtime: %s", line);
}

/* Returns 0 when everything the runtime needs is present. */
static int verify_game_files(void)
{
	/* Only the files that must come from the player's own install. The Mono
	 * BCL ships inside the VPK, so it is deliberately not in this list. */
	static const char *required[] = {
		DATA_ROOT "/Celeste.exe",
		DATA_ROOT "/FNA.dll",
		DATA_ROOT "/Content",
		DATA_ROOT "/Content/Graphics",
		DATA_ROOT "/Content/FMOD/Desktop",
		NULL
	};
	int missing = 0;
	int i;

	for (i = 0; required[i] != NULL; i += 1)
	{
		if (!path_exists(required[i]))
		{
			launcher_log("missing: %s", required[i]);
			missing += 1;
		}
	}

	if (missing > 0)
	{
		launcher_log(
			"%d required item(s) missing. Run tools/package.py against your own "
			"Celeste installation and copy the result to %s",
			missing, DATA_ROOT
		);
		return 1;
	}
	return 0;
}

/* The newlib heap, declared rather than defaulted.
 *
 * vitasdk reserves 128 MiB for malloc when this is not defined
 * (share/gcc-arm-vita-eabi/samples/newlib_heapsize_ctrl), and that comes out of
 * the same USER_RW partition sceGxmCreateRenderTarget needs for its own driver
 * memory. On hardware that call fails with SCE_GXM_ERROR_OUT_OF_MEMORY asking for
 * only 944K, with free USER_RW reported as -2048K -- so the partition is the
 * constraint, not the request.
 *
 * 96 MiB. The round trip to 128 and back is worth recording.
 *
 * Reducing this to 96 MiB freed exactly 32768 K of USER_RW (115712 K -> 148480 K,
 * confirming the reservation is taken up front) and that unblocked
 * sceGxmCreateRenderTarget, which had been failing for want of 944 K. But the
 * memory came out of malloc's pocket, and Mono's JIT allocates its per-method
 * mempools there: the next hardware fault landed in mono_regstate_new called from
 * mini_method_compile, with the code manager reporting no failure and only 128 K of
 * its 4 MiB slab used -- i.e. not executable memory, but ordinary malloc.
 *
 * Restoring 128 MiB was tried on the theory that GXM no longer needed the 32 MiB,
 * since its two large consumers had moved to CDRAM. That failed:
 * sceGxmCreateRenderTarget went back to 0x805B0002. The reason is that the failing
 * allocation is GXM's OWN driver memblock (driverMemBlock is SCE_UID_INVALID_UID),
 * which comes from USER_RW and no pool choice of ours can relocate.
 *
 * So the heap size was never the real problem. USER_RW is about 241 MiB, this
 * reservation takes 96, and SGen then grows into essentially all of the rest,
 * leaving the graphics driver nothing -- free USER_RW was measured at -2048K by the
 * time the device was created. The fix is to bound SGen (max-heap-size in
 * MONO_GC_PARAMS, see mono_boot.c) rather than to keep trading this number against
 * the driver.
 *
 * MEASURED, and then cut from 96 MiB to 32. The watchdog now reports demand
 * against this reserve (see the c-heap line), and on a run that loads all of
 * Celeste's startup content it reads:
 *
 *     c-heap: 4461 KiB in use of 6040 KiB taken (reserve is 98304 KiB)
 *
 * 4.4 MiB of 96. The whole reserve is one memblock taken at startup whether it is
 * touched or not, so 91 MiB of the contended USER_RW partition was being held
 * idle -- while textures failed to allocate and Mono's lock-free allocator could
 * not get 16 KiB. "96 MiB stays because it is the value at which graphics init
 * works" was true and misleading: init worked at 96 because dropping from 128
 * freed 32 MiB for the driver, not because the heap needed 96.
 *
 * CUT AGAIN, 32 -> 24 MiB, on a second measurement. With Celeste's full content
 * loading, the watchdog reports
 *
 *     c-heap 14098K/32768K
 *
 * so 14 MiB in use of 32 reserved. The whole reserve is taken as one memblock out of
 * the partition the managed heap is starving in, so the unused half is 8 MiB held
 * against nothing while map decode runs out of memory a few seconds later. 24 MiB
 * keeps ~10 MiB of headroom over the observed peak, which is the same margin the
 * 32 MiB figure had over its own (smaller) measurement.
 *
 * If the c-heap line ever approaches this, raise it: that is what it is printed for.
 *
 * 32 MiB was roughly 7x the peak observed at the time. It is deliberately not 8: FMOD, SDL,
 * FNA3D and the GXM driver all malloc from here, the measurement above stops at
 * content load rather than gameplay, and arena was still creeping upward when it
 * was taken. If the c-heap line ever approaches the reserve, raise this -- that
 * is what it is printed for.
 *
 * The smoketest sets 128 MiB explicitly, which is why it never hit this. */
/* Broad inlining needed 32 MiB to compile the level but provided no FPS gain.
 * Keep the normal arena: the sprite fast path uses about 10 MiB live, and the
 * saved 8 MiB matters for level transitions with CDRAM render targets enabled. */
unsigned int _newlib_heap_size_user = 24 * 1024 * 1024;

/* Ask for the clocks a game is entitled to.
 *
 * MEASURED REASON THIS EXISTS, AND IT IS A MISTAKE THAT COST REAL CONCLUSIONS.
 * The port never set a clock frequency in its life. The Vita boots its cores
 * well below maximum and raises them only when an application asks; retail games
 * ask for ARM 444 / BUS 222 / GPU 222 in their startup path. So every performance
 * number this port has ever produced was taken at whatever frequency the system
 * happened to be running, which depends on recent load and thermals rather than
 * on anything about the port.
 *
 * That is not a theory. The same four-cut configuration measured 29.0 fps across
 * three separate phases, then measured 20.0 fps -- same build behaviour, same 10
 * draws in 5 scenes, same 1.68 Mpix, same driver call counts -- with the entire
 * 14.5 ms difference sitting in the wait for the GPU. The one event between the
 * two was a reboot of the console, which reset the governor.
 *
 * A drifting clock does not merely make the port slow, it makes every A/B
 * unsound: two arms measured minutes apart can differ by 45% for reasons that
 * have nothing to do with the arm. Pinning the clocks is therefore a
 * prerequisite for the measurement harness to mean anything, quite apart from
 * being free frame rate.
 *
 * The before/after values are logged because "we asked" and "it took effect" are
 * different claims, and this port has confused them before. */
static void
pin_clocks(void)
{
	int armBefore = scePowerGetArmClockFrequency();
	int busBefore = scePowerGetBusClockFrequency();
	int gpuBefore = scePowerGetGpuClockFrequency();
	int rcArm, rcBus, rcGpu, rcXbar;

	rcArm  = scePowerSetArmClockFrequency(444);
	rcBus  = scePowerSetBusClockFrequency(222);
	rcGpu  = scePowerSetGpuClockFrequency(222);
	rcXbar = scePowerSetGpuXbarClockFrequency(166);

	launcher_log("clocks: arm %d->%d MHz, bus %d->%d, gpu %d->%d "
	           "(rc arm=%d bus=%d gpu=%d xbar=%d)",
	           armBefore, scePowerGetArmClockFrequency(),
	           busBefore, scePowerGetBusClockFrequency(),
	           gpuBefore, scePowerGetGpuClockFrequency(),
	           rcArm, rcBus, rcGpu, rcXbar);
}

/* Load the official FMOD modules, if the player supplied libfmodstudio.suprx.
 *
 * READ THE MODULE, DO NOT INFER IT. Everything below comes from
 * tools/read-vita-prx.py, which decompresses a decrypted SELF and parses its
 * SceModuleInfo. Four separate inferences were wrong before that tool existed, and
 * every one of them presented as the same opaque MODULEMGR_NO_LIB:
 *
 *   The file looked encrypted. `strings` finds no FMOD names in it, so it seemed
 *   the decryption had failed. It had not. SELF segments are zlib-COMPRESSED
 *   independently of encryption, so a perfectly decrypted module still shows ~7.95
 *   bits/byte and no readable text. The real test is segment_info.encryption,
 *   where 1 means encrypted and 2 means plain -- the user's copy is 2, while every
 *   stock module under vs0: is 1.
 *
 *   The library name was inferred from gdash-vita's `-lfmodstudio_stub` link line.
 *   That names the stub ARCHIVE. The module is "FMODStudio" and the library it
 *   exports is "libfmodstudio" -- so the guess produced library NID 0xFC9A0528
 *   against the real 0x332D83BB, and since imports resolve by library NID all 478
 *   symbols would have failed to bind even once the module loaded.
 *
 *   libfios2 and libult were loaded on the theory that a retail FMOD title's
 *   sce_module listed them. FMOD's import table names neither SceFios2 nor SceUlt.
 *   Both are gone; see load_fmod_modules for the list that replaced them.
 *
 *   The remaining gap was assumed to be another module to name. It was not: the
 *   missing pieces were SceNet and SceAudiodecUser, which need
 *   sceSysmoduleLoadModule because sceKernelLoadStartModule does not resolve a
 *   dependency chain -- it only binds against what is already resident.
 *
 * MANUAL LOADING IS THE MECHANISM. Putting the modules in the app's sce_module/
 * did nothing: a diagnostic build listed the 14 modules in the process and
 * libfmodstudio was not among them, with 0 of 478 imports bound. sce_module/ is
 * not auto-loaded for homebrew.
 *
 * FAILURE IS NOT FATAL. The FMOD stubs are weak imports, so if any of this fails
 * every entry stays NULL and vita_dl's resolver keeps handing out src/fmodvita's
 * implementation. That is the whole reason the fallback exists.
 *
 * Runs before Mono starts, because the P/Invoke resolver reads the binding state
 * the first time Celeste asks for an FMOD entry point. */
/* Is a linked import stub actually patched by a module loaded LATER?
 *
 * This is the one thing about the design that is not yet established, and it decides
 * whether the approach can work at all. The Vita's module manager resolves a module's
 * imports when that module is started -- and this app starts long before it calls
 * sceKernelLoadStartModule on libfmodstudio. If unresolved weak imports are never
 * revisited, the stubs stay unpatched no matter how cleanly the module loads, and the
 * official path would have to be reached some other way (the module resident before
 * our own start, rather than pulled in from main).
 *
 * Rather than reason about it, look: dump the stub's words before and after the load.
 * The bytes change if and only if the loader bound it. Reading our own module's text
 * is safe; CALLING an unbound stub would not be, which is exactly why this measures
 * instead of trying. */
extern void fmodreal_FMOD_Studio_System_Create (void);

static void
dump_fmod_stub(const char *when)
{
	const volatile unsigned int *p =
		(const volatile unsigned int *) (uintptr_t) &fmodreal_FMOD_Studio_System_Create;

	launcher_log("fmod: stub %-6s @%p: %08X %08X %08X %08X", when, (void *) p,
	             p[0], p[1], p[2], p[3]);
}

static void
load_fmod_modules(void)
{
	/* Marked optional below: a dependency that is genuinely not needed will report
	 * already-loaded or fail harmlessly. Only libfmodstudio itself failing means the
	 * official path is unavailable.
	 *
	 * WHAT THIS LIST IS. Not guesswork any more: tools/read-vita-prx.py decompresses
	 * the module and reads its import table, which names every library that must
	 * ALREADY be resident before the load can succeed:
	 *
	 *   SceAudio  SceAudioIn  SceSysmodule  SceLibKernel  SceIofilemgr  SceThreadmgr
	 *       -- resident in every process; nothing to do
	 *   SceLibc  SceLibm  SceLibstdcxx
	 *       -- all three come from the single vs0:sys/external/libc.suprx
	 *   SceNet (18 functions)  SceAudiodecUser (6)
	 *       -- must be brought in by sysmodule
	 *
	 * WHY sceKernelLoadStartModule IS NOT ENOUGH FOR THOSE TWO. It does not load a
	 * module's dependencies recursively; it only resolves imports against what is
	 * already in the process, and reports any shortfall as a bare MODULEMGR_NO_LIB
	 * naming neither library nor symbol. That is exactly what happened for hours:
	 * libfios2 loads by path because everything IT needs is resident, libc then loads
	 * because libfios2 supplied the one library it was missing, and libult failed for
	 * the same reason FMOD did -- an unmet dependency of its own that nothing in this
	 * list provides. sceSysmoduleLoadModule is the system's own path and does resolve
	 * a chain, which is why the two libraries with their own dependencies come in
	 * that way.
	 *
	 * MIND THE TRANSITIVE CHAIN. FMOD imports neither SceFios2 nor SceUlt, and a first
	 * pass at this list dropped libfios2 on that basis. Wrong: libc.suprx itself
	 * imports SceFios2 (14 functions), so removing libfios2 made LIBC start failing
	 * NO_LIB where it had loaded cleanly before. Read every link of the chain, not
	 * just the last one:
	 *
	 *   libfios2.suprx -> exports SceFios2, needs only resident kernel libraries
	 *   libc.suprx     -> exports SceLibc/SceLibm/SceLibstdcxx, needs SceFios2
	 *   libfmodstudio  -> needs SceLibc, SceLibm, SceLibstdcxx, SceNet, SceAudiodecUser
	 *
	 * libult really is gone: nothing in that chain imports SceUlt.
	 *
	 * SceNet is needed only because FMOD Studio links its live-update profiler; the
	 * module has to be resident for the import to bind, but nothing ever calls
	 * sceNetInit.
	 *
	 * Marked optional where a failure is survivable: if SceNet or the codec really
	 * are unnecessary on this firmware the FMOD load will still succeed, and if they
	 * are necessary the FMOD load fails and the fallback takes over. */
	static const struct { int id; const char *name; const char *provides; } sysmods[] = {
		{ SCE_SYSMODULE_NET,       "SCE_SYSMODULE_NET",       "SceNet" },
		{ SCE_SYSMODULE_AUDIOCODEC, "SCE_SYSMODULE_AUDIOCODEC", "SceAudiodecUser" },
	};
	static const struct { const char *path; int required; const char *provides; } mods[] = {
		{ "vs0:sys/external/libfios2.suprx", 0, "SceFios2 (needed by libc)" },
		{ "vs0:sys/external/libc.suprx", 0, "SceLibc, SceLibm, SceLibstdcxx" },
		{ "ux0:data/Celeste/fmod/libfmodstudio.suprx", 1, "libfmodstudio" },
	};
	unsigned int i;

	if (path_exists(DATA_ROOT "/no-official-fmod.txt"))
	{
		launcher_log("fmod: no-official-fmod.txt present; not loading the official "
		             "modules");
		return;
	}
	if (!path_exists("ux0:data/Celeste/fmod/libfmodstudio.suprx"))
	{
		/* Not an error: the player simply has not supplied it. Said once, at info
		 * level, because "audio sounds different from a real Celeste" is otherwise
		 * hard to explain from a log. */
		launcher_log("fmod: ux0:data/Celeste/fmod/libfmodstudio.suprx not present; "
		             "using the built-in audio engine");
		return;
	}

	for (i = 0; i < sizeof(sysmods) / sizeof(sysmods[0]); i += 1)
	{
		int rc = sceSysmoduleLoadModule(sysmods[i].id);

		if (rc < 0)
		{
			launcher_log("fmod: %s failed: 0x%08X (provides %s) -- continuing; the "
			             "FMOD load will say whether it mattered",
			             sysmods[i].name, (unsigned int) rc, sysmods[i].provides);
			continue;
		}
		launcher_log("fmod: %s loaded (provides %s)", sysmods[i].name,
		             sysmods[i].provides);
	}

	for (i = 0; i < sizeof(mods) / sizeof(mods[0]); i += 1)
	{
		int status = 0;
		SceUID id = sceKernelLoadStartModule(mods[i].path, 0, NULL, 0, NULL,
		                                     &status);

		if (id < 0)
		{
			/* 0x8002D002 (IN_USE) means it is already loaded, which is a success
			 * for our purposes -- the system may well have libc up already. */
			if ((unsigned int) id == 0x8002D002u)
			{
				launcher_log("fmod: %s already loaded", mods[i].path);
				continue;
			}
			launcher_log("fmod: %s failed to load: 0x%08X (status 0x%08X)%s",
			             mods[i].path, (unsigned int) id, (unsigned int) status,
			             mods[i].required
			                 ? " -- falling back to the built-in engine"
			                 : " (optional, continuing)");
			if (mods[i].required)
			{
				return;
			}
			continue;
		}
		launcher_log("fmod: %s loaded (modid 0x%08X, provides %s)", mods[i].path,
		             (unsigned int) id, mods[i].provides);
	}
}

int main(int argc, char **argv)
{
#ifndef CV_VENEZIA_TEST_APP
	/* First-run conversion runs before FMOD, SDL or Mono starts, in its own
	 * executable. Existing PC-prepared installations keep their normal path.
	 * Hold R at launch to check/rebuild an existing on-device preparation. */
	{
		SceCtrlData pad;
		int source = path_exists(DATA_ROOT "/source/Celeste.exe");
		int ready = 0;
		char stamp[CV_SETUP_STAMP_BYTES];
		FILE *f = fopen(DATA_ROOT "/.assetprep/complete", "rb");
		if (f) {
			ready = fread(stamp, 1, sizeof(stamp), f) == sizeof(stamp) &&
			        memcmp(stamp, CV_SETUP_CURRENT, sizeof(stamp)) == 0 && fgetc(f) == EOF;
			fclose(f);
		}
		memset(&pad, 0, sizeof(pad));
		sceCtrlPeekBufferPositive(0, &pad, 1);
		if (!path_exists(DATA_ROOT "/Celeste.exe") || !path_exists(DATA_ROOT "/FNA.dll") ||
		    !path_exists(DATA_ROOT "/Content") || path_exists(DATA_ROOT "/.assetprep/in-progress") ||
		    (source && (!ready || (pad.buttons & SCE_CTRL_RTRIGGER))))
		{
			int rc = sceAppMgrLoadExec("app0:celeste-prepare.self", NULL, NULL);
			launcher_log("asset preparation could not start: 0x%08X; reinstall the complete VPK", (unsigned int) rc);
			sceKernelExitProcess(1);
			return 1;
		}
	}
#endif
	pin_clocks();
	dump_fmod_stub("before");
	load_fmod_modules();
	dump_fmod_stub("after");
	/* Celeste's own Main understands these, which is how it sets
	 * FNA3D_FORCE_DRIVER and its button legend. Using the game's own flags is
	 * more robust than reaching around them.
	 *
	 * --gui ps4 is the DualShock legend: cross, circle, square, triangle, which
	 * are the Vita's own buttons. Without it the game asks the controller's
	 * VID/PID (Input.GuiInputPrefix -> GamePad.GetGUIDEXT) and falls back to the
	 * Xbox glyphs for anything it does not recognise, so every prompt in the game
	 * would tell a Vita player to press A. Celeste ships the ps4 set in its own
	 * Gui atlas, under controls/ps4, so this costs nothing. */
	char *gameArgs[] = {
		"Celeste.exe", "--graphics", "GXM", "--gui", "ps4", NULL
	};
	int result;

	(void) argc;
	(void) argv;

	/* Unbuffered stdout/stderr.
	 *
	 * Neither is a terminal here, so newlib buffers them fully: a printf ending
	 * in a newline does NOT flush, and abort() then discards the buffer. That is
	 * exactly the case that matters -- Mono's crash handler prints why it is
	 * dying and immediately aborts -- so every one of those messages was being
	 * thrown away. _write below captures whatever gets flushed; this makes that
	 * "immediately". */
	setvbuf(stdout, NULL, _IONBF, 0);
	setvbuf(stderr, NULL, _IONBF, 0);

	/* Before anything else, including the log: the idle timers are already
	 * running when we get here, and every millisecond of startup that is not
	 * covered is a millisecond the console counts towards a suspend. The
	 * synchronous tick means they are reset even if the thread below cannot be
	 * created. */
	sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
	{
		SceUID ka = sceKernelCreateThread("cv_keepawake", keepawake_thread,
		                                  0x40, 0x1000, 0, 0, NULL);
		if (ka >= 0)
		{
			sceKernelStartThread(ka, 0, NULL);
		}
	}

	launcher_log("starting");

	if (!path_exists(DATA_ROOT))
	{
		sceIoMkdir("ux0:data", 0777);
		sceIoMkdir(DATA_ROOT, 0777);
	}

	if (verify_game_files() != 0)
	{
		/* Leave the log behind and exit cleanly rather than hanging on a black
		 * screen; the player can read ux0:data/Celeste/launcher.log. */
		sceKernelExitProcess(1);
		return 1;
	}

	/* Make the game directory the working directory.
	 *
	 * Celeste resolves content as a relative path -- ContentManager.RootDirectory
	 * is "Content" -- so it is the current directory that decides where
	 * Content/Monocle/MonocleDefault.xnb is looked for. Left as whatever the
	 * loader started us in, that resolved to "app0:/app0:/app0:/Content/..." and
	 * every asset load failed.
	 *
	 * Setting it here rather than from managed code because it has to be right
	 * before the first content load, and Celeste does not set it itself. */
	if (chdir(DATA_ROOT) != 0)
	{
		launcher_log("warning: chdir(%s) failed; content paths will not resolve",
		             DATA_ROOT);
	}
	else
	{
		char cwd[256];
		if (getcwd(cwd, sizeof(cwd)) != NULL)
		{
			launcher_log("working directory: %s", cwd);
		}
	}

	/* Opt in to a coredump on a cooperative-suspend failure.
	 *
	 * That failure is fatal either way; the difference is whether the dump
	 * records the stuck thread's PC, which is the piece still missing from
	 * docs/mono-port.md weakness 0 and which an abort does not leave behind.
	 * Gated on a file so a player gets a clean abort instead of megabytes of
	 * dump they cannot use. */
	if (path_exists(DATA_ROOT "/dump-on-suspend-failure.txt"))
	{
		vita_thread_set_fault_on_suspend_failure(1);
		launcher_log("suspend-failure coredumps enabled "
		             "(dump-on-suspend-failure.txt present)");
	}

	sceIoMkdir(DATA_ROOT "/shadercache", 0777);
	sceIoMkdir(DATA_ROOT "/Saves", 0777);

	SDL_SetMainReady();
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK | SDL_INIT_GAMECONTROLLER) != 0)
	{
		launcher_log("SDL_Init failed: %s", SDL_GetError());
		sceKernelExitProcess(1);
		return 1;
	}

	/* Belt and braces: FNA3D reads this hint directly, and SDL hints fall back
	 * to the environment, so the driver is pinned whichever path FNA takes. */
	SDL_SetHint("FNA3D_FORCE_DRIVER", "GXM");
	/* Celeste drives audio through FMOD, so FNA's own audio stack is dead
	 * weight and its absence should not be treated as an error. */
	SDL_setenv("FNA_AUDIO_DISABLE_SOUND", "1", 1);

	/* Diagnostics go through monovita_set_log, not the standard streams.
	 * Redirecting them onto the log file with freopen() reports success on this
	 * platform and then silently discards every write, so it bought nothing and
	 * left two handles appending to one file. */
	/* Route FNA3D's logging -- which is where the whole GXM driver reports from
	 * -- into the same log.
	 *
	 * The smoketest does this and the launcher did not, so every message the
	 * graphics driver produced was discarded here. That is not a small gap: it
	 * hides shader compilation failures, surface errors and the driver's own
	 * diagnostics at exactly the point the game starts using it. FNA also calls
	 * FNA3D_HookLogFunctions itself later; whichever runs last wins, and either
	 * destination is fine as long as one of them exists. */
	FNA3D_HookLogFunctions(fna3d_log_info, fna3d_log_warn, fna3d_log_error);

	/* Same problem, same fix, for audio.
	 *
	 * fmodvita defaults to stderr, which on this platform is discarded -- so the
	 * whole audio layer was silent about itself, including the mixer's report
	 * that it could not open a port. Nothing about audio was diagnosable from a
	 * device run, which is a poor position to be in for the one subsystem that
	 * cannot be checked with a screenshot. */
	fv_set_log(fmodvita_log_line);

	monovita_set_log(runtime_log_line);
	launcher_log("booting the runtime (log sink installed)");
	/* Two roots, deliberately: the runtime's own managed files come from inside
	 * the VPK (app0:), the game's from wherever the player copied it. */
	{
		SceUID wd = sceKernelCreateThread("cv_watchdog", watchdog_thread,
		                                  0x40, 0x2000, 0, 0, NULL);
		if (wd >= 0)
		{
			g_last_log_us = sceKernelGetProcessTimeWide();
			sceKernelStartThread(wd, 0, NULL);
			launcher_log("watchdog armed (%ds stall -> deliberate fault)",
			             (int) (WATCHDOG_STALL_US / 1000000));
		}
		else
		{
			launcher_log("warning: could not start the watchdog thread");
		}
	}

	/* Does this platform's stat() distinguish files?
	 *
	 * Mono emulates Windows file sharing, and its bookkeeping is keyed on
	 * (st_dev, st_ino) -- see share_allows_open in w32file-unix.c. If sceIo has
	 * no inodes to report, every file looks like the same file, and opening one
	 * while another is open is refused as a sharing violation. Celeste's save
	 * does exactly that: it copies the verified backup over the live file, and
	 * the copy fails with "Sharing violation", leaving a 0-byte save.
	 *
	 * Two stats and a log line settle whether that is the mechanism. Cheap
	 * enough to keep: if a future SDK starts reporting inodes, this says so. */
	{
		struct stat a, b;
		int ra = stat(DATA_ROOT "/Celeste.exe", &a);
		int rb = stat(DATA_ROOT "/FNA.dll", &b);
		launcher_log(
			"stat: Celeste.exe -> rc=%d dev=%llu ino=%llu | FNA.dll -> rc=%d"
			" dev=%llu ino=%llu%s",
			ra, (unsigned long long) a.st_dev, (unsigned long long) a.st_ino,
			rb, (unsigned long long) b.st_dev, (unsigned long long) b.st_ino,
			(ra == 0 && rb == 0 && a.st_ino == b.st_ino)
				? "  -- IDENTICAL: Mono's share table cannot tell files apart"
				: ""
		);
	}

	/* The memory budget before the runtime touches anything.
	 *
	 * Hardware showed USER_RW already over-subscribed by the time the graphics
	 * driver asked for 2 MB, with CDRAM untouched -- but not what had consumed it.
	 * Sampling here, before Mono reserves its heap and JIT slabs, gives the other
	 * end of the ramp, so the difference is attributable rather than guessed. The
	 * launcher's once-a-minute status line reports the same three figures later. */
	{
		SceKernelFreeMemorySizeInfo mem;
		mem.size = sizeof(mem);
		if (sceKernelGetFreeMemorySize(&mem) == 0)
		{
			launcher_log("free memory before the runtime starts: "
			             "USER_RW %dK, CDRAM %dK, phycont %dK",
			             (int) (mem.size_user / 1024),
			             (int) (mem.size_cdram / 1024),
			             (int) (mem.size_phycont / 1024));
		}
	}

	/* Optional: interpret instead of JIT, to take code emission out of the picture.
	 *
	 * Once the memory and graphics blockers were cleared, every hardware run faulted
	 * inside method compilation -- mini_method_compile twice, and ARM trampoline
	 * emission on a second thread. That is the region weakness 1 in
	 * docs/mono-port.md predicted would break: this port's VM-domain handling is
	 * taken from header documentation and has never been measured on silicon, and
	 * the emulator does not enforce those semantics at all.
	 *
	 * The interpreter never emits code, so it tests that boundary without touching
	 * it. If the run gets further with this file present, the fault is in the JIT,
	 * the code manager or the VM domain; if it faults identically, all three are
	 * cleared and the cause is elsewhere. mono_boot.h recommends exactly this for a
	 * suspected codegen bug.
	 *
	 * It costs 5-10x in speed, so this is a diagnostic and a fallback, not a
	 * shipping default. Gated on a file for the same reason the other diagnostics
	 * are: a player gets the JIT. */
	if (path_exists(DATA_ROOT "/use-interpreter.txt"))
	{
		monovita_set_interp_mode(MONOVITA_INTERP_ALL);
		launcher_log("interpreter selected (use-interpreter.txt present); "
		             "expect 5-10x slower managed code");
	}

	launcher_log("calling monovita_run(runtime=%s, game=%s)", RUNTIME_ROOT, DATA_ROOT);
	/* Stop audio on EVERY exit path, not just the one that returns here.
	 *
	 * The teardown below only runs when monovita_run returns. It does not, when
	 * something calls exit() -- a Mono g_error, a glib assertion, the runtime
	 * giving up -- and the CRT then frees the newlib heap while the FMOD mixer
	 * thread is still decoding out of it. Three consecutive coredumps caught that:
	 * sceKernelFreeMemBlock via _free_vita_heap on one thread,
	 * vorbis_book_decodevv_add or mdct_backward on another. atexit handlers run
	 * before the CRT's heap epilogue, so registering here covers the exit() paths
	 * that never reach the code below.
	 *
	 * It also makes the exit ITSELF visible. None of those three dumps had a log
	 * line explaining why the process was going away, so each one described the
	 * aftermath and not the cause -- and two rounds of diagnosis were spent
	 * reading them. The line this handler writes is that missing evidence.
	 *
	 * abort() bypasses atexit, so this does not cover a hard abort. The dumps show
	 * _free_vita_heap running, which is the exit() epilogue rather than abort, so
	 * the exit paths seen so far are covered. */
	atexit(launcher_atexit);

	result = monovita_run(RUNTIME_ROOT, DATA_ROOT, 5, gameArgs);

	/* Orderly teardown, in this order, before the CRT runs.
	 *
	 * sceKernelExitProcess below lets the CRT free the newlib heap, and two
	 * coredumps caught it doing so while the FMOD mixer thread was still inside
	 * Vorbis decode using memory from that heap -- sceKernelFreeMemBlock via
	 * _free_vita_heap on one thread, vorbis_book_decodevv_add on another. That is
	 * a use-after-free, and it also ruins diagnosis: a dump from teardown says
	 * nothing about why the process exited, so two attempts to diagnose an
	 * unrelated stall were reading the aftermath.
	 *
	 * Audio first because it is the thread that touches the heap. The helpers only
	 * sleep and log, but the watchdog logs, and logging during heap teardown is
	 * the same hazard in miniature. */
	launcher_log("shutting down: stopping audio, then the helper threads");
	fmodvita_stop_audio();
	g_helpers_run = 0;
	/* One tick longer than the watchdog's own period, so both helpers have left
	 * their loops rather than merely been asked to. */
	sceKernelDelayThread(2500 * 1000);
	launcher_log("shutdown complete; exiting with %d", result);
	launcher_log("runtime returned %d", result);

	SDL_Quit();
	sceKernelExitProcess(result);
	return result;
}
