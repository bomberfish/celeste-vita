/* vita_thread.c — threading platform layer for Mono on PS Vita.
 *
 * See vita_thread.h for why this file exists (mono-threads-posix.c and
 * mono-threads-linux.c both compile to nothing on this target) and for the
 * cooperative-suspend requirement that makes the port possible at all.
 *
 * This file is compiled against Mono's own internal headers so that every
 * signature is checked by the compiler rather than merely matched by name. It
 * therefore needs the Mono build tree's generated config.h on the include path;
 * src/monovita/CMakeLists.txt supplies it.
 */

#include <config.h>

#include <mono/utils/mono-threads.h>
#include <mono/utils/mono-threads-coop.h>
#include <mono/utils/mono-threads-api.h>
#include <mono/utils/mono-coop-semaphore.h>
#include <mono/metadata/gc-internals.h>

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include "mono_boot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Provided by the launcher; see the note in vita_thread_force_fault. */
extern void monovita_host_log_flush (void) __attribute__((weak));

#include <psp2/kernel/threadmgr.h>
#include <psp2/io/fcntl.h>

#include "vita_thread.h"
#include "vita_codeman.h"

/* ---------------------------------------------------------------------- */

/* Vita thread ids are small ints (SceUID). We keep our own name table because
 * vitasdk has no pthread_setname_np and sceKernelCreateThread's name is fixed
 * at creation time, while Mono renames threads afterwards ("Finalizer",
 * "SGen worker", "Threadpool worker"). Having the names available makes a
 * hang or crash report readable, which on a console without a debugger is
 * most of the diagnostic budget. */
#define VITA_THREAD_NAME_MAX   32
#define VITA_THREAD_NAME_SLOTS 64

typedef struct {
	int       used;                     /* 0 = free slot */
	int       mark;                     /* vita_thread_mark code, 0 = none */
	int       sce_id;                   /* valid iff sce_valid */
	int       sce_valid;
	pthread_t tid;                      /* valid iff tid_valid */
	int       tid_valid;
	char      name[VITA_THREAD_NAME_MAX];
} thread_name_slot_t;

static thread_name_slot_t g_names[VITA_THREAD_NAME_SLOTS];
static SceUID g_names_lock = -1;
static int    g_main_sce_id;
static int    g_inited;

static void
names_lock (void)
{
	if (g_names_lock >= 0)
		sceKernelLockMutex (g_names_lock, 1, NULL);
}

static void
names_unlock (void)
{
	if (g_names_lock >= 0)
		sceKernelUnlockMutex (g_names_lock, 1);
}

int
vita_thread_init (void)
{
	if (g_inited)
		return 0;
	g_names_lock = sceKernelCreateMutex ("monovita_tnames", 0x02 /* RECURSIVE */,
	                                     0, NULL);
	if (g_names_lock < 0) {
		monovita_logf ("monovita: thread: sceKernelCreateMutex failed: 0x%08X",
		         (unsigned) g_names_lock);
		return -1;
	}
	memset (g_names, 0, sizeof (g_names));
	g_main_sce_id = sceKernelGetThreadId ();
	g_inited = 1;
	return 0;
}

void
vita_thread_shutdown (void)
{
	if (!g_inited)
		return;
	if (g_names_lock >= 0) {
		sceKernelDeleteMutex (g_names_lock);
		g_names_lock = -1;
	}
	g_inited = 0;
}

/* ------------------------------------------------------------ stack bounds */

int
vita_thread_stack_bounds (void **out_base, size_t *out_size)
{
	if (out_base)
		*out_base = NULL;
	if (out_size)
		*out_size = 0;

	SceKernelThreadInfo info;
	memset (&info, 0, sizeof (info));
	/* sceKernelGetThreadInfo validates this and fails if it is wrong, so it
	 * doubles as a header/library version check. */
	info.size = sizeof (info);

	int rc = sceKernelGetThreadInfo (sceKernelGetThreadId (), &info);
	if (rc < 0)
		return -1;
	if (!info.stack || info.stackSize <= 0)
		return -1;

	if (out_base)
		*out_base = info.stack;
	if (out_size)
		*out_size = (size_t) info.stackSize;
	return 0;
}

size_t
vita_thread_stack_remaining (void)
{
	void *base = NULL;
	size_t size = 0;
	if (vita_thread_stack_bounds (&base, &size) != 0)
		return (size_t) -1;

	/* Address of a local is a good enough approximation of the current SP for
	 * a headroom check; it is within one frame. */
	volatile char probe;
	const char *sp = (const char *) &probe;
	const char *lo = (const char *) base;

	if (sp < lo || sp > lo + size)
		return (size_t) -1;     /* not on the stack we were told about */
	return (size_t) (sp - lo);
}

const char *
vita_thread_name_of (int sce_thread_id)
{
	const char *found = NULL;
	names_lock ();
	for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
		if (g_names[i].used && g_names[i].sce_valid &&
		    g_names[i].sce_id == sce_thread_id) {
			found = g_names[i].name;
			break;
		}
	}
	names_unlock ();
	return found;
}

/* Deliberately lock-free, and so is vita_thread_mark_of_pthread below.
 *
 * Both are called from a fault reporter, about a DIFFERENT thread, at the moment
 * something has already gone wrong -- and a diagnostic that can block is worse
 * than one that can be stale. Taking the table's mutex there means the report
 * waits on whatever thread holds it, which in the one situation these exist for
 * is a thread the runtime is in the middle of stopping.
 *
 * That particular deadlock is in fact prevented by the suspend model rather than
 * by this: the lock is held across a handful of instructions of native code with
 * no poll point in them, and a cooperatively suspended thread only stops at a poll
 * point, so it cannot be stopped while holding it. This is not relying on that.
 * The cost of not locking is bounded and acceptable: slots are only ever added,
 * `used` and `tid` are written once before the slot is findable, and the worst
 * outcome is reading a name or mark that has just changed. The worst outcome of
 * locking is a hang in a crash report. */
const char *
vita_thread_name_of_pthread (pthread_t tid)
{
	for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
		if (g_names[i].used && g_names[i].tid_valid &&
		    pthread_equal (g_names[i].tid, tid))
			return g_names[i].name;
	}
	return NULL;
}

/* ---- turning a suspend failure into a coredump ------------------------ */

/* Opt-in, because the alternative is worse for a player and better for a hunt.
 *
 * The cooperative-suspend failure is fatal either way: the runtime aborts. What an
 * abort does NOT leave behind is the stuck thread's program counter, which is the
 * one thing still missing -- the marker rules out the port's own decode, and
 * knowing which native call the thread is actually in needs its registers.
 *
 * A psp2 coredump records EVERY thread, not just the faulting one, which is why
 * the launcher's watchdog already converts a hang into a deliberate fault
 * (src/launcher/main.c). The same trick works here: fault instead of aborting and
 * the dump carries FILE_LOADING's PC, which scripts/vita-crash.py can symbolise
 * against the unstripped ELF that scripts/deploy.sh keeps for every build.
 *
 * Off unless ux0:data/Celeste/dump-on-suspend-failure.txt exists, so a player gets
 * a clean abort rather than several megabytes of dump written to their memory card
 * for a fault they cannot act on. Hardware only in practice: the emulator does not
 * produce psp2 coredumps. */
static int g_fault_on_suspend_failure;

void
vita_thread_set_fault_on_suspend_failure (int on)
{
	g_fault_on_suspend_failure = on ? 1 : 0;
}

int
vita_thread_fault_on_suspend_failure (void)
{
	return g_fault_on_suspend_failure;
}

/* ---- what a thread is currently doing -------------------------------- */

