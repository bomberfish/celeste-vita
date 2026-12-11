/* Runtime selection between official FMOD and the port's fallback. */

#include <stdlib.h>
#include <string.h>

#include <psp2/io/fcntl.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/modulemgr.h>

#include "vita_fmod_dispatch.h"
#include "vita_fmod_error_limit.h"

extern void monovita_logf (const char *fmt, ...);

/* ------------------------------------------------- the official allocator ----
 *
 * The official module's FMOD_Studio_System_Initialize returns ERR_MEMORY with ~287 MB
 * of USER_RW free, so this is not process exhaustion. FMOD's console builds do not
 * assume a usable malloc: whatever heap its default allocator reaches on Vita comes
 * from SceLibc, whose size is configured by an `SceLibcParam` export that libc.suprx
 * imports and that this homebrew does not provide. Supplying our own allocator
 * sidesteps that entirely and is the documented way to do it.
 *
 * Declared here rather than included from src/fmodvita/include/fmod.h on purpose:
 * this file must call the OFFICIAL module's entry point (fmodreal_*), and pulling in
 * that header would also declare the fallback's identically named prototypes. The
 * signature is copied from it verbatim -- fmod.h:796 and the callback typedefs at
 * fmod.h:533-535. F_CALLBACK is empty on ARM, so plain function pointers match. */
typedef void *(*fmod_alloc_cb) (unsigned int size, unsigned int type,
                                const char *sourcestr);
typedef void *(*fmod_realloc_cb) (void *ptr, unsigned int size, unsigned int type,
                                  const char *sourcestr);
typedef void (*fmod_free_cb) (void *ptr, unsigned int type, const char *sourcestr);

extern int fmodreal_FMOD_Memory_Initialize (void *poolmem, int poollen,
                                            fmod_alloc_cb useralloc,
                                            fmod_realloc_cb userrealloc,
                                            fmod_free_cb userfree,
                                            unsigned int memtypeflags)
	__attribute__((weak));

extern int fmodreal_FMOD_Memory_GetStats (int *currentalloced, int *maxalloced,
                                          int blocking) __attribute__((weak));

#define FMOD_MEMORY_ALL 0xFFFFFFFFu

/* The pool size actually handed to FMOD, so the reporting below can put the
 * high-water mark next to the ceiling it is measured against. */
static unsigned int g_fmod_pool_bytes;

static void *
fmod_mem_alloc (unsigned int size, unsigned int type, const char *sourcestr)
{
	(void) type;
	(void) sourcestr;
	return malloc (size);
}

static void *
fmod_mem_realloc (void *ptr, unsigned int size, unsigned int type,
                  const char *sourcestr)
{
	(void) type;
	(void) sourcestr;
	return realloc (ptr, size);
}

static void
fmod_mem_free (void *ptr, unsigned int type, const char *sourcestr)
{
	(void) type;
	(void) sourcestr;
	free (ptr);
}

/* A dedicated pool, because the heap FMOD can otherwise reach is too small.
 *
 * Studio init failed with ERR_MEMORY both before and after our callbacks were
 * installed, which rules the callbacks in and the SIZE out: beforehand FMOD reached
 * SceLibc's heap (unconfigured here -- see above), afterwards it reached newlib's,
 * which the log reports as `c-heap 2949K/24576K`. ~21 MB free is not enough for
 * Studio with Celeste's 1024 virtual channels, while the process as a whole has
 * ~287 MB of USER_RW free. So the memory exists; it is simply not in either heap.
 *
 * A memblock gives FMOD its own region out of that free pool, and passing it as
 * FMOD's fixed pool lets FMOD's own allocator manage it -- which is what the fixed-
 * pool argument is for on consoles, and avoids writing a real allocator here.
 *
 * Sized by a marker file so it can be tuned on the device without a rebuild, the
 * way the rest of this port's knobs work. */
#define FMOD_POOL_MARKER "ux0:data/Celeste/fmod-pool-mb.txt"

/* 48 MB, and this is now measured rather than guessed.
 *
 * With the bank-wide preload skipped (see the policy note below) a run driven into
 * Chapter 3 peaked at 30412K of the 49152K pool -- about 62%. In-level free USER_RW at
 * the same moment was 38912K, so growing the pool would come straight out of that and
 * shrinking it would trade sound reliability for memory the port is not currently short
 * of. Exhausting this pool is not a crash, it is silent sounds, which is exactly the bug
 * that made levels mute, so the headroom is deliberate.
 *
 * Re-derive it from the "fmod-trace: ... peak NK" line rather than adjusting it by feel. */
#define FMOD_POOL_DEFAULT_MB 48

