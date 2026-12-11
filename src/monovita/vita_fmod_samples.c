/* Sample-data residency for the official FMOD module: preload, and bounded eviction.
 *
 * TWO PROBLEMS, one mechanism.
 *
 * 1. LATENCY. The port skips Celeste's bank-wide loadSampleData (see the policy note in
 *    vita_fmod_dispatch.c -- 635 MB of banks cannot be made resident on this console),
 *    so each sound loads the first time it is played. On an official Sony memory card
 *    that first play is audibly late. Preloading the events that fire constantly, during
 *    the load screen where the cost is hidden, removes the part a player notices.
 *
 * 2. SATURATION, which is the more dangerous one. Celeste has a cache-reclaim path --
 *    Audio.ReleaseUnusedDescriptions, which calls unloadSampleData on every description
 *    with no live instances -- and NOTHING IN THE GAME EVER CALLS IT. Verified against
 *    the decompilation: the method exists at Audio.cs:452 and has no call site. So
 *    sample data only ever accumulates, and a real play session was measured climbing
 *    monotonically to 44491K of the 49152K pool (90%) with no ceiling in sight. Once it
 *    saturates, per-event loads start failing and every new sound goes silent -- exactly
 *    the bug that made levels mute, arriving again by a slower route.
 *
 * So this file supplies the reclaim Celeste never performs, and spends the headroom it
 * frees on preloading the sounds that matter.
 *
 * WHY NOT SIMPLY A BIGGER POOL. The pool comes out of USER_RW, and USER_RW is now also
 * the fallback partition for render targets (FNA3D_Driver_GXM.c -- phycont exhaustion
 * crashed the game when collecting a crystal heart). In-level free USER_RW measured
 * 30-36 MB. Growing the audio pool would buy quieter audio by making that crash more
 * likely again, which is a bad trade.
 *
 * PACED, NOT BULK. Preloading is spread across System_Update calls a slice at a time
 * rather than issued in one burst. loadSampleData is asynchronous, so a burst of 500
 * requests would sail past any budget check before FMOD reported the memory as used.
 * A slice per tick lets FMOD_Memory_GetStats catch up and keeps the budget honest.
 */

#include <string.h>

#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>

#include "vita_fmod_dispatch.h"

extern void monovita_logf (const char *fmt, ...);

typedef int FMOD_RESULT;
#define FMOD_OK 0
#define WEAK __attribute__((weak))

extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetBankList (void *system, void **array,
                                                            int capacity, int *count) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_Bank_GetEventList (void *bank, void **array,
                                                           int capacity, int *count) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_GetPath (void *ed, char *path,
                                                                  int size,
                                                                  int *retrieved) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_LoadSampleData (void *ed) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_UnloadSampleData (void *ed) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_GetInstanceCount (void *ed,
                                                                          int *count) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_GetSampleLoadingState (void *ed,
                                                                               int *state) WEAK;

/* Never unloaded, whatever the pressure.
 *
 * Keep the game's music and ambience references intact. Some music samples are
 * resident compressed sounds, so these can consume substantial pool space too.
 * Unloading them requires coordinating with Celeste's description cache, which
 * otherwise never calls loadSampleData again for an already cached event.
 *
 * The risk is real and was assumed away once already: a comment here claimed FMOD
 * reloads an event's sample data automatically when an instance is created, so dropping
 * Celeste's reference was safe because it caches descriptions and never reloads. Level
 * music going permanently silent is evidence against that, so this code no longer relies
 * on it -- see the eviction rules. */
static const char *const g_never_evict_prefixes[] = {
	"event:/music/",
	"event:/new_content/music/",
	"event:/env/amb/",
};