/* Why an integer and not a string.
 *
 * This is written by the thread it describes and read by a DIFFERENT thread --
 * the one reporting a fault, which is the whole point -- so a copied character
 * buffer could be read half-updated. A single aligned int store cannot tear, and
 * the strings live here as literals instead, which also means a managed caller
 * marshals nothing. The cost is that codes must be declared in vita_thread.h and
 * kept in step with the switch below; there are very few of them.
 *
 * Deliberately not a lock: a diagnostic that can block the thread it is
 * diagnosing is worse than one that occasionally reports a stale code. */
void
vita_thread_mark (int code)
{
	names_lock ();
	{
		pthread_t self = pthread_self ();
		thread_name_slot_t *slot = NULL;
		for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
			if (g_names[i].used && g_names[i].tid_valid &&
			    pthread_equal (g_names[i].tid, self)) {
				slot = &g_names[i];
				break;
			}
		}
		if (!slot) {
			/* A thread that has never been named still needs somewhere to
			 * record this, or the threads most worth marking -- the unnamed
			 * ones -- would be exactly the ones that could not be. */
			for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
				if (!g_names[i].used) {
					slot = &g_names[i];
					slot->used = 1;
					slot->tid = self;
					slot->tid_valid = 1;
					break;
				}
			}
		}
		if (slot)
			slot->mark = code;
	}
	names_unlock ();
}

const char *
vita_thread_mark_name (int code)
{
	switch (code) {
	case VITA_THREAD_MARK_NONE:          return NULL;
	case VITA_THREAD_MARK_TEXTURE_DECODE: return "decoding a texture (content hook)";
	case VITA_THREAD_MARK_TEXTURE_READ:  return "reading a texture file (content hook)";
	case VITA_THREAD_MARK_JIT_COMPILE:   return "compiling a method (JIT)";
	case VITA_THREAD_MARK_TRAMPOLINE:    return "emitting a trampoline (JIT)";
	default:                             return "unknown mark";
	}
}

/* One line describing what every marked thread is doing, for a periodic log.
 *
 * The two ways of getting marks off the device both failed: logging at each site
 * perturbs the timing badly enough to hide a timing-sensitive fault, and a psp2
 * coredump does not contain this table (its PT_LOAD segments are stacks and system
 * pages only -- verified). What is left is to keep the marks free (one int store) and
 * have a thread that already logs periodically print them, so the cost is one line per
 * interval rather than one per method compilation.
 *
 * Only marked threads appear, so the line is short and a quiet runtime prints nothing.
 * Lock-free for the same reason as the other readers: a diagnostic must not block the
 * threads it observes. Returns the number of threads described. */
int
vita_thread_snapshot (char *out, size_t len)
{
	size_t used = 0;
	int described = 0;

	if (!out || len == 0)
		return 0;
	out[0] = '\0';

	for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
		const char *what;
		int n;

		if (!g_names[i].used || g_names[i].mark == VITA_THREAD_MARK_NONE)
			continue;
		what = vita_thread_mark_name (g_names[i].mark);
		if (!what)
			continue;
		n = snprintf (out + used, len - used, "%s%s=%s",
		              described ? ", " : "",
		              g_names[i].name[0] ? g_names[i].name : "(unnamed)", what);
		if (n < 0 || (size_t) n >= len - used)
			break;
		used += (size_t) n;
		described += 1;
	}
	return described;
}

int
vita_thread_mark_of_pthread (pthread_t tid)
{
	/* Lock-free for the reason given above vita_thread_name_of_pthread. */
	for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
		if (g_names[i].used && g_names[i].tid_valid &&
		    pthread_equal (g_names[i].tid, tid))
			return g_names[i].mark;
	}
	return VITA_THREAD_MARK_NONE;
}

/* =====================================================================
 * Replacements for mono/utils/mono-threads-posix.c
 * (that file's body is inside #if defined(_POSIX_VERSION), which vitasdk's
 * newlib never satisfies, so none of it is compiled).
 * ===================================================================== */

/* Wrapper around a new thread's entry, to see whether it runs at all.
 *
 * On hardware mono_gc_pthread_create returns success and the process then dies, so the
 * fault is in the new thread as it starts rather than in creating it. The two
 * possibilities need different fixes -- "never executed a single instruction" points at
 * the stack or the entry itself, "ran and died inside Mono's attach" points at SGen stack
 * registration or suspend registration -- and one line from inside the thread separates
 * them.
 *
 * The wrapper is what pthread actually starts; it logs, then tail-calls the real entry.
 * The heap cell is freed before that call, because Mono's thread entry does not
 * necessarily return. Bounded, so this costs nothing once the runtime is busy. */
typedef struct {
	MonoThreadStart fn;
	gpointer        data;
	unsigned int    seq;
} vita_thread_start_t;

static void *
vita_thread_entry_trace (void *arg)
{
	vita_thread_start_t *cell = (vita_thread_start_t *) arg;
	MonoThreadStart fn = cell->fn;
	gpointer data = cell->data;
	unsigned int seq = cell->seq;

	free (cell);
	if (seq <= 8)
		monovita_logf ("monovita: thread: #%u is running (entered its start "
		               "routine)", seq);
	fn (data);
	if (seq <= 8)
		monovita_logf ("monovita: thread: #%u start routine returned", seq);

	/* A THREAD MUST NOT TAKE THE CODE-WRITE LOCK TO THE GRAVE.
	 *
	 * HARDWARE EVIDENCE. A player pressed Climb, the game froze for about five
	 * seconds and then crashed. The log said:
	 *
	 *   code-write: depth=1 waiters=1 owner=0x40020441
	 *   code-write lock looks ABANDONED after 5s (owner thread 0x40020441) ...
	 *   Taking it over so the process can continue; emitted code MAY be racy
	 *
	 * and the coredump then showed the main thread faulting at pc=0x83505308 --
	 * inside JIT-generated code, not inside this module. **Thread 0x40020441 was not
	 * in the dump at all**: the owner had exited, so the takeover was correct and the
	 * five-second freeze plus the crash in racy code were its consequences.
	 *
	 * WHY THE EXISTING HOOK MISSED IT. `vita_codeman_release_if_unwinding` is called
	 * from `mono_restore_context`, which covers a thread *unwinding* past a bracket.
	 * A thread that simply **terminates** while holding the lock never unwinds --
	 * there is no exception and no longjmp, the start routine just ends -- so nothing
	 * released it. Exception unwind and thread death are two different escapes from a
	 * bracket, and only one was covered.
	 *
	 * This closes the normal-return path. It does NOT cover a thread killed outright
	 * or leaving via pthread_exit, so the five-second takeover stays as the backstop;
	 * it should simply stop firing for this cause. */
	vita_codeman_release_if_unwinding ();
	return NULL;
}

