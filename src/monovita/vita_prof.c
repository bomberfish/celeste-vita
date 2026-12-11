/* vita_prof.c -- a sampling profiler for managed code, without signals.
 *
 * WHY THIS EXISTS. The gameplay frame is 27-30 ms of Celeste and Mono against
 * 14-18 ms of GPU and 5-8 ms of this port's driver, and LEVELS LOAD is 28 seconds
 * of almost pure managed CPU. That is the largest cost in the port by a wide
 * margin, and the port has a working mechanism for replacing individual managed
 * methods (see install_content_hook), so the only thing missing is knowing WHICH
 * methods to replace. Guessing has an unbroken losing record in this project.
 *
 * WHY NOT MONO'S OWN SAMPLER. mono_profiler_enable_sampling exists in this build,
 * but mono_runtime_setup_stat_profiler is a stub here that prints
 * "WARNING: mono_runtime_setup_stat_profiler() called!" and returns -- the real
 * implementation needs POSIX real-time signals, which this platform does not have.
 * Sampling from another thread would need a way to read a running thread's PC,
 * which the port also has no supported route to.
 *
 * WHAT THIS DOES INSTEAD. Mono is built here with full cooperative suspend, which
 * means every managed thread polls a safepoint constantly -- that is how
 * stop-the-world works at all. A poll knows its own return address, so the thread
 * can sample ITSELF: every Nth poll, record the caller's address. No signals, no
 * cross-thread register reads, no platform support required.
 *
 * The bias is worth stating: samples land only where safepoints are, which is loop
 * back-edges and call sites. That finds hot methods, which is the question being
 * asked. It would not find a hot straight-line block inside one method.
 *
 * Addresses are resolved to methods only when the report is produced, so the
 * sampling path itself is a counter, a compare and a store.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>

extern void monovita_logf (const char *fmt, ...);

/* Resolved lazily by the report, declared here to keep this file free of Mono's
 * internal headers. */
void*       mono_jit_info_table_find (void *domain, void *addr);
void*       mono_jit_info_get_method (void *ji);
char*       mono_method_full_name (void *method, int signature);
void*       mono_domain_get (void);
void        mono_free (void *);

#define VP_SLOTS      2048        /* distinct addresses tracked */
#define VP_EVERY      64          /* sample one poll in this many */

typedef struct { void *ip; uint32_t hits; } VpSlot;

static VpSlot   g_slots[VP_SLOTS];
static uint32_t g_pollCount;
static uint32_t g_sampleCount;
static uint32_t g_missed;         /* samples dropped because the table was full */
static int      g_on;

/* ---- timer-driven sampling (prof-sample.txt) ------------------------------
 * Healthy managed code never polls a pending safepoint, so the poll sampler
 * above sees nothing in steady play. Here a timer thread raises Mono's global
 * poll flag about once a millisecond; the next safepoint poll on the game thread
 * (every loop back-edge and method entry, JIT and AOT alike) lands in
 * vita_prof_tick, which scans its own stack for the nearest return addresses in
 * JIT/AOT code. The report resolves them to methods and charges each sample to
 * the first non-wrapper method ("self") and its caller. The flag is dropped
 * again after 200 us unless a real stop-the-world is using it. */
#define VP_RING 8192
#define VP_DEPTH 32
extern volatile size_t mono_polling_required;
extern int vita_codeman_contains_nolock (uintptr_t p);
static uintptr_t g_ring[VP_RING][VP_DEPTH];
static volatile uint32_t g_ringHead;
static volatile int g_timerMode, g_sampleReq, g_globalSuspend;
static SceUID g_target;
static uintptr_t g_stackTop;   /* the scan must not read past the target's stack */

void vita_prof_global_suspend (int active) { g_globalSuspend = active; __sync_synchronize (); }

static int g_startDelayS = 60;
static char g_focus[64];   /* prof-sample.txt "focus <method substring>" */

static int
vp_sampler (SceSize args, void *argp)
{
	(void) args; (void) argp;
	/* Start after loading: raising the poll flag during startup JIT work crashed
	 * the compiler twice (cause not yet understood), and loading is not what is
	 * being measured. prof-sample.txt may hold "delay <seconds>". */
	sceKernelDelayThread ((SceUInt) g_startDelayS * 1000000u);
	monovita_logf ("prof: timer sampling started");
	for (;;) {
		sceKernelDelayThread (1000);
		g_sampleReq = 1;
		__sync_synchronize ();
		mono_polling_required = 1;
	}
	return 0;
}