/* Events that fire constantly, and are therefore worth paying for up front. Prefix
 * counts are how often each appears in the decompilation, which is a decent proxy for
 * how often a player hears it:
 *
 *   event:/ui/          menus and world map        (159 + 80 + 61 references)
 *   event:/game/        springs, switches, pickups  (150)
 *   event:/char/        Madeline and Badeline       (117 + 85)
 *   event:/new_content/ the DLC equivalents of both (145 + 55)
 *
 * Music and ambience are deliberately absent: they start on demand, leaving
 * this budget for short sounds tied to player input. */
/* IN PRIORITY ORDER, and the order is load-bearing rather than cosmetic.
 *
 * The budget below will usually run out before the list does, so whatever comes first
 * is what a player actually gets. Events are enumerated in BANK order, not path order,
 * so sweeping the list once would spend the budget on whichever sounds happen to sit
 * early in sfx.bank -- Madeline's jump might never be reached. Sweeping once per prefix
 * makes the spend deliberate: the sounds tied to a button press first, then world
 * interactions, then menus, then the other characters, then the DLC's equivalents. */
static const char *const g_preload_prefixes[] = {
	"event:/char/madeline/",        /* jump, dash, land, death -- every few seconds */
	"event:/game/general/",         /* springs, switches, pickups */
	"event:/ui/game/",              /* in-level UI */
	"event:/char/badeline/",
	"event:/game/",                 /* the rest of the chapter-specific sfx */
	"event:/char/",                 /* oshiro, granny, theo */
	"event:/ui/",                   /* menus and world map */
	"event:/new_content/char/",     /* Farewell, last: only chapter 9 needs it */
	"event:/new_content/game/",
};
#define NPREFIXES ((int) (sizeof (g_preload_prefixes) / sizeof (g_preload_prefixes[0])))

/* Fractions of the pool, in percent.
 *
 * PRELOAD_BUDGET stops the preload well short of full so ordinary play still has room.
 * EVICT_HIGH is the trigger and EVICT_LOW the target, with a wide gap so eviction is
 * rare rather than continuous -- each eviction costs a reload later, so thrashing the
 * watermark would trade silence for stutter.
 *
 * All three are guesses refined by one measurement (real play reached 90% unbounded);
 * ux0:data/Celeste/fmod-preload-pct.txt overrides the budget so it can be tuned on the
 * device instead of rebuilt. */
/* City music failed with ERR_MEMORY at 30%. At 15%, two hardware runs loaded
 * it without allocation errors and its event DSP produced nonzero stereo output.
 * Leave room for large transient loads, even before the eviction watermark. */
#define PRELOAD_BUDGET_PCT 15
/* Trigger well before the ceiling. Demand here is unbounded -- Celeste loads every event
 * it plays and unloads none -- so this is not a rare safety valve, it is the thing that
 * keeps the pool from filling at all. Both a 48 MB and a 64 MB pool were measured filling
 * to 99.9% without it, and a full pool means every new sound fails to load. */
#define EVICT_PANIC_PCT    88
#define EVICT_HIGH_PCT     75
#define EVICT_LOW_PCT      55

#define MAX_BANKS  16
#define MAX_EVENTS 1400
#define SLICE      24            /* events considered per System_Update */

static void  *g_events[MAX_EVENTS];
/* One byte per event: did WE issue a load for it?
 *
 * Both counters and eviction depend on this. loadSampleData is REFERENCE COUNTED, and
 * the prefix list overlaps on purpose (event:/char/ re-matches event:/char/madeline/),
 * so without this the broader sweeps loaded the same event again -- reported as
 * "861 of 787 event(s) preloaded", which is impossible on its face -- and, far worse,
 * pushed the refcount to two or three so that a single unload could never free
 * anything. That is exactly what the first eviction did: 552 events unloaded, 87% of
 * the pool before and 87% after. */
static unsigned char g_mine[MAX_EVENTS];