gboolean
mono_thread_platform_create_thread (MonoThreadStart thread_fn, gpointer thread_data,
                                    gsize * const stack_size, MonoNativeThreadId *tid)
{
	pthread_attr_t attr;
	pthread_t thread;
	gsize set_stack_size;

	if (pthread_attr_init (&attr) != 0)
		return FALSE;

	set_stack_size = stack_size ? *stack_size : 0;

	if (set_stack_size == 0) {
		/* Upstream uses (SIZEOF_VOID_P / 4) * 1MiB, i.e. 1 MiB on a 32-bit
		 * target. We keep that: it is what Mono's own stack-depth limits and
		 * the BCL's recursion assumptions are tuned against, and the Vita has
		 * ~340 MiB so a handful of 1 MiB stacks is affordable.
		 *
		 * Note this is a *reservation*: sceKernelCreateThread commits the
		 * whole stack up front, unlike Linux where untouched pages cost
		 * nothing. Mono creates the finalizer thread, SGen's workers and the
		 * threadpool, so the real cost is several MiB. That is accounted for
		 * in docs/mono-port.md's memory budget. */
		set_stack_size = (SIZEOF_VOID_P / 4) * 1024 * 1024;
	}

#ifdef PTHREAD_STACK_MIN
	if (set_stack_size < PTHREAD_STACK_MIN)
		set_stack_size = PTHREAD_STACK_MIN;
#endif

	if (pthread_attr_setstacksize (&attr, set_stack_size) != 0) {
		pthread_attr_destroy (&attr);
		return FALSE;
	}

	/* mono_gc_pthread_create, not pthread_create: SGen needs to know about the
	 * thread before it runs any managed code, and this wrapper is what does
	 * that registration. Using pthread_create directly here would produce a
	 * thread whose stack the GC does not scan — an intermittent
	 * collect-a-live-object bug, which is about the worst outcome available. */
	/* Bracket the create, for the first few threads only.
	 *
	 * A step trace localised the hardware blocker to managed Thread.Start (), i.e.
	 * to this function: constructing the Thread and setting its Name both succeed and
	 * then the process dies. Every failure path here RETURNS FALSE rather than
	 * faulting, so the fault is either inside mono_gc_pthread_create or in the new
	 * thread the moment it runs -- and those need different fixes. Logging either side
	 * separates them: no "created" line means the former, a "created" line followed by
	 * death means the latter.
	 *
	 * The stack size is printed because sceKernelCreateThread commits the whole stack
	 * up front (see above), the default here is 1 MiB, and hardware has far less
	 * USER_RW than the emulator -- the same class of difference that already turned up
	 * in the CDRAM and memblock findings.
	 *
	 * Bounded to the first 8: threads are created steadily once the runtime is up, and
	 * an unbounded log on a hot path is what ruined an earlier measurement. */
	{
		static unsigned int creates;
		int rc;

		creates += 1;
		if (creates <= 8)
			monovita_logf ("monovita: thread: creating #%u, stack %lu bytes",
			               creates, (unsigned long) set_stack_size);
		{
			vita_thread_start_t *cell =
				(vita_thread_start_t *) malloc (sizeof (*cell));

			if (cell == NULL) {
				pthread_attr_destroy (&attr);
				return FALSE;
			}
			cell->fn = thread_fn;
			cell->data = thread_data;
			cell->seq = creates;
			rc = mono_gc_pthread_create (&thread, &attr,
			                             (gpointer (*)(gpointer))
			                             vita_thread_entry_trace, cell);
			if (rc != 0)
				free (cell);
		}
		if (creates <= 8)
			monovita_logf ("monovita: thread: created #%u -> rc=%d", creates, rc);
		if (rc != 0) {
			pthread_attr_destroy (&attr);
			return FALSE;
		}
	}

	if (tid)
		*tid = thread;

	if (stack_size) {
		/* Report back what we actually got, as upstream does. */
		if (pthread_attr_getstacksize (&attr, stack_size) != 0)
			*stack_size = set_stack_size;
	}

	pthread_attr_destroy (&attr);
	return TRUE;
}

void
mono_threads_platform_init (void)
{
	/* Nothing to do beyond what vita_thread_init() already did. Kept because
	 * mono_thread_info_init() calls it unconditionally. */
}

gboolean
mono_threads_platform_in_critical_region (THREAD_INFO_TYPE *info)
{
	(void) info;
	/* Upstream's posix backend also returns FALSE. The concept exists for
	 * Mach, where a thread inside certain kernel calls must not be suspended.
	 * With cooperative suspend a thread only ever stops at a safepoint it
	 * chose, so there is no such window here. */
	return FALSE;
}

gboolean
mono_threads_platform_yield (void)
{
	/* newlib provides sched_yield and vitasdk's libpthread defines it
	 * (verified: libpthread.a contains sched_yield.o with a T symbol), mapping
	 * it onto the kernel's thread scheduler. */
	return sched_yield () == 0;
}

void
mono_threads_platform_exit (gsize exit_code)
{
	pthread_exit ((gpointer) exit_code);
}

int
mono_thread_info_get_system_max_stack_size (void)
{
	/* There is no getrlimit(RLIMIT_STACK) here (ac_cv_func_getrlimit=no). The
	 * kernel's own cap on a thread stack is what matters, and it is well above
	 * anything Mono asks for; report INT_MAX so Mono does not clamp its own
	 * choice. Returning a small number here would silently shrink every
	 * thread's stack. */
	return 0x7FFFFFFF;
}

MonoNativeThreadId
mono_native_thread_id_get (void)
{
	return pthread_self ();
}

gboolean
mono_native_thread_id_equals (MonoNativeThreadId id1, MonoNativeThreadId id2)
{
	return pthread_equal (id1, id2);
}

gboolean
mono_native_thread_create (MonoNativeThreadId *tid, gpointer func, gpointer arg)
{
	return pthread_create (tid, NULL, (void *(*)(void *)) func, arg) == 0;
}

size_t
mono_native_thread_get_name (MonoNativeThreadId tid, char *name_out, size_t max_len)
{
	if (!name_out || max_len == 0)
		return 0;

	/* Any thread, not just the caller: the table records both identities when a
	 * thread is named, so a pthread_t is enough. This used to answer only for
	 * the calling thread, which made it useless for the case it exists to serve
	 * -- naming the thread in a fault or assertion report, which is never the
	 * one asking. */
	const char *n = pthread_equal (tid, pthread_self ())
	                ? vita_thread_name_of (sceKernelGetThreadId ())
	                : vita_thread_name_of_pthread (tid);
	if (!n)
		return 0;

	size_t len = strlen (n);
	if (len >= max_len)
		len = max_len - 1;
	memcpy (name_out, n, len);
	name_out[len] = 0;
	return len;
}

void
mono_native_thread_set_name (MonoNativeThreadId tid, const char *name)
{
	/* vitasdk has no pthread_setname_np, and sceKernelCreateThread fixes a
	 * thread's kernel-visible name at creation. So record it ourselves.
	 *
	 * A rename of ANOTHER thread used to be dropped here, on the reasoning that
	 * only the calling thread can be resolved to a SceUID and that Mono renames
	 * threads from inside them. The second half is not reliable: a managed
	 * `thread.Name = "..."` runs on whichever thread assigns it, normally the
	 * creator, so most managed threads never got a name recorded at all. That was
	 * invisible until the suspend-state diagnostic printed the one thing it exists
	 * to print and got '<unnamed>' -- the table it reads was nearly empty of
	 * exactly the threads worth naming.
	 *
	 * A slot no longer needs a SceUID to be useful. The pthread identity is what
	 * every caller in Mono has and what the diagnostic looks up by, so a name is
	 * recorded against the tid whether or not the SceUID is knowable, and the two
	 * identities carry independent validity flags. */
	int self = pthread_equal (tid, pthread_self ()) != 0;
	int sce_id = self ? sceKernelGetThreadId () : 0;

	names_lock ();
	thread_name_slot_t *slot = NULL;
	for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
		if (!g_names[i].used)
			continue;
		if (g_names[i].tid_valid && pthread_equal (g_names[i].tid, tid)) {
			slot = &g_names[i];
			break;
		}
		if (self && g_names[i].sce_valid && g_names[i].sce_id == sce_id) {
			slot = &g_names[i];
			break;
		}
	}
	if (!slot) {
		for (int i = 0; i < VITA_THREAD_NAME_SLOTS; i++) {
			if (!g_names[i].used) {
				slot = &g_names[i];
				slot->used = 1;
				break;
			}
		}
	}
	if (slot && self) {
		slot->sce_id = sce_id;
		slot->sce_valid = 1;
	}
	/* Both identities of this thread, recorded together.
	 *
	 * The table was keyed only by SceUID, which meant a name could be looked up
	 * only by a thread asking about itself -- there is no pthread_t -> SceUID
	 * call in the SDK. That is exactly backwards for diagnostics: the interesting
	 * question is always about some OTHER thread, the one that is stuck or has
	 * just failed an assertion. This runs on the thread being named (see the
	 * guard above), so it is the one place where the two identities are both in
	 * hand, and recording the pair here makes every later lookup possible. */
	if (slot) {
		slot->tid = tid;
		slot->tid_valid = 1;
	}
	if (slot) {
		if (name) {
			size_t n = strlen (name);
			if (n >= VITA_THREAD_NAME_MAX)
				n = VITA_THREAD_NAME_MAX - 1;
			memcpy (slot->name, name, n);
			slot->name[n] = 0;
		} else {
			slot->name[0] = 0;
		}
	}
	names_unlock ();
	/* Running out of slots is not fatal — it only costs diagnostics — so we
	 * do not abort, but say so once so it is not a mystery. */
	if (!slot) {
		static int warned;
		if (!warned) {
			warned = 1;
			monovita_logf ("monovita: thread: name table full (%d slots); "
			                 "some thread names will be missing from reports\n",
			         VITA_THREAD_NAME_SLOTS);
		}
	}
}