/* Drop the poll flag again without losing a stop-the-world that raced in: the
 * collector sets g_globalSuspend before the flag, so re-check after clearing. */
static void
vp_lower_flag (void)
{
	if (g_globalSuspend)
		return;
	mono_polling_required = 0;
	__sync_synchronize ();
	if (g_globalSuspend)
		mono_polling_required = 1;
}

static void
vp_timer_tick (void)
{
	uintptr_t *sp = (uintptr_t *) __builtin_frame_address (0);
	uintptr_t *row;
	int depth = 0, i;
	if (!g_sampleReq || sceKernelGetThreadId () != g_target)
		return;
	g_sampleReq = 0;
	vp_lower_flag ();
	row = g_ring[g_ringHead % VP_RING];
	for (i = 0; i < 4096 && depth < VP_DEPTH && (uintptr_t) &sp[i] < g_stackTop; i++) {
		uintptr_t w = sp[i];
		if (w > 0x80000000u && vita_codeman_contains_nolock (w) && (depth == 0 || row[depth - 1] != w))
			row[depth++] = w;
	}
	while (depth < VP_DEPTH)
		row[depth++] = 0;
	g_ringHead += 1;
	g_sampleCount += 1;
}

void vita_prof_enable (int on)
{
	SceUID fd;
	g_on = on;
	if (!on || g_timerMode)
		return;
	fd = sceIoOpen ("ux0:data/Celeste/prof-sample.txt", SCE_O_RDONLY, 0777);
	if (fd < 0)
		return;
	{
		char buf[128] = { 0 };
		int d;
		sceIoRead (fd, buf, sizeof (buf) - 1);
		if (sscanf (buf, "delay %d", &d) == 1 && d >= 0)
			g_startDelayS = d;
		{
			const char *f = strstr (buf, "focus ");
			if (f) {
				sscanf (f + 6, "%63s", g_focus);
				monovita_logf ("prof: focusing on samples under '%s'", g_focus);
			}
		}
	}
	sceIoClose (fd);
	g_target = sceKernelGetThreadId ();   /* enabled from the game's main thread */
	{
		SceKernelThreadInfo info;
		memset (&info, 0, sizeof (info));
		info.size = sizeof (info);
		if (sceKernelGetThreadInfo (g_target, &info) < 0 || !info.stack)
			return;
		g_stackTop = (uintptr_t) info.stack + (uintptr_t) info.stackSize;
	}
	g_timerMode = 1;
	SceUID th = sceKernelCreateThread ("vp_sampler", vp_sampler, 0x10000100, 0x2000, 0, 0x20000, NULL);
	if (th >= 0)
		sceKernelStartThread (th, 0, NULL);
	monovita_logf ("prof: timer sampling of thread 0x%08x at ~1 kHz (prof-sample.txt)", (unsigned) g_target);
}
int  vita_prof_enabled (void)  { return g_on; }

/* Called from the safepoint poll. Must stay trivial: it runs on every managed
 * thread, constantly, and anything expensive here changes what it measures. */
void
vita_prof_tick (void *ip)
{
	uint32_t i, h;

	if (!g_on)
		return;
	if (g_timerMode) {
		vp_timer_tick ();
		return;
	}
	if ((++g_pollCount % VP_EVERY) != 0)
		return;

	g_sampleCount += 1;

	/* Open addressing on the address itself; the table is small and the hot set
	 * is smaller, so this settles into a handful of probes. */
	h = (uint32_t) (((uintptr_t) ip >> 2) * 2654435761u) % VP_SLOTS;
	for (i = 0; i < 16; i += 1) {
		uint32_t k = (h + i) % VP_SLOTS;

		if (g_slots[k].ip == ip) { g_slots[k].hits += 1; return; }
		if (g_slots[k].ip == NULL) {
			g_slots[k].ip = ip;
			g_slots[k].hits = 1;
			return;
		}
	}
	g_missed += 1;
}


/* Should the sampler resolve IPs to method names?
 *
 * DEFAULT OFF, AND THAT IS A SAFETY DECISION, NOT A PERFORMANCE ONE.
 * mono_jit_info_table_find takes Mono's own locks. This report is called from the
 * launcher's watchdog thread -- the thread whose entire job is to notice that Mono has
 * deadlocked and force a coredump. A frozen run's dump showed exactly the resulting
 * failure:
 *
 *     --- thread [CVSM00001]   pc sceKernelDelayThread
 *         lr vita_thread_gc_safe_code_lock <- write_lock <- vita_codeman_begin_write
 *            <- mono_arch_build_imt_trampoline
 *     --- thread [cv_watchdog]
 *         lr mono_jit_info_table_find_internal
 *
 * The main thread was stuck waiting for the code-write lock inside IMT trampoline
 * construction, and the watchdog was stuck inside Mono trying to print a profiler
 * line -- so nothing detected the deadlock, nothing faulted deliberately, and two
 * separate freezes produced no diagnostic output at all.
 *
 * Raw addresses still give the useful part (which IPs are hot, and how
 * concentrated), and they cannot block. Names are available by creating
 * prof-symbols.txt, which is worth doing only when the runtime is known healthy. */