static unsigned int
read_pool_mb (void)
{
	char buf[16];
	SceUID fd = sceIoOpen (FMOD_POOL_MARKER, SCE_O_RDONLY, 0777);
	int n, v = 0, i;

	if (fd < 0)
		return FMOD_POOL_DEFAULT_MB;
	n = sceIoRead (fd, buf, sizeof (buf) - 1);
	sceIoClose (fd);
	if (n <= 0)
		return FMOD_POOL_DEFAULT_MB;
	buf[n] = 0;
	for (i = 0; buf[i] >= '0' && buf[i] <= '9'; i += 1)
		v = v * 10 + (buf[i] - '0');
	if (v < 4 || v > 192) {
		monovita_logf ("fmod: %s says %d MB, which is out of range; using %d",
		               FMOD_POOL_MARKER, v, FMOD_POOL_DEFAULT_MB);
		return FMOD_POOL_DEFAULT_MB;
	}
	return (unsigned int) v;
}

static void *
alloc_fmod_pool (unsigned int *out_len)
{
	unsigned int len = read_pool_mb () * 1024u * 1024u;
	void *base = NULL;
	SceUID id;

	/* 1 MB granularity: comfortably above USER_RW's 4 KB requirement, and it keeps
	 * the reported figure honest rather than silently rounded. */
	len = (len + 0xFFFFFu) & ~0xFFFFFu;
	id = sceKernelAllocMemBlock ("fmod_pool", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, len,
	                             NULL);
	if (id < 0) {
		monovita_logf ("fmod: could not reserve a %u MB pool (0x%08X)",
		               len / (1024u * 1024u), (unsigned) id);
		return NULL;
	}
	if (sceKernelGetMemBlockBase (id, &base) < 0 || base == NULL) {
		sceKernelFreeMemBlock (id);
		monovita_logf ("fmod: reserved a pool but could not map it");
		return NULL;
	}
	*out_len = len;
	g_fmod_pool_bytes = len;
	return base;
}

/* Must run before ANY other call into the module -- FMOD rejects it once a system
 * exists. vita_fmod_official_active() is the right place: it is reached from the
 * P/Invoke resolver on the first symbol lookup of any kind, which is well before
 * Celeste's Audio.Init. */
static void
install_official_allocator (void)
{
	int rc;

	/* Ask FMOD to explain itself before anything else happens: Debug_Initialize is only
	 * effective before System_Create, and this is the earliest FMOD call the port makes.
	 *
	 * This call belongs HERE, ahead of both allocator branches. It was first placed
	 * after the callback-allocator Memory_Initialize -- a branch the pool path returns
	 * before ever reaching -- so it never ran and the log stayed silent about it. That
	 * is the same mistake as putting the lock-stall fault where a live owner never
	 * arrives: a diagnostic on an untaken branch reports nothing and looks like
	 * evidence of absence. */
	vita_fmod_at9_debug_init ();

	if (fmodreal_FMOD_Memory_Initialize == NULL) {
		monovita_logf ("fmod: FMOD_Memory_Initialize is not bound; leaving the "
		               "module's own allocator in place");
		return;
	}
	{
		unsigned int len = 0;
		void *pool = alloc_fmod_pool (&len);

		if (pool != NULL) {
			/* FMOD requires the callbacks to be NULL when a fixed pool is given. */
			rc = fmodreal_FMOD_Memory_Initialize (pool, (int) len, NULL, NULL, NULL,
			                                      FMOD_MEMORY_ALL);
			if (rc == 0) {
				monovita_logf ("fmod: gave the official module a %u MB pool at %p",
				               len / (1024u * 1024u), pool);
				return;
			}
			monovita_logf ("fmod: FMOD_Memory_Initialize rejected the %u MB pool "
			               "(%d); falling back to our callbacks",
			               len / (1024u * 1024u), rc);
		}
	}

	/* No pool: let FMOD call us, which at least beats whatever heap it would find
	 * on its own, and says so plainly if Studio still cannot fit. */
	rc = fmodreal_FMOD_Memory_Initialize (NULL, 0, fmod_mem_alloc, fmod_mem_realloc,
	                                      fmod_mem_free, FMOD_MEMORY_ALL);
	if (rc != 0)
		monovita_logf ("fmod: FMOD_Memory_Initialize failed (%d); Studio init will "
		               "probably report ERR_MEMORY", rc);
	else
		monovita_logf ("fmod: installed our callback allocator (newlib heap, ~21 MB "
		               "free -- Studio may still report ERR_MEMORY)");
}

/* The module's own name, read out of the binary with tools/read-vita-prx.py. Note
 * that it is NOT the filename and NOT the library name:
 *
 *   file libfmodstudio.suprx / module "FMODStudio" / library "libfmodstudio"
 *
 * Confusing the three cost most of a night; see load_fmod_modules in the launcher. */
#define FMOD_MODULE_NAME "FMODStudio"