gboolean
mono_native_thread_join (MonoNativeThreadId tid)
{
	void *res;
	return pthread_join (tid, &res) == 0;
}

void
mono_memory_barrier_process_wide (void)
{
	/* Upstream's posix implementation mprotects a helper page to force an IPI
	 * and thereby a store-buffer flush on every core. We cannot: vita_mprotect
	 * is bookkeeping only (see vita_mmap.h), so that trick would be a no-op
	 * that *looked* like it worked.
	 *
	 * A full data-memory barrier plus a data-synchronisation barrier is the
	 * honest approximation available in user mode on Cortex-A9. It orders this
	 * core's accesses and drains its write buffer, and on an SMP ARMv7 system
	 * DMB ISH is architecturally sufficient to make prior writes visible to
	 * the other cores. What it does NOT do is force the *other* cores to
	 * flush anything, which is what the mprotect/IPI trick buys.
	 *
	 * Mono uses this only for FlushProcessWriteBuffers(), which the runtime
	 * calls when transitioning the world for a GC under *preemptive* suspend.
	 * Under the cooperative suspend this port requires, each thread reaches a
	 * safepoint and executes its own barriers, so the strong form is not
	 * needed. Recorded in docs/mono-port.md as a deliberate weakening that is
	 * safe only while suspend is cooperative. */
	__sync_synchronize ();
	__asm__ __volatile__ ("dsb ish" ::: "memory");
}

gint32
mono_native_thread_processor_id_get (void)
{
	/* Which of the 4 Cortex-A9 cores we are on. Only used for statistics and
	 * for SGen's per-core striping heuristics, so an honest -1 ("unknown") is
	 * acceptable and better than a wrong number.
	 *
	 * sceKernelGetThreadCpuAffinityMask returns the *affinity*, not the
	 * current core, so it cannot answer this. There is no user-mode API that
	 * can. (Note only 3 of the 4 cores are available to user code; the fourth
	 * is reserved for the system.) */
	return -1;
}

/* mono_threads_platform_get_stack_bounds normally comes from
 * mono/utils/mono-threads-linux.c, which is guarded on __linux__. */
void
mono_threads_platform_get_stack_bounds (guint8 **staddr, size_t *stsize)
{
	void *base = NULL;
	size_t size = 0;

	if (vita_thread_stack_bounds (&base, &size) == 0) {
		*staddr = (guint8 *) base;
		*stsize = size;
		return;
	}

	/* Upstream's contract for "unknown" is *staddr = NULL and
	 * *stsize = (size_t)-1; mono_thread_info_get_stack_bounds checks for it.
	 * Do not invent a plausible-looking range: the GC would scan memory that
	 * is not a stack. */
	*staddr = NULL;
	*stsize = (size_t) -1;
}

gboolean
mono_threads_platform_is_main_thread (void)
{
	/* Only mono-threads-mach.c and mono-threads-aix.c define this upstream,
	 * and it is used at mono/mini/mini-exceptions.c:3131 to decide whether to
	 * skip the altstack guard page. We build --without-sigaltstack so that
	 * code is not active, but provide the answer anyway rather than leave a
	 * link-order surprise. */
	return sceKernelGetThreadId () == g_main_sce_id;
}
/* Prefer waiting over faulting when the code-write lock stalls with a live owner.
 * Absent by default: see the note at the fault site for why failing fast wins. */
static int
vita_thread_lock_stall_wait (void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded) {
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/lock-stall-wait.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			sceIoClose (fd);
			on = 1;
		}
	}
	return on;
}


/* Fault at a code-write stall instead of stealing the lock? See the use site. */
static int
vita_thread_dump_on_lock_stall (void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded) {
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/dump-on-lock-stall.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			sceIoClose (fd);
			on = 1;
		}
	}
	return on;
}

/* Acquire a kernel mutex without becoming unsuspendable.
 *
 * SAME HAZARD, SAME SHAPE AS vita_thread_gc_safe_code_lock -- see the long comment there
 * for why MONO_ENTER_GC_SAFE cannot be used (blocking regions do not nest, and both
 * attempts hit mono_fatal_with_history). A thread parked in sceKernelLockMutex is
 * GC-unsafe and not at a safepoint, so stop-the-world cannot finish while it waits.
 *
 * WHY THIS IS NEEDED FOR THE CODEMAN'S SECOND LOCK TOO. The write bracket takes the
 * atomic ownership word, and then vita_codeman_flush_icache and vita_codeman_alloc take
 * the codeman's *kernel mutex* underneath it. A coredump taken at a five-second stall
 * showed the lock holder blocked exactly there:
 *
 *     thread 0x40020445  pc=0xe000dfb4  r0=0x400101d7  r1=0x00000001
 *
 * i.e. sceKernelLockMutex(uid, 1, NULL) in system-module space, holding the code-write
 * bracket the whole time. That is unsuspendable, so a collection in flight cannot
 * complete, so whoever holds the mutex may never get to release it -- and the port's
 * five-second takeover then hands a second writer into the buffer, which is where the
 * racy JIT code and the crash at pc=0x83505308 came from.
 *
 * Try, poll a safepoint, retry: valid from GC-unsafe code, and suspendable at every
 * iteration, which is the property stop-the-world actually needs. */
void
vita_thread_gc_safe_mutex_lock (SceUID mutex)
{
	if (mutex < 0)
		return;

	if (mono_thread_info_current_unchecked () == NULL) {
		/* Startup, before any thread is attached: no collector to deadlock
		 * against, and a safepoint poll would be invalid. */
		while (sceKernelTryLockMutex (mutex, 1) < 0)
			sceKernelDelayThread (100);
		return;
	}

	while (sceKernelTryLockMutex (mutex, 1) < 0) {
		mono_threads_state_poll ();
		sceKernelDelayThread (100);
	}
}

/* =====================================================================
 * Replacements for the signal-based preemptive suspend implementation.
 *
 * patches/mono/0003 excludes the originals (the
 * `#if defined(USE_POSIX_BACKEND)` block at the end of mono-threads-posix.c,
 * and all of mono-threads-posix-signals.c) on HOST_VITA, because they need
 * pthread_kill delivery and sigaction, and because the posix block calls
 * mono_threads_pthread_kill() which lives inside the _POSIX_VERSION region and
 * is therefore not compiled at all here.
 *
 * Under the FULL_COOP suspend policy this port requires
 * (--enable-cooperative-suspend; mono-threads-coop.c:583) none of these are
 * called. They therefore ABORT rather than return a plausible value. Returning
 * TRUE from begin_async_suspend without having actually suspended anything
 * would let the GC scan a running thread's stack and free live objects — a
 * silent, intermittent heap corruption. An abort naming the function is
 * enormously more useful.
 * ===================================================================== */