/* Path classification, computed ONCE per event at enumeration.
 *
 * WHY IT IS NOT DONE IN THE EVICTION LOOP ANY MORE. Eviction runs on the thread that
 * calls Studio::System::update -- Celeste's game thread -- and the pool sits above the
 * trigger watermark for long stretches, so it ran every second, scanning 256 events and
 * calling GetPath (which copies a string out of FMOD) plus GetInstanceCount on each.
 * That is upwards of 500 locked FMOD calls inside one frame, once a second: a periodic
 * hitch of exactly the kind the port is trying to remove. The path never changes, so
 * classifying it repeatedly was pure waste. */
#define EVF_PRELOAD 0x1u        /* matches a preload prefix -> protected first */
#define EVF_STREAM  0x2u        /* streamed -> never evict, freeing it gains nothing */
static unsigned char g_flags[MAX_EVENTS];
static int    g_nevents;
static int    g_cursor;
static int    g_prefix;
static int    g_bankcount;
static SceUInt64 g_stable_since;
static int    g_preload_done;
static unsigned int g_loaded, g_skipped;

static int
pool_pct (void)
{
	unsigned int cur = 0, max = 0, pool = 0;

	if (!vita_fmod_official_mem (&cur, &max, &pool) || pool == 0)
		return -1;
	return (int) ((cur * 100u) / pool);
}

static unsigned int
preload_budget_pct (void)
{
	static int loaded = 0;
	static unsigned int pct = PRELOAD_BUDGET_PCT;

	if (!loaded) {
		char buf[16];
		SceUID fd;

		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/fmod-preload-pct.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			int n = sceIoRead (fd, buf, sizeof (buf) - 1);

			sceIoClose (fd);
			if (n > 0) {
				int v = 0, i;

				buf[n] = 0;
				for (i = 0; buf[i] >= '0' && buf[i] <= '9'; i += 1)
					v = v * 10 + (buf[i] - '0');
				if (v >= 0 && v <= 95)
					pct = (unsigned int) v;
				else
					monovita_logf ("fmod: fmod-preload-pct.txt says %d, out of "
					               "range; using %u", v, pct);
			}
		}
	}
	return pct;
}

/* Does this path match ANY preload prefix? Used to protect preloaded events from the
 * first eviction pass. */
static int
wanted (const char *path)
{
	int i;

	for (i = 0; i < NPREFIXES; i += 1) {
		if (strncmp (path, g_preload_prefixes[i], strlen (g_preload_prefixes[i])) == 0)
			return 1;
	}
	return 0;
}

/* Is this a streamed event, which must never be unloaded? See
 * g_never_evict_prefixes: freeing one reclaims almost nothing, and it is what
 * silenced level music. */
static int
never_evict (const char *path)
{
	unsigned int i;

	for (i = 0; i < sizeof (g_never_evict_prefixes) / sizeof (g_never_evict_prefixes[0]);
	     i += 1) {
		if (strncmp (path, g_never_evict_prefixes[i],
		             strlen (g_never_evict_prefixes[i])) == 0)
			return 1;
	}
	return 0;
}

/* Which preload sweep an event belongs to: the index of the FIRST prefix that matches
 * it, or 0xFF for none. Recorded at enumeration so preload_slice never asks FMOD for a
 * path.
 *
 * First match, not every match, because the prefixes deliberately overlap
 * (event:/char/ covers event:/char/madeline/) and g_mine already stops a second load.
 * Storing the earliest -- the highest priority -- is what makes the budget spend on the
 * most-played sounds first. */
static unsigned char g_pfx[MAX_EVENTS];

static void
prefix_index (int idx, const char *path)
{
	int i;

	g_pfx[idx] = 0xFF;
	for (i = 0; i < NPREFIXES; i += 1) {
		if (strncmp (path, g_preload_prefixes[i], strlen (g_preload_prefixes[i])) == 0) {
			g_pfx[idx] = (unsigned char) i;
			return;
		}
	}
}