/* WHY THIS IS NO LONGER A SYMBOL-ADDRESS TEST.
 *
 * This used to be `&fmodreal_FMOD_Studio_System_Create == NULL`, on the theory that
 * a weak import with a non-NULL address had been bound by the loader. That test can
 * never work, and it silently reported the wrong answer for every measurement taken
 * during bring-up.
 *
 * The address of a stub is a LINK-time property: it is non-NULL if the archive member
 * was linked in and zero if it was not. It says nothing about what the module manager
 * did at load time. And because the dispatch table declared every one of these
 * symbols weakly, a weak undefined reference never pulled the members out of the
 * archive at all -- the binary had no .vitalink.fstubs.libfmodstudio section, all 478
 * addresses were zero, and the log dutifully reported "0 of 478 imports bound" no
 * matter what the console did. Now that the archive is whole-archived the addresses
 * are always non-NULL, which makes the old test wrong in the opposite direction: it
 * would claim the official engine is active on a console with no FMOD at all, and
 * then call into unbound import stubs.
 *
 * Asking the kernel which modules are in the process is a real runtime fact. */
static int
official_module_present (void)
{
	SceUID uids[128];
	SceSize n = sizeof (uids) / sizeof (uids[0]);
	int rc = sceKernelGetModuleList (0xFF, uids, &n);
	SceSize k;

	if (rc < 0) {
		monovita_logf ("fmod: could not list modules (0x%08X); assuming the official "
		               "module is absent", (unsigned) rc);
		return 0;
	}
	for (k = 0; k < n; k += 1) {
		SceKernelModuleInfo mi;

		memset (&mi, 0, sizeof (mi));
		mi.size = sizeof (mi);
		if (sceKernelGetModuleInfo (uids[k], &mi) >= 0
		    && strcmp (mi.module_name, FMOD_MODULE_NAME) == 0)
			return 1;
	}
	return 0;
}

/* Opt-out, so the fallback can be exercised on a console that HAS the modules --
 * otherwise the fallback silently stops being tested the moment this works. */
static int
official_disabled (void)
{
	static int loaded = 0;
	static int off = 0;

	if (!loaded) {
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/no-official-fmod.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			sceIoClose (fd);
			off = 1;
		}
	}
	return off;
}

int
vita_fmod_official_active (void)
{
	static int loaded = 0;
	static int active = 0;

	if (!loaded) {
		loaded = 1;
		if (official_disabled ()) {
			monovita_logf ("fmod: no-official-fmod.txt present; using the built-in "
			               "audio engine even though the module may be available");
			active = 0;
		} else if (!official_module_present ()) {
			monovita_logf ("fmod: module '%s' is not in this process; using the "
			               "built-in audio engine", FMOD_MODULE_NAME);
			active = 0;
		} else {
			unsigned int i, have = 0;

			/* Report the linked state too. "the module is loaded" says nothing about
			 * whether this table can reach it: with the stub archive unlinked every
			 * addr here is NULL, and an earlier build logged a confident "routing 478
			 * entry points" while routing none of them. */
			for (i = 0; i < g_fmod_official_count; i += 1) {
				if (g_fmod_official[i].addr != NULL)
					have += 1;
			}
			active = 1;
			install_official_allocator ();
			monovita_logf ("fmod: module '%s' is loaded; %u of %u stub addresses are "
			               "linked -- routing to the official engine",
			               FMOD_MODULE_NAME, have, g_fmod_official_count);
			if (have != g_fmod_official_count)
				monovita_logf ("fmod: %u entry point(s) have no linked stub and will "
				               "use the fallback",
				               g_fmod_official_count - have);
		}
	}
	return active;
}

/* How much of the pool FMOD is really using.
 *
 * The 48 MB default was a first guess: 24 MB (newlib's whole heap) was demonstrably
 * too little, and 48 happened to work. That is not a measurement, and the pool is
 * taken out of a memory budget this port is otherwise careful with -- free USER_RW
 * drops from 136 MB to 72 MB across a load with it reserved. maxalloced is the number
 * that should set the default, so print it rather than guess again.
 *
 * Returns 0 when there is nothing to report (fallback engine, or the symbol is
 * unbound), so the caller can stay silent instead of logging zeroes. */
int
vita_fmod_official_mem (unsigned int *cur_k, unsigned int *max_k, unsigned int *pool_k)
{
	int cur = 0, max = 0;

	if (!vita_fmod_official_active () || fmodreal_FMOD_Memory_GetStats == NULL
	    || g_fmod_pool_bytes == 0)
		return 0;
	/* blocking=0: this runs from the status heartbeat on the main thread, and the
	 * blocking form waits on FMOD's mixer lock. An approximate figure that never
	 * stalls a frame is the right trade for a diagnostic. */
	if (fmodreal_FMOD_Memory_GetStats (&cur, &max, 0) != 0)
		return 0;
	*cur_k = (unsigned int) (cur / 1024);
	*max_k = (unsigned int) (max / 1024);
	*pool_k = g_fmod_pool_bytes / 1024u;
	return 1;
}