static int
vp_symbols_wanted (void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded) {
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/prof-symbols.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			sceIoClose (fd);
			on = 1;
			monovita_logf ("prof: prof-symbols.txt present -- the sampler will "
			               "resolve method names, which enters Mono from the "
			               "watchdog thread and can hang it if Mono is wedged");
		}
	}
	return on;
}

/* Top methods by sample count, resolved now rather than during sampling. */
typedef struct { uintptr_t ip; void *method; char *name; int wrapper; } VpName;
typedef struct { void *self, *caller; uint32_t hits; uintptr_t ip; } VpAgg;
#define VP_NAMES 4096
#define VP_AGG 2048
static VpName g_names[VP_NAMES];
static int g_nnames;

static int16_t g_nameHash[8192];   /* ip -> index+1 into g_names, open addressing */

static VpName *
vp_name (uintptr_t ip)
{
	void *ji;
	uint32_t h = (uint32_t) ((ip >> 2) * 2654435761u) & 8191u;
	for (int probe = 0; probe < 8192; probe++, h = (h + 1) & 8191u) {
		int idx = g_nameHash[h];
		if (idx == 0)
			break;
		if (g_names[idx - 1].ip == ip)
			return &g_names[idx - 1];
	}
	if (g_nnames >= VP_NAMES)
		return NULL;
	g_nameHash[h] = (int16_t) (g_nnames + 1);
	VpName *n = &g_names[g_nnames++];
	n->ip = ip;
	ji = mono_jit_info_table_find (mono_domain_get (), (void *) ip);
	n->method = ji ? mono_jit_info_get_method (ji) : NULL;
	n->name = n->method ? mono_method_full_name (n->method, 0) : NULL;
	/* Skip runtime plumbing (poll/alloc/invoke wrappers). Keep the port's
	 * generated hook bodies (dynamic-method) and P/Invoke stubs (managed-to-native),
	 * whose samples stand for time spent in the native callee. */
	n->wrapper = n->name && ((!strncmp (n->name, "(wrapper", 8)
	                          && strncmp (n->name, "(wrapper dynamic-method)", 24)
	                          && strncmp (n->name, "(wrapper managed-to-native)", 27))
	                         || strstr (n->name, "mono_threads_state_poll"));
	return n;
}

static VpAgg g_agg[VP_AGG];