static void G_GNUC_NORETURN
suspend_not_available (const char *fn)
{
	monovita_logf ("monovita: FATAL: %s was called."
	         "  This is the signal-based *preemptive* thread-suspend path. The PS "
	         "Vita has no\n"
	         "  usable POSIX signal delivery, so it cannot work, and this port is "
	         "only correct\n"
	         "  under cooperative suspend.\n"
	         "  Cause: the runtime was configured without --enable-cooperative-suspend, "
	         "or\n"
	         "  MONO_THREADS_SUSPEND was set to 'preemptive'/'hybrid' at run time.\n"
	         "  Aborting rather than pretending the thread was suspended, which would "
	         "let the\n"
	         "  GC scan a running stack and free live objects.\n", fn);
	fflush (stderr);
	abort ();
}

gboolean
mono_threads_suspend_begin_async_suspend (THREAD_INFO_TYPE *info, gboolean interrupt_kernel)
{
	(void) info; (void) interrupt_kernel;
	suspend_not_available (__func__);
}

gboolean
mono_threads_suspend_check_suspend_result (THREAD_INFO_TYPE *info)
{
	(void) info;
	suspend_not_available (__func__);
}

gboolean
mono_threads_suspend_begin_async_resume (THREAD_INFO_TYPE *info)
{
	(void) info;
	suspend_not_available (__func__);
}

void
mono_threads_suspend_abort_syscall (THREAD_INFO_TYPE *info)
{
	(void) info;
	/* Interrupting a blocking syscall requires signal delivery. Under
	 * cooperative suspend Mono does not rely on this succeeding — it is a
	 * best-effort hurry-up — so unlike the three above, this one returns
	 * quietly instead of aborting. The consequence is real and is documented:
	 * a thread blocked in a long sceIo read delays a GC until it returns. */
}

void
mono_threads_suspend_register (THREAD_INFO_TYPE *info)
{
	(void) info;
	/* Upstream initialises the per-thread suspend semaphores here. Under
	 * cooperative suspend the coop machinery owns that state, so there is
	 * nothing platform-specific to set up. */
}

void
mono_threads_suspend_free (THREAD_INFO_TYPE *info)
{
	(void) info;
}

void
mono_threads_suspend_init (void)
{
	/* Called unconditionally from mono_thread_info_init(), before the suspend
	 * policy is consulted, so this one must NOT abort. */
}

void
mono_threads_suspend_init_signals (void)
{
	/* Also called unconditionally during init on posix backends. There are no
	 * signals to install handlers for. */
}

gint
mono_threads_suspend_get_suspend_signal (void)
{
	/* No signal exists. Mono only uses these numbers to send signals, which
	 * is the path that aborts above; returning -1 makes an accidental use
	 * fail loudly at the kill() rather than target signal 0 (which means
	 * "check the process exists" and would silently do nothing). */
	return -1;
}

gint
mono_threads_suspend_get_restart_signal (void)
{
	return -1;
}

gint
mono_threads_suspend_get_abort_signal (void)
{
	return -1;
}