/* ------------------------------------------------------ behaviour policy ----
 *
 * WHY THE PORT HAS TO OVERRIDE ONE CALL. Celeste's Audio.Banks.Load does this
 * (ref-celeste-wasm/Audio.cs:32):
 *
 *     CheckFmod(system.loadBankFile(path + ".bank", LOAD_BANK_FLAGS.NORMAL, out bank));
 *     bank.loadSampleData();          // note: result DISCARDED
 *
 * loadSampleData on a whole bank makes every sample in it resident. Celeste's banks
 * total 635 MB -- sfx.bank alone is 157 MB -- against roughly 330 MB of USER_RW on
 * this console, most of it already spent on textures and the managed heap. So there
 * is no pool size that can satisfy it: measured with a 48 MB pool, the pool filled to
 * 49128K of 49152K and every bank after the second reported its sample data as
 * FMOD_STUDIO_LOADING_STATE_ERROR. Master Bank's samples fit, which is why the
 * world-map ambience played and a level was then completely silent. Nothing was
 * logged because the game throws the result away.
 *
 * WHY SKIPPING IT IS SAFE, rather than a workaround that trades away sound. Celeste
 * does not depend on the bulk preload: every sound it plays goes through
 * Audio.GetEventDescription (Audio.cs:429), which calls desc.loadSampleData() for
 * that one event and caches it, and Audio.ReleaseUnusedDescriptions (Audio.cs:452)
 * calls unloadSampleData() once an event has no live instances. That per-event path is
 * the game's own memory management; the bank-wide call is a desktop optimisation to
 * avoid first-play hitches. Dropping it leaves the resident set proportional to what
 * is actually playing.
 *
 * Only the BANK-wide entry point is intercepted. FMOD_Studio_EventDescription_-
 * LoadSampleData is deliberately left alone -- it is the mechanism this relies on.
 *
 * Returning FMOD_OK is honest towards the caller: Celeste discards it, and the sample
 * data it needs does get loaded, just later and per event.
 */
extern int fmodreal_FMOD_Studio_Bank_LoadSampleData (void *bank) __attribute__((weak));
extern int fmodreal_FMOD_Studio_System_Update (void *system) __attribute__((weak));
extern int fmodreal_FMOD_Studio_System_Initialize (void *system, int maxchannels,
                                                  unsigned int studioflags,
                                                  unsigned int flags,
                                                  void *extradriverdata)
	__attribute__((weak));

/* Celeste asks for 1024 virtual channels (Audio.cs:186), and this leaves it alone.
 *
 * MEASURED, NOT ASSUMED, AND THE ASSUMPTION WAS WRONG. The theory was that FMOD sizes
 * per-channel state at initialise and charges it to the same pool as sample data, so
 * 1024 channels were eating roughly 26 MB of the 48 MB pool. Clamping to 128 and
 * comparing the pool immediately after Initialize:
 *
 *     1024 channels -> pool 2178K
 *      128 channels -> pool 1112K
 *
 * About 1 MB. The pool still peaked at 99% afterwards, so channel count was never where
 * the memory went -- bank METADATA is the bulk of it (sfx.bank alone declares 15162
 * objects, music.bank 7703) and that is loaded by loadBankFile whatever this is set to.
 *
 * So the clamp is off by default. Lowering it risks FMOD stealing voices in a dense
 * scene, which is a real behavioural change, and there is no measured benefit to pay for
 * it. The knob stays because it costs nothing and the measurement above is easy to
 * repeat: fmod-channels.txt sets a lower value without a rebuild. */
#define FMOD_CHANNELS_DEFAULT 1024

static int
wanted_channels (int asked)
{
	char buf[16];
	SceUID fd;
	int v = FMOD_CHANNELS_DEFAULT;

	fd = sceIoOpen ("ux0:data/Celeste/fmod-channels.txt", SCE_O_RDONLY, 0777);
	if (fd >= 0) {
		int n = sceIoRead (fd, buf, sizeof (buf) - 1);

		sceIoClose (fd);
		if (n > 0) {
			int parsed = 0, i;

			buf[n] = 0;
			for (i = 0; buf[i] >= '0' && buf[i] <= '9'; i += 1)
				parsed = parsed * 10 + (buf[i] - '0');
			if (parsed >= 16 && parsed <= 1024)
				v = parsed;
		}
	}
	/* Never raise what the game asked for -- only lower it. */
	return asked > 0 && asked < v ? asked : v;
}

/* Handed to the AT9 probe after Initialize returns; CreateSound needs a system that is
 * already initialised, so the probe cannot run from inside the settings block above. */
static void *g_probe_core;

extern int fmodreal_FMOD_Studio_System_GetLowLevelSystem (void *studio, void **core)
	__attribute__((weak));
extern int fmodreal_FMOD_System_SetSoftwareChannels (void *core, int n)
	__attribute__((weak));
extern int fmodreal_FMOD_System_GetAdvancedSettings (void *core, void *settings)
	__attribute__((weak));
extern int fmodreal_FMOD_System_SetCallback (void *core, void *cb, unsigned int mask)
                                            __attribute__((weak));