static void
vp_timer_report (const char *what, int topN)
{
	uint32_t head = g_ringHead, n = g_sampleCount, i, nagg = 0, unknown = 0;
	static uint32_t from;
	if (head - from > VP_RING)
		from = head - VP_RING;
	memset (g_agg, 0, sizeof (g_agg));
	for (i = from; i != head; i++) {
		uintptr_t *row = g_ring[i % VP_RING];
		void *self = NULL, *caller = NULL;
		uintptr_t selfIp = 0;
		for (int d = 0; d < VP_DEPTH && row[d]; d++) {
			VpName *nm = vp_name (row[d]);
			if (!nm || !nm->method || nm->wrapper)
				continue;
			if (!self) { self = nm->method; selfIp = row[d]; }
			else if (nm->method != self) { caller = nm->method; break; }
		}
		if (!self) { unknown++; continue; }
		uint32_t k;
		for (k = 0; k < nagg; k++)
			if (g_agg[k].self == self && g_agg[k].caller == caller)
				break;
		if (k == nagg) {
			if (nagg >= VP_AGG) { unknown++; continue; }
			g_agg[nagg].self = self; g_agg[nagg].caller = caller; g_agg[nagg].ip = selfIp; nagg++;
		}
		g_agg[k].hits++;
	}
	/* Focus: self (and caller) of samples whose scanned stack contains a method
	 * whose name includes g_focus -- what that method spends its time in. */
	if (g_focus[0]) {
		static VpAgg foc[VP_AGG];
		uint32_t nfoc = 0, under = 0;
		for (i = from; i != head; i++) {
			uintptr_t *row = g_ring[i % VP_RING];
			void *self = NULL, *caller = NULL;
			int hit = 0;
			for (int d = 0; d < VP_DEPTH && row[d]; d++) {
				VpName *nm = vp_name (row[d]);
				if (!nm || !nm->method || nm->wrapper)
					continue;
				if (nm->name && strstr (nm->name, g_focus)) { hit = 1; break; }
				if (!self) self = nm->method;
				else if (!caller && nm->method != self) caller = nm->method;
			}
			if (!hit) continue;
			under++;
			if (!self) continue;
			uint32_t t;
			for (t = 0; t < nfoc; t++) if (foc[t].self == self && foc[t].caller == caller) break;
			if (t == nfoc) {
				if (nfoc >= VP_AGG) continue;
				foc[nfoc].self = self; foc[nfoc].caller = caller; foc[nfoc].hits = 0; nfoc++;
			}
			foc[t].hits++;
		}
		monovita_logf ("prof: focus '%s': %u of %u samples", g_focus, under, n);
		for (int printed = 0; printed < 40; printed++) {
			uint32_t best = 0, bi = nfoc;
			for (uint32_t t = 0; t < nfoc; t++)
				if (foc[t].hits > best) { best = foc[t].hits; bi = t; }
			if (bi == nfoc) break;
			char *sn = mono_method_full_name (foc[bi].self, 0);
			char *cn = foc[bi].caller ? mono_method_full_name (foc[bi].caller, 0) : NULL;
			monovita_logf ("prof: focus %5.1f%% %s <- %s", under ? 100.0 * best / under : 0.0, sn ? sn : "?", cn ? cn : "-");
			if (sn) mono_free (sn);
			if (cn) mono_free (cn);
			foc[bi].hits = 0;
		}
	}
	/* Inclusive: each method once per sample, wherever it appears in the scan.
	 * Stale return addresses left in unused stack slots inflate these a little;
	 * read them as "time under this method", upper bounds. */
	{
		static VpAgg incl[VP_AGG];
		uint32_t nincl = 0;
		for (i = from; i != head; i++) {
			uintptr_t *row = g_ring[i % VP_RING];
			void *seen[VP_DEPTH];
			int nseen = 0;
			for (int d = 0; d < VP_DEPTH && row[d]; d++) {
				VpName *nm = vp_name (row[d]);
				int s;
				if (!nm || !nm->method || nm->wrapper)
					continue;
				for (s = 0; s < nseen; s++) if (seen[s] == nm->method) break;
				if (s < nseen) continue;
				seen[nseen++] = nm->method;
				uint32_t t;
				for (t = 0; t < nincl; t++) if (incl[t].self == nm->method) break;
				if (t == nincl) {
					if (nincl >= VP_AGG) continue;
					incl[nincl].self = nm->method; incl[nincl].hits = 0; nincl++;
				}
				incl[t].hits++;
			}
		}
		for (int printed = 0; printed < 60; printed++) {
			uint32_t best = 0, bi = nincl;
			for (uint32_t t = 0; t < nincl; t++)
				if (incl[t].hits > best) { best = incl[t].hits; bi = t; }
			if (bi == nincl) break;
			char *sn = mono_method_full_name (incl[bi].self, 0);
			monovita_logf ("prof: incl %5.1f%% %s", n ? 100.0 * best / n : 0.0, sn ? sn : "?");
			if (sn) mono_free (sn);
			incl[bi].hits = 0;
		}
	}
	from = head;
	g_sampleCount = 0;
	monovita_logf ("prof: %s -- %u timer samples, %u outside managed code", what, n, unknown);
	/* Self totals first, then the heaviest self<-caller pairs. */
	for (int pass = 0; pass < 2; pass++) {
		static VpAgg tot[VP_AGG];
		uint32_t ntot = 0;
		if (pass == 0) {
			for (uint32_t a = 0; a < nagg; a++) {
				uint32_t t;
				for (t = 0; t < ntot; t++) if (tot[t].self == g_agg[a].self) break;
				if (t == ntot) { tot[ntot].self = g_agg[a].self; tot[ntot].hits = 0; tot[ntot].ip = g_agg[a].ip; ntot++; }
				tot[t].hits += g_agg[a].hits;
			}
		} else {
			memcpy (tot, g_agg, nagg * sizeof (VpAgg));
			ntot = nagg;
		}
		for (int printed = 0; printed < (pass == 0 ? topN : topN / 2); printed++) {
			uint32_t best = 0, bi = ntot;
			for (uint32_t t = 0; t < ntot; t++)
				if (tot[t].hits > best) { best = tot[t].hits; bi = t; }
			if (bi == ntot) break;
			char *sn = mono_method_full_name (tot[bi].self, 0);
			char *cn = (pass == 1 && tot[bi].caller) ? mono_method_full_name (tot[bi].caller, 0) : NULL;
			monovita_logf ("prof: %s %5.1f%% %s%s%s @%08x", pass == 0 ? "self" : "pair",
			               n ? 100.0 * best / n : 0.0, sn ? sn : "?", cn ? " <- " : "", cn ? cn : "",
			               (unsigned) tot[bi].ip);
			if (sn) mono_free (sn);
			if (cn) mono_free (cn);
			tot[bi].hits = 0;
		}
	}
}