/* How many banks the process has right now. */
static int
bank_count (void *system)
{
	void *banks[MAX_BANKS];
	int n = 0;

	if (fmodreal_FMOD_Studio_System_GetBankList == NULL
	    || fmodreal_FMOD_Studio_System_GetBankList (system, banks, MAX_BANKS, &n)
	       != FMOD_OK)
		return 0;
	return n;
}

static int
enumerate (void *system)
{
	void *banks[MAX_BANKS];
	int nbanks = 0, i;

	if (fmodreal_FMOD_Studio_System_GetBankList == NULL
	    || fmodreal_FMOD_Studio_Bank_GetEventList == NULL)
		return 0;
	if (fmodreal_FMOD_Studio_System_GetBankList (system, banks, MAX_BANKS, &nbanks)
	    != FMOD_OK)
		return 0;
	g_nevents = 0;
	for (i = 0; i < nbanks && g_nevents < MAX_EVENTS; i += 1) {
		int n = 0;

		if (fmodreal_FMOD_Studio_Bank_GetEventList (banks[i], &g_events[g_nevents],
		                                            MAX_EVENTS - g_nevents, &n)
		    == FMOD_OK)
			g_nevents += n;
	}
	/* Classify every path once, here, so neither the preload sweep nor eviction has to
	 * ask FMOD for a path again. */
	for (i = 0; i < g_nevents; i += 1) {
		char path[256];
		int got = 0;

		g_flags[i] = 0;
		if (fmodreal_FMOD_Studio_EventDescription_GetPath == NULL
		    || fmodreal_FMOD_Studio_EventDescription_GetPath (g_events[i], path,
		                                                     sizeof (path), &got)
		       != FMOD_OK)
			continue;
		path[sizeof (path) - 1] = 0;
		if (wanted (path))
			g_flags[i] |= EVF_PRELOAD;
		if (never_evict (path))
			g_flags[i] |= EVF_STREAM;
		prefix_index (i, path);
	}
	/* Not logged per enumeration on purpose: this runs again each time another bank
	 * appears, and a log line costs 20-50ms on this device. The completion line below
	 * reports the final counts. */
	return g_nevents > 0;
}

static void
preload_slice (void)
{
	int done = 0;
	int pct = pool_pct ();

	if (pct >= 0 && (unsigned int) pct >= preload_budget_pct ()) {
		monovita_logf ("fmod: preload stopped at %d%% of the pool (budget %u%%) -- "
		               "%u loaded, reached priority %d of %d (%s)",
		               pct, preload_budget_pct (), g_loaded, g_prefix + 1, NPREFIXES,
		               g_prefix < NPREFIXES ? g_preload_prefixes[g_prefix] : "all");
		g_preload_done = 1;
		return;
	}
	while (done < SLICE && g_prefix < NPREFIXES) {
		if (g_cursor >= g_nevents) {
			/* This prefix is swept; move to the next and start the list again. */
			g_prefix += 1;
			g_cursor = 0;
			continue;
		}
		{
			int idx = g_cursor++;
			void *ed = g_events[idx];

			done += 1;
			if (g_mine[idx] || g_pfx[idx] != (unsigned char) g_prefix) {
				g_skipped += 1;
				continue;
			}
			if (fmodreal_FMOD_Studio_EventDescription_LoadSampleData != NULL
			    && fmodreal_FMOD_Studio_EventDescription_LoadSampleData (ed)
			       == FMOD_OK) {
				g_mine[idx] = 1;
				g_loaded += 1;
			}
		}
	}
	if (g_prefix >= NPREFIXES) {
		/* Do NOT finish just because the list is exhausted.
		 *
		 * Celeste loads its banks one at a time, so the first System_Update sees only
		 * the first few. An earlier version enumerated once on that first tick, found
		 * 69 events in 3 banks, preloaded 11 of them and declared itself complete at
		 * 5% of the pool -- with sfx.bank, the one that actually matters, not yet
		 * loaded. Wait until the bank count has stopped changing before calling it
		 * done; vita_fmod_samples_tick re-enumerates whenever it grows. */
		if (sceKernelGetProcessTimeWide () - g_stable_since < 3000000ull)
			return;
		g_preload_done = 1;
		monovita_logf ("fmod: preload complete -- %u of %d event(s) in %d bank(s) "
		               "preloaded, %u skipped, pool at %d%%",
		               g_loaded, g_nevents, g_bankcount, g_skipped, pool_pct ());
	}
}