/* FMOD'S OWN ERROR REPORTING, WITHOUT THE LOGGING BUILD.
 *
 * FMOD_Debug_Initialize returns ERR_UNSUPPORTED on this release module, so FMOD normally
 * says nothing: a rebuilt bank loads and plays silence, and AT9 returns a bare
 * ERR_INTERNAL. Getting the logging build (libfmodstudioL.suprx) turned out to be blocked
 * -- it is SELF-encrypted with a newer sdk_type and the kernel refuses it (0x800F0516).
 *
 * But FMOD_SYSTEM_CALLBACK_TYPE_ERROR (128) fires on internal errors in RELEASE builds
 * too, and cmddata1 points at FMOD_ERRORCALLBACK_INFO:
 *
 *   +0  FMOD_RESULT result
 *   +4  instancetype
 *   +8  void *instance
 *   +12 const char *functionname
 *   +16 const char *functionparams
 *
 * which names the failing call. That is most of what the logging build would have given,
 * for the cost of one SetCallback. */
#define FMOD_SYSTEM_CALLBACK_ERROR 128u

static int
fmod_error_callback (void *system, unsigned int type, void *cmddata1, void *cmddata2,
                    void *userdata)
{
	(void) system; (void) cmddata2; (void) userdata;

	if (type == FMOD_SYSTEM_CALLBACK_ERROR && cmddata1 != NULL) {
		const char *const *fn = (const char *const *) ((char *) cmddata1 + 12);
		const char *const *fp = (const char *const *) ((char *) cmddata1 + 16);
		int rc = *(const int *) cmddata1;
		const char *name = (fn && *fn) ? *fn : "?";

		/* FILTER THIS PORT'S OWN NOISE. The residency layer probes descriptions it may
		 * not own yet, so getPath returns ERR_EVENT_NOTFOUND and unloadSampleData
		 * returns ERR_STUDIO_NOT_LOADED by the hundred. Both are expected here and both
		 * buried the one line that mattered -- 52 ERR_MEMORY failures from
		 * System::createSound -- under 436 lines of chatter. */
		int noise = (rc == 74 && strstr (name, "getPath") != NULL)
		            || (rc == 76 && strstr (name, "unloadSampleData") != NULL)
		            || (rc == 46 && strstr (name, "getEventList") != NULL);

		if (!noise) {
			const char *parameters = (fp && *fp) ? *fp : "";
			unsigned occurrence;
			if (vita_fmod_should_log_error(rc, name, parameters, &occurrence)) {
				if (occurrence > 1)
					monovita_logf("fmod-error: %s(%s) -> %d %s (occurrence %u)",
					    name, parameters, rc, vita_fmod_result_name(rc), occurrence);
				else
					monovita_logf("fmod-error: %s(%s) -> %d %s", name,
					    parameters, rc, vita_fmod_result_name(rc));
			}
		}
	}
	return 0;
}

extern int fmodreal_FMOD_System_SetAdvancedSettings (void *core, void *settings)
	__attribute__((weak));

/* Cap concurrent VORBIS DECODERS, which is the cost itself rather than a proxy for it.
 *
 * The voice cap below limits how many voices are mixed; this limits how many of them may
 * be decoding Vorbis at once, and Vorbis decode is where the measured dsp time goes --
 * Celeste's banks are Vorbis, and the Vita's hardware decoder only handles ATRAC9, so
 * every voice is decoded on the CPU. FMOD virtualises voices that cannot get a codec, so
 * the effect is the same shape as the voice cap but aimed precisely at the expensive
 * part: a long quiet tail still occupies a voice, it just stops paying for a decoder.
 *
 * GET THEN MODIFY, never a struct built here. FMOD_ADVANCEDSETTINGS is large, versioned
 * by its own cbSize, and src/fmodvita's copy is this port's RECONSTRUCTION of it rather
 * than Sony's header -- writing a locally-built struct into the official module would be
 * trusting that reconstruction with a memory write. Asking FMOD to fill it first means
 * FMOD decides the layout and validates the size; this code only changes one field of
 * what came back, and bails if the get is refused.
 *
 * The struct is handled as an opaque byte buffer with the field located by offset,
 * because that is what the reconstruction can actually be trusted for: cbSize is first
 * and maxVorbisCodecs is the fifth int, which is stable across FMOD 1.10.x. */
#define FMOD_ADV_MAXVORBIS_OFFSET (4 * sizeof (int))   /* cbSize, MPEG, ADPCM, XMA, ... */
/* maxAT9Codecs is the field after maxVorbisCodecs:
 *   cbSize, maxMPEGCodecs, maxADPCMCodecs, maxXMACodecs, maxVorbisCodecs, maxAT9Codecs
 *
 * MEASURED, AND NOT THE CAUSE OF ANYTHING. The theory was that a codec-instance limit of
 * zero would make ATRAC9 samples silent with no error. The module reports
 * maxAT9Codecs 0 -- but it reports maxVorbisCodecs 0 as well, and Vorbis plays fine.
 * So 0 is FMOD's "use the default", not "no instances", and this field never explained
 * the AT9 silence. The raise below is kept only because a real ceiling is cheap
 * insurance once many AT9 voices play at once; do not read it as a fix. */