void
vita_thread_gc_safe_code_lock (void)
{
	/* Wait by polling the safepoint, not by entering a blocking region.
	 *
	 * THE PROBLEM. A thread blocked on a raw sceKernelLockMutex is GC-unsafe by
	 * Mono's reckoning: not at a safepoint, not suspendable. Stop-the-world then
	 * cannot complete while a thread waits here, and if the mutex holder is itself
	 * waiting on that collection, nothing moves. Observed, with the code-write
	 * bracket showing depth=1 waiters=1 unchanged for fourteen minutes.
	 *
	 * WHY NOT MONO_ENTER_GC_SAFE, which is the obvious answer. Blocking regions
	 * are not nestable: from a caller already in one,
	 * mono_threads_transition_do_blocking reaches its default case and calls
	 * mono_fatal_with_history (mono-threads-state-machine.c:757). Both attempts
	 * died there -- the unconditional one immediately, and the version guarded on
	 * mono_thread_info_current_state () == STATE_RUNNING as well, because that is
	 * check-then-act (confirmed in a coredump, pc == lr at the call).
	 * MonoCoopMutex has the same hazard on its contended path, for the same
	 * reason.
	 *
	 * WHAT THIS DOES INSTEAD. Try the lock; if it is held, poll Mono's safepoint
	 * and retry. A safepoint poll is valid *from* GC-unsafe code -- that is its
	 * entire purpose -- and it is where a thread suspends when a collection is
	 * pending. So the waiter never changes state, never nests a blocking region,
	 * and is still suspendable at every iteration, which is the property
	 * stop-the-world actually needs.
	 *
	 * The 100us sleep keeps a contended wait from spinning the CPU. Emission is
	 * short, so contention is brief and rare.
	 *
	 * Unattached threads (the codeman is used during startup, before any thread is
	 * attached) must not poll: just take the lock, and there is no collector yet
	 * to deadlock against. */
	if (mono_thread_info_current_unchecked () == NULL) {
		/* The codeman runs during startup before any thread is attached, and a
		 * safepoint poll would be invalid there. Spin without polling; there is no
		 * collector yet to deadlock against. */
		while (!vita_codeman_try_write_lock ())
			sceKernelDelayThread (100);
		return;
	}

	{
		unsigned int spins = 0;

		while (!vita_codeman_try_write_lock ()) {
			mono_threads_state_poll ();
			sceKernelDelayThread (100);
			spins += 1;

			/* An abandoned lock has to be recognised, not waited on forever.
			 *
			 * WHY IT CAN BE ABANDONED. The code-write bracket is taken by a
			 * cleanup-attribute guard in the ARM32 emitters, and Mono propagates
			 * managed exceptions with longjmp -- which does NOT run GCC cleanup
			 * handlers on the C frames it jumps over. So an exception thrown while
			 * a thread is inside an emitter leaks this mutex permanently, and every
			 * later thread that needs to emit code waits on a holder that will
			 * never return. A coredump caught exactly that: two threads parked here
			 * while the mixer and watchdog ran on normally.
			 *
			 * 50000 spins is ~5 seconds. Real contention is microseconds -- an
			 * emission is a handful of stores -- so five seconds is not a slow
			 * holder, it is a lost one. Reported once per occurrence, loudly,
			 * because a forced release is a correctness risk being taken
			 * deliberately: if the owner really were still mid-write, this would
			 * let a second writer in. Weighed against a guaranteed process hang,
			 * with the event logged so it is never silent, that is the better
			 * failure. */
			/* THE TAKEOVER IS NOW THE BUG, NOT THE RECOVERY.
			 *
			 * It exists because a thread blocked on a raw sceKernelLockMutex was
			 * GC-unsafe, so stop-the-world could never finish and the process wedged
			 * permanently -- stealing the lock was the lesser evil against a certain
			 * hang.
			 *
			 * That premise no longer holds. Both mutexes reachable from inside the
			 * write bracket (vita_codeman's and vita_mmap's) now acquire through
			 * vita_thread_gc_safe_mutex_lock, which polls a safepoint between
			 * attempts, so a waiter stays suspendable and a collection can always
			 * complete. Nothing is deadlocked by waiting any more.
			 *
			 * Meanwhile the takeover has been observed doing real damage three times:
			 * each occurrence logged `owner STILL ALIVE (status 0x8, prio 159)` and was
			 * followed by a fault inside JIT-generated code -- pc=0x83505308, then
			 * pc=0x83588a74, then a TLS lookup dying in pthread_getspecific from
			 * mono_tls_get_lmf_addr_extern, which is what executing a half-written
			 * method looks like. Status 0x8 is simply "waiting", and after the fix
			 * that includes waiting inside the safepoint-polling retry loop: the
			 * holder is slow, not lost.
			 *
			 * So: do not steal it. Keep waiting, and say so, so a genuinely stuck
			 * holder is still visible. If the process really does stop making
			 * progress the watchdog's managed-heartbeat check faults deliberately and
			 * captures every thread -- which is a diagnosable outcome, unlike silently
			 * corrupted code. */
			if ((spins % 50000) == 0) {
				unsigned owner = (unsigned) vita_thread_code_lock_owner ();
				SceKernelThreadInfo info;
				int infoRc;

				memset (&info, 0, sizeof (info));
				info.size = sizeof (info);
				infoRc = sceKernelGetThreadInfo ((SceUID) owner, &info);
				/* waitType/waitId NAME THE THING THE HOLDER IS BLOCKED ON, which
				 * is the question five attempts at this stall have failed to
				 * answer. "alive, just slow" was as far as status 0x8 could take
				 * it, and two coredumps then showed the holder parked in a kernel
				 * wait with r0=0x400101d7, r1=1, r2=0 -- an untimed wait on one
				 * object -- while that UID did not appear in the dump's thread
				 * list at all. Whether that object is a mutex, a semaphore or a
				 * dead thread decides which bug this is, and the kernel already
				 * knows; it just was not being asked. */
				/* EVERY THREAD'S WAIT STATE, not just the owner's.
				 *
				 * WHY THIS IS THE RIGHT NEXT STEP. The owner is blocked in
				 * sem_wait on an unnamed POSIX semaphore at count 0 -- Mono's,
				 * not one of this port's (all of those are named mutexes). That
				 * is a thread-suspend handshake: stop-the-world is waiting for
				 * some thread to acknowledge, and until it does the owner cannot
				 * release the code-write lock.
				 *
				 * The obvious suspect was ruled out by reading the code: BOTH
				 * paths of vita_thread_gc_safe_mutex_lock are sound (an attached
				 * waiter polls every 100us, an unattached one is not tracked by
				 * the collector). So the thread failing to acknowledge is a THIRD
				 * thread, and five attempts at this bug went wrong by reasoning
				 * about which one instead of asking.
				 *
				 * The port already keeps a registry of its threads with their
				 * SceUIDs, so every one can simply be interrogated. Whichever is
				 * blocked in something that is NOT a safepoint-polling retry loop
				 * is the answer. */
				{
					int slot;

					/* WHO IS WAITING, and what it holds.
					 *
					 * The dump below lists only name-registered Mono threads, and
					 * the main thread is not among them -- yet "waiters=1" says one
					 * thread is queued on the code-write lock, and the owner is
					 * blocked on a Mono-internal lock. If the waiter turns out to
					 * be the thread that HOLDS that lock, this is lock inversion
					 * and not a GC handshake, which is a different fix entirely.
					 * So name the waiter: it is whoever is running this code. */
					{
						SceUID self = sceKernelGetThreadId ();
						SceKernelThreadInfo si;

						memset (&si, 0, sizeof (si));
						si.size = sizeof (si);
						if (sceKernelGetThreadInfo (self, &si) >= 0) {
							monovita_logf ("monovita:   WAITER is 0x%08X '%s' "
							               "(prio %d) -- it wants the code-write "
							               "lock that 0x%08X holds",
							               (unsigned) self, si.name,
							               si.currentPriority, owner);
						}
					}
					monovita_logf ("monovita:   --- all threads at the stall ---");
					for (slot = 0; slot < VITA_THREAD_NAME_SLOTS; slot += 1) {
						SceKernelThreadInfo ti;
						const char *mark;

						if (!g_names[slot].used || !g_names[slot].sce_valid)
							continue;
						memset (&ti, 0, sizeof (ti));
						ti.size = sizeof (ti);
						if (sceKernelGetThreadInfo ((SceUID) g_names[slot].sce_id,
						                            &ti) < 0) {
							monovita_logf ("monovita:   thread 0x%08X '%s' GONE",
							               (unsigned) g_names[slot].sce_id,
							               g_names[slot].name);
							continue;
						}
						mark = vita_thread_mark_name (g_names[slot].mark);
						monovita_logf ("monovita:   thread 0x%08X '%s' status 0x%X "
						               "waitType 0x%X waitId 0x%08X prio %d%s%s",
						               (unsigned) g_names[slot].sce_id,
						               g_names[slot].name[0] ? g_names[slot].name
						                                     : "(unnamed)",
						               (unsigned) ti.status,
						               (unsigned) ti.waitType,
						               (unsigned) ti.waitId,
						               ti.currentPriority,
						               mark ? " in " : "",
						               mark ? mark : "");
					}
					monovita_logf ("monovita:   --- end thread list ---");
				}
				/* IDENTIFY THE OBJECT THE HOLDER IS BLOCKED ON.
				 *
				 * waitId told us there is one specific object -- 0x400101D7, the
				 * same UID across separate runs, separate owner threads and two
				 * coredumps -- but not what it is. Every kernel object type
				 * carries a name, and the Get*Info call that succeeds identifies
				 * the type, so trying them in turn answers both questions at
				 * once. A mutex additionally reports its current owner and waiter
				 * count, which is the rest of the deadlock chain.
				 *
				 * This is the question five attempts at this stall could not
				 * answer, and it was answerable from the kernel the whole time. */
				if (infoRc >= 0 && info.waitId > 0) {
					SceKernelMutexInfo mi;
					SceKernelSemaInfo si;
					SceKernelCondInfo ci;
					SceKernelEventFlagInfo ei;

					memset (&mi, 0, sizeof (mi)); mi.size = sizeof (mi);
					memset (&si, 0, sizeof (si)); si.size = sizeof (si);
					memset (&ci, 0, sizeof (ci)); ci.size = sizeof (ci);
					memset (&ei, 0, sizeof (ei)); ei.size = sizeof (ei);

					if (sceKernelGetMutexInfo ((SceUID) info.waitId, &mi) >= 0) {
						monovita_logf ("monovita:   blocked on MUTEX 0x%08X '%s' "
						               "(count %d, owner 0x%08X, %d waiter(s))",
						               (unsigned) info.waitId, mi.name,
						               mi.currentCount,
						               (unsigned) mi.currentOwnerId,
						               mi.numWaitThreads);
					} else if (sceKernelGetSemaInfo ((SceUID) info.waitId, &si) >= 0) {
						monovita_logf ("monovita:   blocked on SEMAPHORE 0x%08X '%s' "
						               "(count %d of max %d, %d waiter(s)) -- an "
						               "unnamed sema at count 0 is how PTE backs a "
						               "pthread_mutex, so this is most likely one of "
						               "Mono's internal locks rather than a GC "
						               "handshake",
						               (unsigned) info.waitId, si.name,
						               si.currentCount, si.maxCount,
						               si.numWaitThreads);
					} else if (sceKernelGetCondInfo ((SceUID) info.waitId, &ci) >= 0) {
						monovita_logf ("monovita:   blocked on CONDVAR 0x%08X '%s' "
						               "(mutex 0x%08X, %d waiter(s))",
						               (unsigned) info.waitId, ci.name,
						               (unsigned) ci.mutexId, ci.numWaitThreads);
					} else if (sceKernelGetEventFlagInfo ((SceUID) info.waitId, &ei) >= 0) {
						monovita_logf ("monovita:   blocked on EVENTFLAG 0x%08X '%s' "
						               "(%d waiter(s))",
						               (unsigned) info.waitId, ei.name,
						               ei.numWaitThreads);
					} else {
						monovita_logf ("monovita:   blocked on 0x%08X, which is none "
						               "of mutex/sema/cond/eventflag",
						               (unsigned) info.waitId);
					}
				}
				{
					/* WHERE THE OWNER TOOK IT. The message below has always named the
					 * owner and said "alive, just slow" -- but an owner that is alive
					 * and blocked on a Mono semaphore while "compiling a method" is
					 * not slow, it is either holding the bracket across a call into
					 * Mono or still nominally holding one it leaked through a longjmp.
					 * The acquire site distinguishes those, and depth-0-at-acquire
					 * with a long age is the leak signature. */
					unsigned int site = 0, age = 0;
					int depth0 = 0;

					vita_codeman_write_acquire_site (&site, &age, &depth0);
					(void) depth0;
					{
						unsigned int page = 0, fb = 0;

						vita_codeman_write_phase_detail (&page, &fb);
						monovita_logf ("monovita:   the bracket holder is in: %s "
						               "-- for %u.%03us, flush size %u bytes%s",
						               vita_codeman_write_phase (),
						               page / 1000000u, (page / 1000u) % 1000u, fb,
						               page > 2000000u
						                   ? "  <-- THIS phase is the stall, not the "
						                     "window around it"
						                   : "  (this phase is recent, so the time is "
						                     "elsewhere in the window)");
					}
					/* Log a reference symbol's RUNTIME address alongside the site.
					 * The Vita relocates the module per boot -- three captures gave
					 * 0x81162F4B, 0x8118EF33 and 0x811A6F33 for the same code -- so a
					 * raw address cannot be symbolised against a static ELF. With a
					 * reference point in the same line, the slide is
					 * (reference_runtime - reference_static_from_nm) and tools/
					 * symbolise.sh can subtract it. */
					monovita_logf ("monovita:   rebase reference: "
					               "vita_codeman_begin_write is at 0x%08X this boot",
					               (unsigned int) (uintptr_t) &vita_codeman_begin_write);
					monovita_logf ("monovita:   the bracket was opened at 0x%08X, "
					               "%u.%03us ago (symbolise: arm-vita-eabi-addr2line "
					               "-e build/src/launcher/celeste-vita 0x%08X). Mono's "
					               "mono_codeman_enable_write() routes into "
					               "vita_codeman_begin_write, so this is the emission "
					               "window that is holding the lock while its thread "
					               "blocks.",
					               site, age / 1000000u, (age / 1000u) % 1000u, site);
				}
				monovita_logf ("monovita: still waiting for the code-write lock after "
				               "%us (owner 0x%08X, %s, status 0x%X, waitType 0x%X, "
				               "waitId 0x%08X). NOT taking it over: a waiter "
				               "here is suspendable, so nothing is deadlocked by "
				               "waiting, and taking it over corrupts the code being "
				               "emitted.",
				               (unsigned) (spins / 10000u), owner,
				               (infoRc < 0) ? "gone -- this would be a real leak"
				                            : "alive, just slow",
				               (infoRc < 0) ? 0u : (unsigned) info.status,
				               (infoRc < 0) ? 0u : (unsigned) info.waitType,
				               (infoRc < 0) ? 0u : (unsigned) info.waitId);
			}
			/* A LAST RESORT, AT A THRESHOLD THAT MEANS SOMETHING.
			 *
			 * Removing the takeover entirely was wrong, and a player found it in one
			 * run: loading froze before the title screen with
			 *
			 *     still waiting for the code-write lock after 5s  (owner 0x40020441,
			 *     alive, just slow)
			 *     still waiting for the code-write lock after 10s (owner 0x40020441,
			 *     alive, just slow)
			 *
			 * repeating forever. So the holder is not merely slow -- it is stuck, and
			 * "alive" says nothing about whether it will ever release. Waiting without
			 * limit converts a crash into a hang, which is worse for whoever is
			 * playing and no easier to diagnose.
			 *
			 * The original 5 s was too eager: it fired on contention that resolves,
			 * and stealing the lock then corrupts the method being emitted (three
			 * crashes, each a fault in JIT memory). 30 s cannot be ordinary
			 * contention -- emission is microseconds and even a major collection on
			 * this hardware is seconds, not half a minute.
			 *
			 * With dump-on-lock-stall.txt present, fault instead and capture the
			 * holder's stack, because "what is it stuck on" is the question that
			 * actually needs answering and the takeover destroys the evidence. */
			/* WHO HOLDS IT DECIDES, NOT HOW LONG IT HAS BEEN.
			 *
			 * 30 s was picked as "cannot be ordinary contention". It can be. Two
			 * crashes on hardware had this exact shape:
			 *
			 *   ...after 5s/10s/.../30s (owner 0x40100331, ALIVE, just slow)
			 *   30s stalled -- Taking it over as a last resort
			 *   [load completes normally at 172s]
			 *   [fault in JIT code, pc==lr, r12=0 -- a jump through a garbage target]
			 *
			 * The owner was alive throughout and DID release; the load finished. So
			 * the takeover fired on contention that resolves, two threads then emitted
			 * code and flushed icache against each other, and the corrupted method
			 * faulted once execution reached it. That is the same failure the 5 s
			 * threshold was blamed for -- raising the number did not fix it, because
			 * elapsed time was never the thing that distinguishes the two cases.
			 *
			 * Liveness does. An owner that is GONE will never release: that is a real
			 * leak and taking the lock is the only way forward. An owner that is ALIVE
			 * is making progress, and stealing from it is what corrupts the code.
			 *
			 * So a live owner is waited out to a much higher bound, and only a dead
			 * one is taken over promptly. The permanent-hang case the takeover exists
			 * for is still covered at 300 s -- five minutes is a terrible experience
			 * but it is recoverable, whereas corrupted JIT code is not. */
			if (spins == 300000 || spins == 3000000) {
				SceKernelThreadInfo oi;
				SceUID own = (SceUID) vita_thread_code_lock_owner ();
				int gone;

				memset (&oi, 0, sizeof (oi));
				oi.size = sizeof (oi);
				gone = (own <= 0) || (sceKernelGetThreadInfo (own, &oi) < 0);

				/* The diagnostic marker outranks the liveness rule.
				 *
				 * A LIVE owner is precisely the case that needs capturing -- it is the
				 * one whose stack answers "what is it blocked on" -- and the first
				 * version of this check only faulted in the branch a live owner never
				 * reaches, so setting the marker would have quietly captured nothing. */
				if (spins == 300000 && vita_thread_dump_on_lock_stall ()) {
					monovita_logf ("monovita: 30s stalled on the code-write lock "
					               "(owner 0x%08X, %s) and dump-on-lock-stall.txt is "
					               "present -- faulting so the coredump carries the "
					               "holder's stack.",
					               (unsigned) own,
					               gone ? "GONE" : "ALIVE, which is the case worth "
					                               "capturing");
					vita_thread_force_fault ();
				}
				if (spins == 300000 && !gone) {
					/* FAIL FAST, DO NOT LIMP. Three behaviours have been tried here:
					 *
					 *   steal the lock  -> corrupts the emitted code, and the game
					 *                      faults later somewhere unrelated. Two dumps.
					 *   wait it out     -> the load completes, in ~170s instead of ~49s.
					 *   fault here      -> the run ends immediately, with a message
					 *                      that says to relaunch.
					 *
					 * The player's call, and it is the right one: a crash carries the
					 * information "try again", and a relaunch that hits the fast path
					 * costs 49s against 170s of waiting. Silent degradation is the
					 * worst of the three because it looks like the port is just slow.
					 *
					 * Stealing remains off the table whatever the marker says -- it
					 * trades a legible failure for an illegible one. */
					if (!vita_thread_lock_stall_wait ()) {
						monovita_logf ("monovita: 30s stalled on the code-write lock "
						               "(owner 0x%08X is ALIVE and still working). "
						               "Faulting rather than waiting it out: this "
						               "resolves in about 170s, a relaunch costs about "
						               "50s, and taking the lock over would corrupt "
						               "the code being emitted. RELAUNCH THE GAME. "
						               "Create lock-stall-wait.txt to wait instead.",
						               (unsigned) own);
						vita_thread_force_fault ();
					}
					monovita_logf ("monovita: 30s stalled on the code-write lock "
					               "(owner 0x%08X is ALIVE) and lock-stall-wait.txt is "
					               "present -- waiting to 300s instead of faulting.",
					               (unsigned) own);
				} else {
					if (vita_thread_dump_on_lock_stall ()) {
						monovita_logf ("monovita: stalled on the code-write lock and "
						               "dump-on-lock-stall.txt is present -- faulting "
						               "so the coredump carries the holder's stack.");
						vita_thread_force_fault ();
					}
					monovita_logf ("monovita: %us stalled on the code-write lock "
					               "(owner 0x%08X, %s). Taking it over as a last "
					               "resort: emitted code MAY be racy, but this owner "
					               "is not going to release.",
					               (unsigned) (spins / 10000u), (unsigned) own,
					               gone ? "GONE -- a real leak"
					                    : "alive but stuck for 300s");
					vita_thread_code_lock_force_release ();
				}
			}
			if (0) {
				/* IS THE OWNER DEAD OR MERELY SLOW? THESE NEED OPPOSITE FIXES.
				 *
				 * The message below has always asserted the answer ("Mono unwinds
				 * with longjmp, which skips the cleanup handler"), and that is a
				 * guess baked into a log line. Two runs on hardware disagreed with
				 * each other:
				 *
				 *   - one coredump had the owner thread (0x40020441) **absent** from
				 *     the dump: it had exited, so the lock really was abandoned and
				 *     taking it over was right;
				 *   - another run showed depth=1 with the SAME owner (0x400403A1)
				 *     across ten watchdog samples, i.e. ~20 s with a bracket open,
				 *     which is what a live-but-blocked writer looks like.
				 *
				 * If the owner is alive and mid-emission, this force-release hands a
				 * second writer into the same buffer and *creates* the racy code that
				 * later faults in JIT memory -- the takeover becomes the bug rather
				 * than the recovery. So ask the kernel instead of assuming. */
				unsigned owner = (unsigned) vita_thread_code_lock_owner ();
				SceKernelThreadInfo info;
				int infoRc;

				memset (&info, 0, sizeof (info));
				info.size = sizeof (info);
				infoRc = sceKernelGetThreadInfo ((SceUID) owner, &info);

				if (infoRc < 0) {
					monovita_logf ("monovita: code-write lock owner 0x%08X is GONE "
					               "(sceKernelGetThreadInfo rc=0x%08X) -- the lock "
					               "was genuinely abandoned by a dead thread. Taking "
					               "it over.", owner, (unsigned) infoRc);
				} else {
					monovita_logf ("monovita: code-write lock owner 0x%08X is STILL "
					               "ALIVE (status 0x%08X, prio %d) after 5s with a "
					               "bracket open. Taking the lock over will let a "
					               "second writer into memory this thread may still "
					               "be emitting into -- if JIT code faults shortly "
					               "after this line, THIS is why.",
					               owner, (unsigned) info.status,
					               (int) info.currentPriority);
				}
				/* CAPTURE THE HOLDER INSTEAD OF ROBBING IT, WHEN ASKED.
				 *
				 * The liveness check above answered the question this code had been
				 * guessing at for a long time: on hardware the owner came back
				 * **STILL ALIVE** (status 0x8, priority 159 -- the game thread),
				 * having held a bracket open for five seconds. So the force-release
				 * below is not recovering an abandoned lock, it is taking one away
				 * from a thread that is still inside an emitter, which is how memory
				 * that is being written gets a second writer and how JIT code comes
				 * to fault (observed: pc=0x83505308, in JIT memory, right after a
				 * takeover).
				 *
				 * What is missing is WHY that thread stops for five seconds. status
				 * alone does not say, and a stack does. Faulting here puts every
				 * thread's registers in a coredump, including the holder's, which
				 * scripts/vita-crash.py can symbolise.
				 *
				 * Marker-gated: it converts a recoverable-looking stall into a
				 * deliberate crash, which is the right trade while hunting this and
				 * the wrong one for anybody trying to play. */
				if (vita_thread_dump_on_lock_stall ()) {
					monovita_logf ("monovita: dump-on-lock-stall.txt is present -- "
					               "faulting instead of taking the lock over, so the "
					               "coredump carries the holder's stack.");
					vita_thread_force_fault ();
				}
				vita_thread_code_lock_force_release ();
			}
		}
	}
}