/* Reclaim what Celeste never reclaims -- in bounded rounds, because the free is
 * asynchronous.
 *
 * THE TRAP THIS IS SHAPED AROUND. FMOD frees sample data on its own update, not inside
 * UnloadSampleData, so FMOD_Memory_GetStats does not move until a later tick. The first
 * version of this function looped "while still above the low watermark", re-reading the
 * pool as it went. The reading never dropped, so the loop always ran to completion
 * through both passes and unloaded EVERYTHING idle -- all 552 preloaded events included,
 * throwing away the entire preload and reintroducing exactly the latency it was there to
 * prevent. The log then said "unloaded 552 idle event(s) -> 92%", which looked like the
 * eviction had failed, when in fact the next heartbeat showed 10810K: it had over-freed
 * by ~34 MB.
 *
 * So: unload a bounded batch per round, from a cursor that persists across rounds, and
 * let the NEXT tick's pool reading decide whether another round is needed. Preloaded
 * events are protected until a full sweep of the unprotected ones has failed to bring
 * the pool down, at which point escalation is the lesser evil against saturation.
 */
#define EVICT_FREE_PER_ROUND 24
#define EVICT_SCAN_PER_ROUND 64

static int g_evict_cursor;
static int g_evict_allow_protected;

static void
evict (void)
{
	int pct = pool_pct ();
	int examined = 0, freed = 0, protected_seen = 0;

	if (pct < EVICT_HIGH_PCT) {
		/* Back under control: protect the preload again. */
		g_evict_allow_protected = 0;
		return;
	}
	/* Above EVICT_PANIC_PCT, stop protecting the preload immediately.
	 *
	 * The sweep-based escalation below only gives up on the preload after a whole pass
	 * has freed nothing, which takes several rounds at EVICT_SCAN_PER_ROUND events each.
	 * Measured, the pool climbed 78 -> 84 -> 88 -> 95 -> 99% during exactly that wait,
	 * freeing nothing on each of those rounds, and reached saturation before escalating.
	 * Saturation is the failure this whole mechanism exists to prevent, so once the pool
	 * is genuinely tight the preload stops being sacred: those sfx reload late once,
	 * which is a far smaller problem than every new sound failing. */
	if (pct >= EVICT_PANIC_PCT)
		g_evict_allow_protected = 1;
	while (examined < EVICT_SCAN_PER_ROUND && freed < EVICT_FREE_PER_ROUND) {
		void *ed;
		int live = 0, idx;

		if (g_evict_cursor >= g_nevents) {
			g_evict_cursor = 0;
			/* A whole sweep, nothing freed, and protected events were the reason:
			 * next round may take them too. */
			if (freed == 0 && protected_seen > 0)
				g_evict_allow_protected = 1;
			break;
		}
		idx = g_evict_cursor++;
		ed = g_events[idx];
		examined += 1;

		if (fmodreal_FMOD_Studio_EventDescription_GetInstanceCount == NULL
		    || fmodreal_FMOD_Studio_EventDescription_GetInstanceCount (ed, &live)
		       != FMOD_OK
		    || live > 0)
			continue;      /* never unload under a playing voice: that is a click */
		if ((g_flags[idx] & EVF_STREAM) != 0)
			continue;
		if (!g_evict_allow_protected && (g_flags[idx] & EVF_PRELOAD) != 0) {
			protected_seen += 1;
			continue;
		}
		/* Drain the reference count so the memory is ACTUALLY released.
		 *
		 * There are up to two references: ours from the preload and Celeste's from
		 * Audio.GetEventDescription. One decrement leaves the data resident, so a
		 * single unload reclaims nothing.
		 *
		 * WHY DROPPING CELESTE'S REFERENCE IS NECESSARY, and why an earlier revision
		 * was wrong to stop doing it. Celeste loads sample data for every event it ever
		 * plays and never unloads any of it, so demand grows without bound -- measured
		 * against both a 48 MB and a 64 MB pool, each filled to 99.9%. No pool size
		 * fixes that; only reclaiming does. This was briefly changed to release only our
		 * own reference, on the theory that dropping Celeste's was what silenced level
		 * music. That was a guess with a confound: the pool was also saturated in the
		 * same run, and saturation silences new sounds on its own.
		 *
		 * The protection that music actually needs is never_evict above -- streamed
		 * events are excluded outright, so music and ambience are never candidates here
		 * whatever their reference count. Everything reaching this point is a
		 * non-streamed effect whose worst case is reloading late once. */
		{
			int tries = 0, st = -1;

			while (tries < 4) {
				if (fmodreal_FMOD_Studio_EventDescription_UnloadSampleData == NULL
				    || fmodreal_FMOD_Studio_EventDescription_UnloadSampleData (ed)
				       != FMOD_OK)
					break;
				tries += 1;
				if (fmodreal_FMOD_Studio_EventDescription_GetSampleLoadingState == NULL
				    || fmodreal_FMOD_Studio_EventDescription_GetSampleLoadingState
				           (ed, &st) != FMOD_OK
				    || st == 1 /* UNLOADED */)
					break;
			}
			if (tries > 0) {
				g_mine[idx] = 0;
				freed += 1;
			}
		}
	}
	/* LOG ALMOST NEVER. This fired on any round where something was freed OR any
	 * preloaded event was skipped, which is nearly every round -- so once the pool sat
	 * above the watermark it emitted a line per second. A log line costs 47-333ms on the
	 * official memory card (see log_write_direct in the launcher), so this alone was a
	 * third-of-a-second stall every second, in the middle of gameplay. It is a
	 * diagnostic; it must not be the most expensive thing in the frame.
	 *
	 * Reports only when the escalation state changes -- the transition that actually
	 * means something -- and at most once every 30 seconds otherwise. */
	{
		static SceUInt64 next_report;
		static int last_escalated = -1;
		SceUInt64 now_us = sceKernelGetProcessTimeWide ();
		int state_changed = g_evict_allow_protected != last_escalated;

		if (freed > 0 && (state_changed || now_us >= next_report)) {
			last_escalated = g_evict_allow_protected;
			next_report = now_us + 30000000ull;
			monovita_logf ("fmod: pool at %d%%; unloaded %d idle event(s)%s (the free "
			               "is asynchronous -- the next pool line shows it)",
			               pct, freed,
			               g_evict_allow_protected ? ", preloaded ones included" : "");
		}
	}
}

void
vita_fmod_samples_tick (void *system)
{
	static SceUInt64 next_check;
	SceUInt64 now;

	if (system == NULL || !vita_fmod_official_active ())
		return;

	/* Re-enumerate whenever another bank shows up, and restart the preload sweep over
	 * the new, longer list. Cheap: it is a pointer copy per event, and it only happens
	 * while banks are still arriving. */
	if (!g_preload_done) {
		int nb = bank_count (system);

		if (nb != g_bankcount) {
			g_bankcount = nb;
			g_stable_since = sceKernelGetProcessTimeWide ();
			if (enumerate (system)) {
				g_cursor = 0;
				g_prefix = 0;   /* new events deserve the high-priority sweeps too */
			}
		}
		preload_slice ();
		return;                /* don't evict while still filling */
	}
	now = sceKernelGetProcessTimeWide ();
	if (now < next_check)
		return;
	next_check = now + 1000000ull;   /* 1s: the pool can climb fast during a level load */
	evict ();
}