#define FMOD_ADV_MAXAT9_OFFSET    (5 * sizeof (int))
/* TWO, not sixteen. The Vita's ATRAC9 decode is hardware and FMOD's own answer is that
 * "AT9 hardware only allows a couple of decoders at once"
 * (qa.fmod.com/t/at9-on-psvita/12419). Asking for 16 made every music stream fail:
 *
 *   System::createSound(, 0x02000082, ...) -> 38 ERR_MEMORY     x52
 *
 * where 0x02000082 is CREATESTREAM|LOOP_NORMAL|IGNORETAGS, i.e. exactly Celeste's music.
 * The banks and the FSB5 metadata were fine; the reservation was impossible. Found by
 * FMOD's own error callback in one boot, after a day of inferring from silence. */
#define FMOD_AT9_CODECS_DEFAULT   2
#define FMOD_ADV_BYTES 512                             /* far larger than 1.10 needs */
#define FMOD_VORBIS_CODECS_DEFAULT 12

/* How many voices FMOD may actually MIX. Measured in the Old Site chase:
 *
 *   FMOD cpu total 167.2% (dsp 102.2, stream 60.9) | 17 channels, 16 real
 *   FMOD cpu total 105.0% (dsp  82.4, stream 10.5) | 48 channels, 34 real
 *   FMOD cpu total  38.7% (dsp  18.5, stream 19.7) |  2 channels   <- idle
 *
 * Over 100% means the mixer cannot produce audio as fast as it is consumed: that is the
 * audio stutter, and the CPU it takes is the frame pacing. Fitting those points gives
 * roughly a 20% fixed cost plus ~1.5% per mixed voice -- Vorbis decode with no hardware
 * help on a Cortex-A9, because Celeste's banks are Vorbis and Sony's hardware decoder
 * only does ATRAC9.
 *
 * maxchannels (what Celeste passes to Initialize) is the VIRTUAL limit and costs almost
 * nothing; SetSoftwareChannels is the number actually rendered. Capping it makes FMOD
 * virtualise the rest, and it virtualises by audibility -- the voices dropped are the
 * quietest, which in a Celeste scene means the tail of an overlapping burst rather than
 * anything a player is listening to.
 *
 * 24 is chosen against the data rather than by feel: the chase peaked at 34 real voices,
 * so 24 removes about a third of the per-voice cost while leaving more simultaneous
 * voices than any deliberate sound design in this game uses. fmod-voices.txt overrides
 * it, and 0 disables the cap entirely for comparison. */
#define FMOD_VOICES_DEFAULT 24

static int
wanted_voices (void)
{
	char buf[16];
	SceUID fd = sceIoOpen ("ux0:data/Celeste/fmod-voices.txt", SCE_O_RDONLY, 0777);
	int v = FMOD_VOICES_DEFAULT;

	if (fd >= 0) {
		int n = sceIoRead (fd, buf, sizeof (buf) - 1);

		sceIoClose (fd);
		if (n > 0) {
			int parsed = 0, i;

			buf[n] = 0;
			for (i = 0; buf[i] >= '0' && buf[i] <= '9'; i += 1)
				parsed = parsed * 10 + (buf[i] - '0');
			if (parsed == 0 || (parsed >= 4 && parsed <= 256))
				v = parsed;          /* 0 == leave FMOD's default alone */
		}
	}
	return v;
}