/* Game thread, once per presented frame (GXM SwapBuffers). */
void
vita_prof_frame (void)
{
	static uint64_t last;
	uint64_t now;
	if (!g_timerMode)
		return;
	now = sceKernelGetProcessTimeWide ();
	if (last == 0)
		last = now;
	if (now - last < 10000000u)
		return;
	last = now;
	vp_timer_report ("last 10s", 36);
}

void
vita_prof_report (const char *what, int topN)
{
	int printed;
	uint32_t total = g_sampleCount;

	if (g_timerMode)
		return;   /* reported from the game thread by vita_prof_frame */

	if (total == 0) {
		monovita_logf ("prof: %s -- no samples", what);
		return;
	}
	monovita_logf ("prof: %s -- %u samples (1 in %u polls), %u dropped",
	               what, total, (unsigned) VP_EVERY, g_missed);

	for (printed = 0; printed < topN; printed += 1) {
		uint32_t best = 0, bi = VP_SLOTS;
		uint32_t i;
		void *ji;

		for (i = 0; i < VP_SLOTS; i += 1) {
			if (g_slots[i].ip != NULL && g_slots[i].hits > best) {
				best = g_slots[i].hits;
				bi = i;
			}
		}
		if (bi == VP_SLOTS || best == 0)
			break;

		ji = vp_symbols_wanted ()
		     ? mono_jit_info_table_find (mono_domain_get (), g_slots[bi].ip)
		     : NULL;
		if (ji != NULL) {
			void *m = mono_jit_info_get_method (ji);
			char *name = (m != NULL) ? mono_method_full_name (m, 1) : NULL;

			monovita_logf ("prof:   %5.1f%%  %u  %s",
			               (double) best * 100.0 / (double) total, best,
			               name ? name : "<no name>");
			if (name)
				mono_free (name);
		} else {
			/* Native code, or a trampoline with no jit info. Worth reporting as
			 * such rather than dropping: "the time is not in managed code" is an
			 * answer too. */
			monovita_logf ("prof:   %5.1f%%  %u  %s%p",
			               (double) best * 100.0 / (double) total, best,
			               vp_symbols_wanted () ? "<native " : "<ip ",
			               g_slots[bi].ip);
		}
		g_slots[bi].hits = 0;          /* consumed, so the next pass finds the next */
	}
	/* Leave the table cleared so a later report describes a later window. */
	memset (g_slots, 0, sizeof (g_slots));
	g_sampleCount = 0;
	g_missed = 0;
}

/* ---------------------------------------------------------- managed file I/O */

/* Every managed file read funnels through mono_w32file_read, so counting there
 * answers "is this phase I/O bound" without a profiler. Reported alongside the
 * sampling report; free when profiling is off. */
static uint64_t g_ioUs;
static uint64_t g_ioBytes;
static uint32_t g_ioCalls;
static uint32_t g_ioTiny;      /* reads of 64 bytes or less */

uint64_t
vita_io_now_us (void)
{
	return g_on ? (uint64_t) sceKernelGetProcessTimeWide () : 0;
}

void
vita_io_account (uint32_t bytes, uint64_t us)
{
	if (!g_on)
		return;
	g_ioCalls += 1;
	g_ioBytes += bytes;
	g_ioUs += us;
	if (bytes <= 64)
		g_ioTiny += 1;
}

void
vita_io_report (const char *what)
{
	if (!g_on || g_ioCalls == 0)
		return;
	monovita_logf ("io: %s -- %u reads (%u of them <=64B), %u KiB, %ums in the "
	               "read path",
	               what, g_ioCalls, g_ioTiny,
	               (unsigned) (g_ioBytes / 1024),
	               (unsigned) (g_ioUs / 1000));
	g_ioCalls = 0;
	g_ioBytes = 0;
	g_ioUs = 0;
	g_ioTiny = 0;
}