void
vita_thread_force_fault (void)
{
	/* Fault on purpose, so a coredump captures every thread's registers.
	 *
	 * The stall this exists for cannot be caught by the launcher's watchdog: that
	 * fires on "nothing logged for 25 seconds", and during the stall the state
	 * probe and the game are both still logging while the loader thread is the only
	 * thing wedged. The probe knows progress has stopped -- it is the thing counting
	 * maps -- so it is the right place to ask for the dump, and this is the door.
	 *
	 * Deliberately the same mechanism as the suspend-failure path: a store to null.
	 * An abort would not keep the other threads' registers, and the wedged thread's
	 * stack is the entire point. */
	monovita_logf ("monovita: faulting on purpose at the caller's request so the "
	               "coredump keeps every thread's registers; symbolise with "
	               "scripts/vita-crash.py");
	/* FLUSH FIRST. The launcher's log is buffered, so every line written above --
	 * including whichever one explains this fault -- is still in RAM at this point and
	 * dies with the process. Two real captures lost their explanation that way and read
	 * as unexplained crashes. Weak, so a build without the launcher still links. */
	if (monovita_host_log_flush != NULL)
		monovita_host_log_flush ();
	*(volatile int *) 0 = 0xDEAD;
}

/* A heartbeat from managed code, read by the launcher's watchdog.
 *
 * Why this indirection: the stall being chased freezes every MANAGED thread at
 * once -- loader and state probe together -- while native threads (audio, the
 * watchdog) keep running. That is the signature of a stop-the-world that never
 * completes, and it defeats both detectors already present. The launcher's
 * watchdog only knows "something logged recently", and audio logging satisfies
 * that forever. The state probe can tell that progress stopped, but it is itself
 * one of the frozen threads, so it never gets to say so.
 *
 * A counter bumped from managed code and read from a native thread breaks that:
 * when the world stops, the counter stops, and the watchdog is still running to
 * notice. */
static volatile unsigned int g_managed_heartbeat;

void
vita_thread_managed_heartbeat (void)
{
	g_managed_heartbeat += 1;
}

/* Latest managed progress value, for the launcher's watchdog to watch.
 *
 * The managed side already tried to detect its own stall and could not be made to
 * do it reliably -- a check inside the state probe never counted, for reasons that
 * cost more time to chase than the stall itself. The native watchdog, by contrast,
 * is proven: it is what fired the deliberate fault that finally produced a usable
 * coredump. So the managed side does the one thing it is good at -- reading game
 * state and reducing it to a number -- and the detection lives where it works. */
static volatile unsigned int g_managed_progress;

void
vita_thread_managed_progress (unsigned int value)
{
	g_managed_progress = value;
}

unsigned int
vita_thread_managed_progress_value (void)
{
	return g_managed_progress;
}

unsigned int
vita_thread_managed_heartbeat_count (void)
{
	return g_managed_heartbeat;
}