static int
pol_System_Initialize (void *system, int maxchannels, unsigned int studioflags,
                       unsigned int flags, void *extradriverdata)
{
	int use = wanted_channels (maxchannels);

	if (fmodreal_FMOD_Studio_System_Initialize == NULL)
		return 0;

	/* Before Studio initialises, which is the only point the core system will accept
	 * this: afterwards SetSoftwareChannels returns ERR_INITIALIZED. */
	{
		int voices = wanted_voices ();
		void *core = NULL;
		int haveCore = 0;

		if (voices > 0
		    && fmodreal_FMOD_Studio_System_GetLowLevelSystem != NULL
		    && fmodreal_FMOD_System_SetSoftwareChannels != NULL
		    && fmodreal_FMOD_Studio_System_GetLowLevelSystem (system, &core) == 0
		    && core != NULL) {
			int rc = fmodreal_FMOD_System_SetSoftwareChannels (core, voices);

			monovita_logf ("fmod: mixing at most %d voice(s)%s -- dsp was 77-102%% of "
			               "the mixer's budget in the Old Site chase at up to 34 real "
			               "voices", voices,
			               rc == 0 ? "" : " (REJECTED, leaving FMOD's default)");
			haveCore = 1;
		}
		if (!haveCore
		    && fmodreal_FMOD_Studio_System_GetLowLevelSystem != NULL
		    && fmodreal_FMOD_Studio_System_GetLowLevelSystem (system, &core) == 0
		    && core != NULL)
			haveCore = 1;

		if (haveCore
		    && fmodreal_FMOD_System_GetAdvancedSettings != NULL
		    && fmodreal_FMOD_System_SetAdvancedSettings != NULL) {
			unsigned char adv[FMOD_ADV_BYTES];
			int *cb = (int *) adv;
			int *maxVorbis = (int *) (adv + FMOD_ADV_MAXVORBIS_OFFSET);

			memset (adv, 0, sizeof (adv));
			/* FMOD reads cbSize to decide which fields it may touch. Claim the size
			 * of the struct as src/fmodvita models it, not the buffer's size. */
			*cb = (int) sizeof (int) * 9
			      + (int) (sizeof (void *) * 2)
			      + (int) (sizeof (float) * 4)
			      + (int) sizeof (unsigned int)
			      + 4                                  /* profilePort + padding */
			      + (int) sizeof (unsigned int)
			      + (int) sizeof (float)
			      + (int) (sizeof (int) * 2)
			      + (int) (sizeof (unsigned int) * 3)
			      + (int) sizeof (int)
			      + (int) (sizeof (unsigned int) * 2);
			g_probe_core = core;      /* the probe needs an initialised core system */
			if (fmodreal_FMOD_System_SetCallback != NULL) {
				SceUID limit = sceIoOpen("ux0:data/Celeste/fmod-log-limit.txt", SCE_O_RDONLY, 0777);
				char mode[16] = { 0 };
				vita_fmod_limit_errors(limit >= 0);
				vita_fmod_limit_repeated_errors(0);
				if (limit >= 0) {
					sceIoRead(limit, mode, sizeof(mode) - 1);
					sceIoClose(limit);
					monovita_logf("fmod-log-limit: repeated missing layer errors throttled");
					/* Retain the old mode for comparisons on the same binary. */
					if (strncmp(mode, "layers", 6) != 0) {
						vita_fmod_limit_repeated_errors(1);
						monovita_logf("fmod-log-limit: repeated handle and ambience errors throttled");
					}
				}
				int cbrc = fmodreal_FMOD_System_SetCallback (core,
				               (void *) fmod_error_callback, FMOD_SYSTEM_CALLBACK_ERROR);

				monovita_logf ("fmod: error callback %s (%d) -- FMOD will now name the "
				               "function behind an internal failure",
				               cbrc == 0 ? "registered" : "REFUSED", cbrc);
			}
			if (fmodreal_FMOD_System_GetAdvancedSettings (core, adv) == 0) {
				int *maxAT9 = (int *) (adv + FMOD_ADV_MAXAT9_OFFSET);
				int beforeV = *maxVorbis;
				int beforeAT9 = *maxAT9;

				monovita_logf ("fmod: codec limits as the module reports them -- "
				               "maxVorbisCodecs %d, maxAT9Codecs %d%s",
				               beforeV, beforeAT9,
				               beforeAT9 == 0 && beforeV == 0
				                   ? "  (both 0 = FMOD's default, not a zero ceiling)"
				                   : "");
				*maxVorbis = FMOD_VORBIS_CODECS_DEFAULT;
				/* Set, not raise: if the module defaults higher than the hardware can
				 * reserve, leaving it alone reproduces the ERR_MEMORY. */
				*maxAT9 = FMOD_AT9_CODECS_DEFAULT;
				if (fmodreal_FMOD_System_SetAdvancedSettings (core, adv) == 0)
					monovita_logf ("fmod: maxVorbisCodecs %d -> %d, maxAT9Codecs %d -> %d",
					               beforeV, *maxVorbis, beforeAT9, *maxAT9);
				else
					monovita_logf ("fmod: SetAdvancedSettings refused; leaving "
					               "maxVorbisCodecs at %d and maxAT9Codecs at %d",
					               beforeV, beforeAT9);
			} else {
				monovita_logf ("fmod: GetAdvancedSettings refused (cbSize %d is "
				               "probably not a layout this module knows) -- not "
				               "touching codec limits", *cb);
			}
		}
	}
	if (use != maxchannels)
		monovita_logf ("fmod: initialising with %d channels instead of %d (per-channel "
		               "state is charged to the same pool as sample data)",
		               use, maxchannels);
	{
		int rc = fmodreal_FMOD_Studio_System_Initialize (system, use, studioflags, flags,
		                                                extradriverdata);

		if (rc == 0)
			vita_fmod_at9_probe (g_probe_core);
		return rc;
	}
}

/* System_Update is wrapped for two reasons that have nothing to do with updating.
 *
 * It is the only call that hands native code the FMOD_STUDIO_SYSTEM handle -- Celeste
 * owns it and never passes it out -- and it runs every frame, which makes it the
 * natural place to drive sample-residency maintenance. This used to live in the trace
 * layer, which meant the handle was only captured when tracing was switched on; the
 * residency work must run always, so it belongs here. */
static int
pol_System_Update (void *system)
{
	int r = fmodreal_FMOD_Studio_System_Update != NULL
		? fmodreal_FMOD_Studio_System_Update (system)
		: 0;

	vita_fmod_trace_update (system);
	vita_fmod_samples_tick (system);
	vita_fmod_at9_probe_tick ();
	return r;
}

static int
preload_banks_forced (void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded) {
		SceUID fd;
		loaded = 1;
		fd = sceIoOpen ("ux0:data/Celeste/fmod-preload-banks.txt", SCE_O_RDONLY, 0777);
		if (fd >= 0) {
			sceIoClose (fd);
			on = 1;
		}
	}
	return on;
}

static int
pol_Bank_LoadSampleData (void *bank)
{
	static unsigned int skipped;

	if (preload_banks_forced ()) {
		/* Escape hatch, so the original behaviour can be compared against without a
		 * rebuild. Expect ERR sample states and a silent level. */
		return fmodreal_FMOD_Studio_Bank_LoadSampleData != NULL
			? fmodreal_FMOD_Studio_Bank_LoadSampleData (bank)
			: 0;
	}
	skipped += 1;
	if (skipped <= 8)
		monovita_logf ("fmod: skipping bank-wide loadSampleData (#%u); samples load "
		               "per event instead -- see the policy note in "
		               "vita_fmod_dispatch.c", skipped);
	return 0;   /* FMOD_OK */
}

extern int fmodreal_FMOD_Studio_System_LoadBankFile (void *system, const char *file,
                                                    unsigned int flags, void **bank)
                                                    __attribute__((weak));

/* WHY BANK LOADS ARE TRACED. A rebuilt bank failed with ERR_FILE_BAD and the managed
 * exception carries no filename, so there was no way to tell WHICH bank FMOD rejected --
 * and reverting one to bisect costs a multi-hundred-megabyte transfer each time. The path
 * and result are one log line and settle it immediately. */
static int
pol_System_LoadBankFile (void *system, const char *file, unsigned int flags, void **bank)
{
	int rc;

	if (fmodreal_FMOD_Studio_System_LoadBankFile == NULL)
		return 68;                     /* ERR_UNSUPPORTED */
	rc = fmodreal_FMOD_Studio_System_LoadBankFile (system, file, flags, bank);
	monovita_logf ("fmod: loadBankFile('%s') flags=0x%x -> %d %s",
	               file ? file : "(null)", flags, rc, vita_fmod_result_name (rc));
	return rc;
}

static const struct { const char *name; void *fn; } g_fmod_policy[] = {
	{ "FMOD_Studio_System_LoadBankFile", (void *) pol_System_LoadBankFile },
	{ "FMOD_Studio_Bank_LoadSampleData", (void *) pol_Bank_LoadSampleData },
	{ "FMOD_Studio_System_Update",       (void *) pol_System_Update },
	{ "FMOD_Studio_System_Initialize",   (void *) pol_System_Initialize },
};

static void *
policy_lookup (const char *name)
{
	unsigned int i;

	for (i = 0; i < sizeof (g_fmod_policy) / sizeof (g_fmod_policy[0]); i += 1) {
		if (strcmp (g_fmod_policy[i].name, name) == 0)
			return g_fmod_policy[i].fn;
	}
	return NULL;
}

void *
vita_fmod_official_lookup (const char *name)
{
	unsigned int i;

	if (name == NULL || !vita_fmod_official_active ())
		return NULL;

	/* Policy first: these change behaviour and must apply whether or not tracing is
	 * on, so they outrank the trace wrappers below. */
	{
		void *pol = policy_lookup (name);

		if (pol != NULL)
			return pol;
	}

	/* Tracing wins when it is on, so a traced entry point is the one Mono caches.
	 * It forwards to exactly the same official function, so this changes what gets
	 * logged and nothing else. */
	{
		void *traced = vita_fmod_trace_lookup (name);

		if (traced != NULL)
			return traced;
	}

	/* Linear, and that is fine: this runs once per distinct P/Invoke entry point
	 * during startup, not per call. Mono caches the resolved address. */
	for (i = 0; i < g_fmod_official_count; i += 1) {
		if (strcmp (g_fmod_official[i].name, name) == 0) {
			/* First few only: enough to prove routing actually happens without
			 * turning startup into a wall of 478 lines. */
			static unsigned int shown = 0;

			if (shown < 5 && g_fmod_official[i].addr != NULL) {
				shown += 1;
				monovita_logf ("fmod: -> official '%s' at %p", name,
				               g_fmod_official[i].addr);
			}
			/* Still NULL-checked, but for a different reason than before: the stubs
			 * are whole-archived so every address here is non-NULL in a normal
			 * build. It stays as a guard for a partial or hand-edited symbol list,
			 * where a missing entry must fall back rather than jump to zero. */
			if (g_fmod_official[i].addr != NULL)
				return g_fmod_official[i].addr;
			monovita_logf ("fmod: '%s' has no official stub; using the fallback",
			               name);
			return NULL;
		}
	}
	return NULL;
}
