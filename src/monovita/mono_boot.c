extern void vita_prof_enable (int on);
extern void vita_prof_report (const char *what, int topN);
/* mono_boot.c — bring up the Mono runtime and run Celeste.exe.
 *
 * Ordering in monovita_run() is not arbitrary; each step depends on the one
 * before it, and getting it wrong produces failures that look like something
 * else entirely. The sequence and the reason for each step are in the comments
 * below.
 *
 * This file is compiled against Mono's public embedding headers only
 * (mono/jit/jit.h and mono/metadata/...), not its internals, so it does not need the
 * build tree's config.h.
 */

#include "mono_boot.h"

/* Where Mono's own log goes; readable over FTP next to the launcher log. */
#define MONOVITA_MONO_LOG "ux0:data/Celeste/mono.log"

#include "vita_mmap.h"
#include "vita_codeman.h"
#include "vita_dl.h"
#include "vita_thread.h"

#include <mono/utils/mono-logger.h>
#include <psp2/io/fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* eglib's three logging hooks, declared rather than included.
 *
 * This file is part of monovita_embed, which deliberately sees only Mono's
 * PUBLIC embedding headers; eglib's header is internal, and pulling it in here
 * would break that split (see src/monovita/CMakeLists.txt). These three have a
 * stable C signature and the log level is a plain enum, so declaring them keeps
 * the layering honest. They are what g_error, g_assert and g_print resolve to,
 * which is how Mono reports every fatal startup problem.
 *
 * The real symbols carry eglib's monoeg_ prefix: its header macro-renames them,
 * so the unprefixed names only exist for code that includes it. */
typedef void (*mv_glog_func) (const char *log_domain, int log_level,
                              const char *message, void *user_data);
typedef void (*mv_gprint_func) (const char *string);
/* Internal, like mono_trace_set_logdest_string below: declared rather than
 * pulling in mono-logger-internals.h, which drags in far more than this. */
extern void mono_trace_set_logdest_string (const char *value);

extern mv_glog_func   monoeg_log_set_default_handler (mv_glog_func func, void *user_data);
extern mv_gprint_func monoeg_set_print_handler       (mv_gprint_func func);
extern mv_gprint_func monoeg_set_printerr_handler    (mv_gprint_func func);

#include <mono/jit/jit.h>
#include <mono/metadata/appdomain.h>
#include <mono/metadata/class.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/exception.h>
#include <mono/metadata/object.h>
#include <mono/metadata/environment.h>
#include <mono/metadata/mono-config.h>
#include <mono/metadata/mono-debug.h>
#include <mono/metadata/mono-gc.h>
#include <mono/utils/mono-publib.h>

/* ---------------------------------------------------------------------- */

static int  g_interp_mode = MONOVITA_INTERP_OFF;
static int  g_running;
static int  g_jit_available = -1;   /* -1 unknown, 0 no, 1 yes */

/* Celeste targets .NET Framework 4.5; its assemblies reference mscorlib
 * 4.0.0.0. The matching Mono runtime version string is "v4.0.30319" — the
 * same one .NET Framework 4.x uses. Passing "v2.0.50727" here would make Mono
 * load the 2.0 profile BCL and every assembly reference would fail to
 * resolve. */
#define MONOVITA_RUNTIME_VERSION "v4.0.30319"

/* The domain name is cosmetic but shows up in exception traces and in
 * AppDomain.CurrentDomain.FriendlyName, which Celeste does not use but Everest
 * would. */
#define MONOVITA_DOMAIN_NAME "Celeste"

/*
 * Mono's machine.config. We supply it in memory rather than shipping an
 * etc/mono/4.5/machine.config, for two reasons:
 *   - one less file that can be missing or stale on the user's memory card;
 *   - the DllMap entries below must agree with the P/Invoke table in
 *     vita_pinvoke.def, and keeping them adjacent to the code makes that
 *     checkable.
 *
 * The dllmaps matter because FNA ships FNA.dll.config with per-OS targets
 * (SDL2 -> libSDL2-2.0.so.0 on linux, SDL2.dll on windows, and so on). Mono
 * decides which to apply from its own OS identity, and on an unrecognised
 * platform it may apply none, or the wrong one. Mapping every spelling back to
 * the canonical short name makes the outcome independent of that decision.
 * vita_dl.c's normalise_module() would cope either way; this makes it
 * deterministic instead of merely tolerant.
 */
static const char *g_machine_config =
	"<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
	"<configuration>\n"
	"  <dllmap dll=\"libSDL2-2.0.so.0\" target=\"SDL2\" />\n"
	"  <dllmap dll=\"SDL2.dll\" target=\"SDL2\" />\n"
	"  <dllmap dll=\"libSDL2-2.0.0.dylib\" target=\"SDL2\" />\n"
	"  <dllmap dll=\"libFNA3D.so.0\" target=\"FNA3D\" />\n"
	"  <dllmap dll=\"FNA3D.dll\" target=\"FNA3D\" />\n"
	"  <dllmap dll=\"libFNA3D.0.dylib\" target=\"FNA3D\" />\n"
	"  <dllmap dll=\"libFAudio.so.0\" target=\"FAudio\" />\n"
	"  <dllmap dll=\"FAudio.dll\" target=\"FAudio\" />\n"
	"  <dllmap dll=\"libFAudio.0.dylib\" target=\"FAudio\" />\n"
	"  <dllmap dll=\"libtheorafile.so.0\" target=\"libtheorafile\" />\n"
	"  <dllmap dll=\"libfmod.so.10\" target=\"fmod\" />\n"
	"  <dllmap dll=\"libfmod.dylib\" target=\"fmod\" />\n"
	"  <dllmap dll=\"fmod.dll\" target=\"fmod\" />\n"
	"  <dllmap dll=\"libfmodstudio.so.10\" target=\"fmodstudio\" />\n"
	"  <dllmap dll=\"libfmodstudio.dylib\" target=\"fmodstudio\" />\n"
	"  <dllmap dll=\"fmodstudio.dll\" target=\"fmodstudio\" />\n"
	"</configuration>\n";

/* ---------------------------------------------------------------------- */

void
monovita_set_interp_mode (int mode)
{
	if (g_running) {
		monovita_logf ("monovita: monovita_set_interp_mode(%d) ignored: the "
		                 "runtime is already started and Mono commits to an "
		                 "engine during mono_jit_init_version()\n", mode);
		return;
	}
	if (mode != MONOVITA_INTERP_OFF && mode != MONOVITA_INTERP_ALL) {
		monovita_logf ("monovita: monovita_set_interp_mode(%d): unknown mode, "
		                 "keeping %d\n", mode, g_interp_mode);
		return;
	}
	g_interp_mode = mode;
}

void
monovita_status_line (char *buf, unsigned int len)
{
	if (!buf || len == 0)
		return;

	size_t heap = 0, wasted = 0, code_res = 0, code_used = 0;
	int blocks = 0, slabs = 0;
	vita_mmap_stats (&heap, &wasted, &blocks);
	vita_codeman_stats (&code_res, &code_used, &slabs);

	/* Refused partial unmaps are memory the runtime believes it gave back and
	 * this layer is still holding, so they belong here rather than only in the
	 * log -- but only when there are any, since the usual answer is zero and a
	 * constant "held=0" is noise. */
	size_t refused = vita_mmap_refused_splits ();
	char held[48];
	held[0] = '\0';
	if (refused != 0)
		snprintf (held, sizeof (held), " unmaps-refused=%u", (unsigned) refused);

	snprintf (buf, len,
	          "monovita: engine=%s heap=%uK(+%uK slack,%d blk) "
	          "jit=%uK/%uK(%d slab) pinvoke-missing=%u%s "
	          "gc-reserved=%uK collections=%d/%d",
	          g_interp_mode == MONOVITA_INTERP_ALL ? "interp"
	              : (g_jit_available == 1 ? "jit" : "jit?"),
	          (unsigned) (heap >> 10), (unsigned) (wasted >> 10), blocks,
	          (unsigned) (code_used >> 10), (unsigned) (code_res >> 10), slabs,
	          vita_dl_missing_count (), held,
	          /* These access counters without entering the GC lock. */
	          (unsigned) (mono_gc_get_heap_size() >> 10),
	          mono_gc_collection_count(0), mono_gc_collection_count(1));
}

/* Join two path components with '/' into `out`. Vita paths look like
 * "ux0:data/celeste/Celeste.exe" — the device prefix ends in ':' and is
 * followed directly by the path, so there is nothing special to do beyond
 * avoiding a doubled separator. */
static void
path_join (char *out, size_t outsz, const char *a, const char *b)
{
	size_t n = strlen (a);
	int need_sep = (n > 0 && a[n - 1] != '/' && a[n - 1] != ':');
	snprintf (out, outsz, "%s%s%s", a, need_sep ? "/" : "", b);
}

static void
report_missing_pinvokes (void)
{
	unsigned int n = vita_dl_missing_count ();
	if (n == 0)
		return;

	/* This is the single most useful startup diagnostic on a console with no
	 * debugger: it says, before the game tries to draw anything, exactly which
	 * native libraries are not in this build. Print a bounded sample — 1370
	 * lines would flood the log and push the real error off the end. */
	monovita_logf ("monovita: %u P/Invoke entries are declared in a .def but not linked "
	         "into this build.\n"
	         "  Any managed call to one raises EntryPointNotFoundException.\n"
	         "  First few, by module:\n", n);

	const char *last_mod = NULL;
	unsigned int shown = 0, per_mod = 0;
	for (unsigned int i = 0; i < n && shown < 24; i++) {
		const char *mod = NULL, *sym = NULL;
		if (vita_dl_missing_at (i, &mod, &sym) != 0)
			break;
		if (!last_mod || strcmp (mod, last_mod) != 0) {
			last_mod = mod;
			per_mod = 0;
			monovita_logf ("    %s:", mod);
		}
		if (per_mod++ < 3) {
			monovita_logf ("      %s", sym);
			shown++;
		}
	}
}

static monovita_log_fn g_log_fn = NULL;

void
monovita_set_log (monovita_log_fn fn)
{
	g_log_fn = fn;
}

/* Does a path exist? sceIo rather than stat: this runs before the runtime is up,
 * and stat on this platform reports dev=0/ino=0 for everything anyway. */
static int
mv_file_exists (const char *path)
{
	SceUID fd = sceIoOpen (path, SCE_O_RDONLY, 0777);
	if (fd < 0)
		return 0;
	sceIoClose (fd);
	return 1;
}

/* Read a small one-line marker file's contents, trimmed. Returns 0 on any
 * failure, which callers treat as "the marker is not set". */
static int
mv_read_line_file (const char *path, char *out, size_t outSize)
{
	SceUID fd;
	int n;
	size_t i;

	if (out == NULL || outSize == 0)
		return 0;
	out[0] = '\0';
	fd = sceIoOpen (path, SCE_O_RDONLY, 0777);
	if (fd < 0)
		return 0;
	n = sceIoRead (fd, out, (SceSize) (outSize - 1));
	sceIoClose (fd);
	if (n <= 0)
		return 0;
	out[n] = '\0';
	/* Trim trailing whitespace and any comment, so the file can be edited by
	 * hand and still work with a trailing newline. */
	for (i = 0; i < (size_t) n; i++) {
		if (out[i] == '#' || out[i] == '\r' || out[i] == '\n') {
			out[i] = '\0';
			break;
		}
	}
	i = strlen (out);
	while (i > 0 && (out[i - 1] == ' ' || out[i - 1] == '\t'))
		out[--i] = '\0';
	return out[0] != '\0';
}

/* Every optimisation name mono_jit_parse_options accepts, from
 * ext/mono/mono/mini/optflags-def.h.
 *
 * THIS LIST EXISTS BECAUSE THE ALTERNATIVE IS A BRICKED LAUNCH. parse_optimizations
 * calls exit(1) on a name it does not recognise -- no message the port would catch,
 * no fault, just a silent clean exit, which is exactly the failure the interpreter
 * marker already produced once (see the engine-selection block). A marker file is
 * hand-edited over FTP, so a typo is a question of when, not if, and it must
 * degrade to "ignored" rather than "the app no longer starts". */
static const char *g_mv_optflag_names[] = {
	"peephole", "branch", "inline", "cfold", "consprop", "copyprop", "deadce",
	"linears", "cmov", "shared", "sched", "intrins", "tailc", "loop", "fcmov",
	"leaf", "aot", "precomp", "abcrem", "ssapre", "exception", "ssa", "float32",
	"sse2", "gsharedvt", "gshared", "simd", "unsafe", "alias-analysis", "all"
};

static int
mv_optflags_valid (const char *spec)
{
	char tok[64];
	const char *p = spec;

	while (*p != '\0') {
		size_t n = 0;
		const char *name;
		size_t i;
		int found = 0;

		while (*p == ',' || *p == ' ')
			p++;
		if (*p == '\0')
			break;
		while (*p != '\0' && *p != ',' && *p != ' ' && n < sizeof (tok) - 1)
			tok[n++] = *p++;
		tok[n] = '\0';
		name = (tok[0] == '-') ? tok + 1 : tok;
		for (i = 0; i < sizeof (g_mv_optflag_names) / sizeof (g_mv_optflag_names[0]); i++) {
			if (strcmp (name, g_mv_optflag_names[i]) == 0) {
				found = 1;
				break;
			}
		}
		if (!found) {
			monovita_logf ("jit-opt.txt: unknown optimisation name '%s'; ignoring the "
			        "whole file rather than letting Mono exit(1)", name);
			return 0;
		}
	}
	return 1;
}

static void
mv_mono_log (const char *domain, const char *level, const char *message,
             mono_bool fatal, void *user_data);
static void
mv_glib_log (const char *log_domain, int log_level,
             const char *message, void *user_data);
static void
mv_glib_print (const char *message);

void
monovita_logf (const char *fmt, ...)
{
	char line[512];
	va_list args;

	va_start (args, fmt);
	vsnprintf (line, sizeof (line), fmt, args);
	va_end (args);

	if (g_log_fn)
		g_log_fn (line);
	else
		monovita_logf ("monovita: %s", line);
}

#define mv_log monovita_logf

static void
mv_glib_log (const char *log_domain, int log_level,
             const char *message, void *user_data)
{
	(void) user_data;
	monovita_logf ("glib[%s/0x%x]: %s",
	               log_domain ? log_domain : "-", (unsigned int) log_level,
	               message ? message : "");
}

static void
mv_glib_print (const char *message)
{
	monovita_logf ("glib: %s", message ? message : "");
}

static void
mv_mono_log (const char *domain, const char *level, const char *message,
             mono_bool fatal, void *user_data)
{
	(void) user_data;
	mv_log ("mono[%s/%s]%s %s",
	        domain ? domain : "-", level ? level : "-",
	        fatal ? " FATAL" : "", message ? message : "");
}

static char g_runtime_root[256];
static char g_game_root[256];

/* Where an assembly can be, in the order it should be looked for.
 *
 * The stub directory comes first on purpose: Steamworks.NET must resolve to our
 * stub, and if the player's install ever has a real one beside Celeste.exe, ours
 * still has to win -- the real one needs a running Steam client and would throw
 * DllNotFoundException on a console. */
static MonoAssembly *
mv_preload_assembly (MonoAssemblyName *aname, char **assemblies_path,
                     void *user_data)
{
	const char *name;
	char path[512];
	unsigned int i, j;
	static const char *subdirs[] = { "managed", "mono/4.5" };
	static const char *exts[] = { ".dll", ".exe" };

	(void) assemblies_path; (void) user_data;

	name = mono_assembly_name_get_name (aname);
	if (name == NULL)
		return NULL;

	for (i = 0; i < sizeof (subdirs) / sizeof (subdirs[0]); i += 1) {
		for (j = 0; j < sizeof (exts) / sizeof (exts[0]); j += 1) {
			MonoImageOpenStatus status = MONO_IMAGE_OK;
			MonoAssembly *asm_;
			snprintf (path, sizeof (path), "%s/%s/%s%s",
			          g_runtime_root, subdirs[i], name, exts[j]);
			asm_ = mono_assembly_open (path, &status);
			if (asm_ != NULL) {
				mv_log ("preload: %s -> %s", name, path);
				return asm_;
			}
		}
	}

	/* Then the player's own install, for the game's assemblies. */
	for (j = 0; j < sizeof (exts) / sizeof (exts[0]); j += 1) {
		MonoImageOpenStatus status = MONO_IMAGE_OK;
		MonoAssembly *asm_;
		snprintf (path, sizeof (path), "%s/%s%s", g_game_root, name, exts[j]);
		asm_ = mono_assembly_open (path, &status);
		if (asm_ != NULL) {
			mv_log ("preload: %s -> %s", name, path);
			return asm_;
		}
	}

	/* Not ours: let Mono's own resolution try. */
	return NULL;
}

/* Report an unhandled managed exception through the log.
 *
 * Without this a managed failure is completely silent on a console. Mono's
 * default behaviour is to print the exception to stderr and exit, and on this
 * platform nothing written to stderr survives: native printf does not go through
 * newlib's _write, write(2) does not either, and Mono's System.Console uses
 * MonoIO rather than the System.Native function the port can intercept. All three
 * were tried. The embedding hook is the one route that does not depend on any of
 * that.
 *
 * mono_object_to_string calls the exception's own ToString, which includes the
 * message, the inner exceptions and the managed stack trace -- exactly what is
 * needed and impossible to reconstruct from a coredump. It can itself throw, so
 * its exception output is checked rather than assumed. */
static void
mv_unhandled_exception (MonoObject *exc, void *user_data)
{
	MonoObject *nested = NULL;
	MonoString *str;

	(void) user_data;

	if (exc == NULL) {
		mv_log ("unhandled managed exception (no object)");
		return;
	}

	str = mono_object_to_string (exc, &nested);
	if (nested != NULL || str == NULL) {
		/* ToString failed. The class name is still better than nothing. */
		MonoClass *klass = mono_object_get_class (exc);
		mv_log ("unhandled managed exception: %s (ToString failed)",
		        klass ? mono_class_get_name (klass) : "?");
		return;
	}

	{
		char *utf8 = mono_string_to_utf8 (str);
		const char *p = utf8 ? utf8 : "(null)";
		char line[512];
		size_t i = 0;

		/* One log line per source line: the sink writes a line at a time, and a
		 * stack trace arrives as one long string with embedded newlines. */
		while (*p) {
			i = 0;
			while (*p && *p != '\n' && i < sizeof (line) - 1) {
				if (*p != '\r')
					line[i++] = *p;
				p++;
			}
			line[i] = '\0';
			if (i > 0)
				mv_log ("exception: %s", line);
			if (*p == '\n')
				p++;
		}
		if (utf8)
			mono_free (utf8);
	}
}

/* ---------------------------------------------- content hook (CVTX) ------- */

/* Replace Monocle.VirtualTexture::Reload so atlases can stay block-compressed.
 *
 * Monocle's own Reload decodes Celeste's .data format into a static 64 MiB buffer
 * and builds a SurfaceFormat.Color texture per atlas: 1010 MiB across the 1065
 * atlases, against roughly 340 MiB of usable RAM. It cannot run on the hardware.
 * The packaged .cvtx form is 207 MiB because it is block-compressed, and this is
 * what lets the game read it. See docs/packaging.md.
 *
 * The detour is a branch planted over the method's prologue, and it deliberately
 * NEVER RETURNS to the original. That is what keeps it simple: relocating an
 * overwritten ARM prologue is the fragile part of detouring, and it is only
 * needed if the original still has to run. The managed replacement reproduces all
 * of Reload's branches itself (.cvtx, .data, .png, solid colour), so the original
 * is dead code afterwards and its first instructions can be clobbered freely.
 */
/* The managed replacement's own JIT-compiled entry point.
 *
 * Called directly rather than through mono_runtime_invoke. That matters: the
 * detour fires from inside JIT-compiled managed code, and runtime_invoke expects
 * to be entered from unmanaged state -- under cooperative suspend, calling it
 * here corrupts the thread's GC state and the process dies in unrelated code
 * (observed: a wild branch, then std::terminate).
 *
 * Calling the compiled method directly is just a managed-to-managed call, which
 * is what this actually is. The replacement is `static void Reload(object)`, so
 * the compiled signature is void(MonoObject*) with no `this` and no extra
 * arguments -- the same shape the detoured method was entered with. */
typedef void (*cvtx_reload_fn) (void *asset);
static cvtx_reload_fn g_cvtx_reload = NULL;

static void
cvtx_reload_stub (void *this_obj)
{
	/* First entry is logged so that "the detour never fired" and "the managed
	 * replacement crashed" are distinguishable; they look identical from
	 * outside. */
	static int announced = 0;
	if (!announced) {
		announced = 1;
		mv_log ("content hook: detour entered (asset=%p)", this_obj);
	}
	if (g_cvtx_reload != NULL)
		g_cvtx_reload (this_obj);
	if (announced == 1) {
		announced = 2;
		mv_log ("content hook: managed replacement returned");
	}
}

#define DATA_MARKER_FAST_RLE "ux0:data/Celeste/fast-rle.txt"
/* Ask SGen to report every collection and its pause time.
 *
 * WHY THIS IS WORTH A MARKER. During LEVELS LOAD the main thread presents no frames at
 * all -- not slow frames, zero -- for the whole phase, which means it is blocked rather
 * than starved. Stop-the-world collections are the leading explanation (map parsing
 * allocates heavily and the heap is over 100 MiB), but the watchdog's code-write bracket
 * counters rule out the other obvious candidate and nothing yet confirms this one.
 * MONO_LOG_MASK=gc makes SGen say so directly. Far lower volume than assembly tracing,
 * but still one memory-card write per collection, so it stays opt-in. */
#define DATA_MARKER_GC_LOG "ux0:data/Celeste/gc-log.txt"
/* Sample managed code and report the hottest methods. The port can replace
 * individual managed methods (see install_content_hook), so this answers the only
 * question that makes that useful: which ones. See src/monovita/vita_prof.c. */
#define DATA_MARKER_PROFILE "ux0:data/Celeste/profile.txt"

/* Turn a void managed method into an immediate return.
 *
 * WHY THIS IS THE ONE KIND OF GAME PATCH THE POLICY ALLOWS FREELY. The port may not
 * reference Celeste.exe or FNA.dll, so a *replacement* method cannot name a game
 * type in its signature -- which is why FastRle.Decode (byte[] -> string, BCL types
 * only) was possible and why replacing, say, BloomRenderer.Apply (VirtualRenderTarget,
 * Scene) is not. A no-op has no such problem: it never touches its arguments, so
 * there is nothing to type. `bx lr` in the prologue of a void method is ABI-safe for
 * any argument list -- the caller set up and cleans up, and there is no return value
 * to produce.
 *
 * That makes "cut this effect" a two-instruction patch, which is exactly the
 * trade the port was told was on the table: cutting effects is acceptable if it
 * buys real frame rate.
 *
 * Returns 1 if the method was found, compiled and patched. */
/* ------------------------------------------------- reversible effect patches */

/* A patch that can be undone, so an effect can be switched back on at runtime.
 *
 * WHY THE ONE-WAY PATCH IS NOT ENOUGH. mv_noop_void_method writes `bx lr` over a
 * method prologue and forgets what was there, which is fine for a marker file read
 * once at startup and useless for a settings menu: the player has to be able to
 * turn lighting back on without relaunching. So the original bytes are kept, and
 * applying or restoring is just a memcpy under the code-write lock.
 *
 * MUST BE COMPILED BEFORE PATCHING, and that is why every entry is registered up
 * front rather than on demand: the address of an uncompiled method is a trampoline
 * that Mono will later replace, taking the patch with it.
 *
 * PATCH SIZE IS 8 BYTES for every shape used here (ARM `bx lr` is 4, `mov r0,#0;
 * bx lr` is 8, Thumb equivalents are 2 and 4) so one fixed-size buffer covers all
 * of them and the saved length is recorded per entry. */
#define MV_MAX_EFFECT_PATCHES 12

typedef struct {
	const char    *name;                /* "bloom", "lighting", ... */
	unsigned char *addr;                 /* thumb bit already cleared */
	unsigned char  orig[8];              /* what was there before */
	unsigned char  patched[8];           /* what the cut writes */
	unsigned int   len;
	int            isThumb;
	int            applied;
	int            valid;
} MvEffectPatch;

static MvEffectPatch g_effect_patches[MV_MAX_EFFECT_PATCHES];
static int g_effect_patch_count;

/* Resolve, compile and remember a method, without patching it yet. */
static int
mv_effect_register (const char *name, MonoImage *image, const char *ns,
                    const char *cls, const char *method, int argc,
                    int returnFalse)
{
	MonoClass *klass;
	MonoMethod *m;
	unsigned char *code;
	MvEffectPatch *e;

	if (g_effect_patch_count >= MV_MAX_EFFECT_PATCHES) {
		mv_log ("effects: no room to register %s.%s", cls, method);
		return 0;
	}
	klass = mono_class_from_name (image, ns, cls);
	m = klass ? mono_class_get_method_from_name (klass, method, argc) : NULL;
	if (m == NULL) {
		mv_log ("effects: %s.%s.%s/%d not found; '%s' will do nothing",
		        ns, cls, method, argc, name);
		return 0;
	}
	{
		extern void vita_jit_no_inline(MonoMethod *method);
		vita_jit_no_inline(m);
	}
	code = (unsigned char *) mono_compile_method (m);
	if (code == NULL) {
		mv_log ("effects: could not compile %s.%s for '%s'", cls, method, name);
		return 0;
	}
	if (vita_codeman_is_aot_image (code)) {
		mv_log ("%s: target is precompiled AOT code; not patched (rebuild the AOT images)", "effects");
		return 0;
	}

	e = &g_effect_patches[g_effect_patch_count];
	memset (e, 0, sizeof (*e));
	e->name    = name;
	e->isThumb = ((uintptr_t) code & 1) != 0;
	e->addr    = (unsigned char *) ((uintptr_t) code & ~(uintptr_t) 1);

	if (returnFalse) {
		if (e->isThumb) {
			/* movs r0, #0 ; bx lr */
			e->patched[0] = 0x00; e->patched[1] = 0x20;
			e->patched[2] = 0x70; e->patched[3] = 0x47;
			e->len = 4;
		} else {
			/* mov r0, #0 ; bx lr */
			e->patched[0] = 0x00; e->patched[1] = 0x00;
			e->patched[2] = 0xA0; e->patched[3] = 0xE3;
			e->patched[4] = 0x1E; e->patched[5] = 0xFF;
			e->patched[6] = 0x2F; e->patched[7] = 0xE1;
			e->len = 8;
		}
	} else {
		if (e->isThumb) {
			e->patched[0] = 0x70; e->patched[1] = 0x47;   /* bx lr */
			e->len = 2;
		} else {
			e->patched[0] = 0x1E; e->patched[1] = 0xFF;
			e->patched[2] = 0x2F; e->patched[3] = 0xE1;   /* bx lr */
			e->len = 4;
		}
	}
	memcpy (e->orig, e->addr, e->len);
	e->applied = 0;
	e->valid   = 1;
	g_effect_patch_count += 1;
	mv_log ("effects: '%s' registered (%s.%s at %p, %s, %u bytes)",
	        name, cls, method, (void *) code,
	        e->isThumb ? "thumb" : "arm", e->len);
	return 1;
}

/* Turn a registered effect off (cut) or on (restored). Idempotent. */
int
mv_effect_set (const char *name, int cut)
{
	int i, hits = 0;

	for (i = 0; i < g_effect_patch_count; i += 1) {
		MvEffectPatch *e = &g_effect_patches[i];

		if (!e->valid || e->name == NULL || strcmp (e->name, name) != 0)
			continue;
		hits += 1;
		if (e->applied == (cut ? 1 : 0))
			continue;                    /* already in the wanted state */

		vita_codeman_begin_write ();
		memcpy (e->addr, cut ? e->patched : e->orig, e->len);
		vita_codeman_flush_icache (e->addr, e->len);
		vita_codeman_end_write ();
		e->applied = cut ? 1 : 0;
	}
	if (hits == 0) {
		mv_log ("effects: '%s' is not registered", name);
		return 0;
	}
	return hits;
}

int
mv_effect_get (const char *name)
{
	int i;

	for (i = 0; i < g_effect_patch_count; i += 1) {
		MvEffectPatch *e = &g_effect_patches[i];

		if (e->valid && e->name != NULL && strcmp (e->name, name) == 0)
			return e->applied;
	}
	return 0;
}

static int
mv_noop_void_method (MonoImage *image, const char *ns, const char *cls,
                     const char *method, int argc)
{
	MonoClass *klass;
	MonoMethod *m;
	unsigned char *code;
	unsigned char *patch;
	int isThumb;

	klass = mono_class_from_name (image, ns, cls);
	m = klass ? mono_class_get_method_from_name (klass, method, argc) : NULL;
	if (m == NULL) {
		mv_log ("cut-effects: %s.%s.%s/%d not found; left alone",
		        ns, cls, method, argc);
		return 0;
	}
	{
		extern void vita_jit_no_inline(MonoMethod *method);
		vita_jit_no_inline(m);
	}
	/* Must be JITted first: the address of an uncompiled method is a trampoline
	 * that would later be replaced, taking the patch with it. */
	code = (unsigned char *) mono_compile_method (m);
	if (code == NULL) {
		mv_log ("cut-effects: could not compile %s.%s", cls, method);
		return 0;
	}
	if (vita_codeman_is_aot_image (code)) {
		mv_log ("%s: target is precompiled AOT code; not patched (rebuild the AOT images)", "cut-effects");
		return 0;
	}
	isThumb = ((uintptr_t) code & 1) != 0;
	patch = (unsigned char *) ((uintptr_t) code & ~(uintptr_t) 1);

	vita_codeman_begin_write ();
	if (isThumb) {
		/* bx lr */
		patch[0] = 0x70; patch[1] = 0x47;
		vita_codeman_flush_icache (patch, 2);
	} else {
		/* bx lr */
		patch[0] = 0x1E; patch[1] = 0xFF; patch[2] = 0x2F; patch[3] = 0xE1;
		vita_codeman_flush_icache (patch, 4);
	}
	vita_codeman_end_write ();
	mv_log ("cut-effects: %s.%s is now a no-op (%p, %s)",
	        cls, method, (void *) code, isThumb ? "thumb" : "arm");
	return 1;
}

/* Patch a bool-returning method to return false.
 *
 * WHY A SECOND SHAPE OF PATCH IS WORTH HAVING. A void no-op can only delete work.
 * Some of the frame's most expensive work is not an effect that can be deleted --
 * it is a *route* the game chooses, where the cheaper route is already
 * implemented and merely not selected on this hardware. Flipping the predicate
 * takes the cheap route instead of removing the feature, so nothing is lost.
 *
 * HiresRenderer.DrawToBuffer is the case that motivated it. When true, the HUD is
 * rendered into Celeste.HudTarget (1922x1082, the frame's single largest pass at
 * 510 Kpix even after hires-half) and then composited. When false -- the path the
 * game itself takes at >=1920 wide -- BeforeRender does nothing and Render calls
 * RenderContent straight into the bound target, with BeginRender already
 * substituting Engine.ScreenMatrix for Matrix.Identity to make the coordinates
 * land. Same HUD, one fewer render pass, and passes here cost about 2 ms each.
 *
 * ABI-SAFE for the same reason the no-op is: the callee owns r0 for the return
 * value and touches nothing else, and a bool is returned in r0 for any argument
 * list. Only valid for methods whose return type is bool-like (bool, or any
 * 32-bit value where zero is the wanted answer).
 *
 * Returns 1 if the method was found, compiled and patched. */
static int
mv_return_false_method (MonoImage *image, const char *ns, const char *cls,
                        const char *method, int argc)
{
	MonoClass *klass;
	MonoMethod *m;
	unsigned char *code;
	unsigned char *patch;
	int isThumb;

	klass = mono_class_from_name (image, ns, cls);
	m = klass ? mono_class_get_method_from_name (klass, method, argc) : NULL;
	if (m == NULL) {
		mv_log ("cut-effects: %s.%s.%s/%d not found; left alone",
		        ns, cls, method, argc);
		return 0;
	}
	/* The HUD route must stay a call even when callers compile after this
	 * patch. Otherwise an inlined getter can silently retain the buffer path. */
	{
		extern void vita_jit_no_inline(MonoMethod *method);
		vita_jit_no_inline(m);
	}
	code = (unsigned char *) mono_compile_method (m);
	if (code == NULL) {
		mv_log ("cut-effects: could not compile %s.%s", cls, method);
		return 0;
	}
	isThumb = ((uintptr_t) code & 1) != 0;
	patch = (unsigned char *) ((uintptr_t) code & ~(uintptr_t) 1);

	vita_codeman_begin_write ();
	if (isThumb) {
		/* movs r0, #0 ; bx lr */
		patch[0] = 0x00; patch[1] = 0x20;
		patch[2] = 0x70; patch[3] = 0x47;
		vita_codeman_flush_icache (patch, 4);
	} else {
		/* mov r0, #0 ; bx lr */
		patch[0] = 0x00; patch[1] = 0x00; patch[2] = 0xA0; patch[3] = 0xE3;
		patch[4] = 0x1E; patch[5] = 0xFF; patch[6] = 0x2F; patch[7] = 0xE1;
		vita_codeman_flush_icache (patch, 8);
	}
	vita_codeman_end_write ();
	mv_log ("cut-effects: %s.%s now returns false (%p, %s)",
	        cls, method, (void *) code, isThumb ? "thumb" : "arm");
	return 1;
}

/* Which effect passes to cut, from cut-effects.txt.
 *
 * Contents are a comma-separated list: bloom, lighting, displacement. An empty or
 * absent file cuts nothing. Each name maps to a void method whose whole body is one
 * render pass, so no-oping it removes that pass and nothing else. */
static void
mv_cut_effects (MonoImage *gameImage)
{
	char spec[128];
	int cut = 0;

	/* Register every effect first, whether or not it is being cut now.
	 *
	 * Registration compiles the method and saves its original prologue, which is
	 * what makes the cut reversible later -- the settings menu has to be able to
	 * turn lighting back on without a relaunch. It has to happen for ALL of them
	 * up front: after a method has been patched there is no way to recover the
	 * bytes that were there, and compiling on demand later would resolve a
	 * trampoline rather than the real body.
	 *
	 * The names here are the same strings the marker file and the menu use. */
	mv_effect_register ("bloom",        gameImage, "Celeste", "BloomRenderer",
	                    "Apply", 2, 0);
	mv_effect_register ("lighting",     gameImage, "Celeste", "LightingRenderer",
	                    "BeforeRender", 1, 0);
	mv_effect_register ("displacement", gameImage, "Celeste", "DisplacementRenderer",
	                    "BeforeRender", 1, 0);
	/* Cut only water's distortion mask; the shared buffer must still be cleared. */
	mv_effect_register ("detail",       gameImage, "Celeste", "Water",
	                    "RenderDisplacement", 0, 0);
	mv_effect_register ("backdrops",    gameImage, "Celeste", "BackdropRenderer",
	                    "Render", 1, 0);
	mv_effect_register ("dustedges",    gameImage, "Celeste", "DustEdges",
	                    "BeforeRender", 0, 0);
	mv_effect_register ("mirrors",      gameImage, "Celeste", "MirrorSurfaces",
	                    "BeforeRender", 0, 0);
	mv_effect_register ("hudbuffer",    gameImage, "Celeste", "HiresRenderer",
	                    "get_DrawToBuffer", 0, 1);
	mv_effect_register ("gameplay",     gameImage, "Celeste", "GameplayRenderer",
	                    "Render", 1, 0);

	if (!mv_read_line_file ("ux0:data/Celeste/cut-effects.txt", spec, sizeof (spec)))
		return;

	/* ---- bisection probes for the managed draw budget -------------------
	 *
	 * WHY THESE EXIST AND WHY SOME OF THEM RUIN THE PICTURE. Managed draw
	 * submission is 13.9 ms of the 20.7 ms CPU floor, and reaching a displayed
	 * 60 fps needs about 4 ms of it back. The obvious tool -- the sampling
	 * profiler -- cannot see healthy managed code: it hooks Mono's cooperative
	 * safepoint, so it reports "no samples" unless a thread is spinning in a
	 * poll loop. See docs/frame-cost.md.
	 *
	 * So the budget gets attributed by subtraction instead: no-op one renderer,
	 * read draw_us from the harness, repeat. "gameplay" in particular removes
	 * the entire level image and is a MEASUREMENT, never a configuration -- the
	 * same status as probe-viewport.txt. It is here because "how much of managed
	 * draw is the level itself" is the first question, and nothing else answers
	 * it. */
	if (strstr (spec, "gameplay") != NULL) {
		/* MEASUREMENT ONLY: the level stops being drawn at all. Entities and
		 * tiles are submitted from here, one SpriteBatch.Draw per sprite, which
		 * is the suspected bulk of managed draw. */
		cut += mv_noop_void_method (gameImage, "Celeste", "GameplayRenderer",
		                            "Render", 1);
	}
	if (strstr (spec, "dustedges") != NULL) {
		/* VISIBLE: dust surfaces lose their animated edges. */
		cut += mv_noop_void_method (gameImage, "Celeste", "DustEdges",
		                            "BeforeRender", 0);
	}
	if (strstr (spec, "mirrors") != NULL) {
		/* VISIBLE: mirror surfaces stop reflecting. Two 384x244 passes. */
		cut += mv_noop_void_method (gameImage, "Celeste", "MirrorSurfaces",
		                            "BeforeRender", 0);
	}
	if (strstr (spec, "hudbuffer") != NULL) {
		/* Route the HUD straight to the backbuffer instead of through
		 * Celeste.HudTarget. This removes the frame's largest single pass
		 * (510 Kpix measured) and is the one cut here that should cost no
		 * fidelity at all -- see mv_return_false_method for why the game
		 * already supports the route.
		 *
		 * NOT VISIBLE, unlike every other entry: the HUD still draws. If it
		 * turns out misplaced or missing, that is a bug in this reasoning
		 * rather than the intended trade, so it is worth looking at rather
		 * than accepting. */
		/* THIS CUT CAN SILENTLY FAIL, AND THE LOG LINE WILL NOT SAY SO.
		 * DrawToBuffer is a small static property getter, which is exactly what
		 * Mono's JIT inlines. Patching the compiled getter does nothing for a
		 * caller that inlined its IL, so "now returns false" proves the body was
		 * patched and not that anything calls it.
		 *
		 * VERIFY BY SCENE COUNT, not by the log line: if the HUD pass is really
		 * gone the frame loses one render pass, and the profile report prints
		 * scenes per frame. No drop means inlining won. */
		cut += mv_return_false_method (gameImage, "Celeste", "HiresRenderer",
		                              "get_DrawToBuffer", 0);
	}
	if (strstr (spec, "bloom") != NULL) {
		/* BloomRenderer.Apply is a 9-tap gaussian blur (two passes) plus a
		 * Strength-times additive redraw, all at 320x180. */
		cut += mv_noop_void_method (gameImage, "Celeste", "BloomRenderer",
		                            "Apply", 2);
	}
	if (strstr (spec, "displacement") != NULL) {
		/* BeforeRender, not Render: DisplacementRenderer has no Render(Scene) --
		 * the pass that fills the displacement target is BeforeRender, and the
		 * nested Burst.Render() is a different method on a different class. Naming
		 * the wrong one degraded to "left alone", which is the right failure but
		 * still a silent no-op. */
		cut += mv_noop_void_method (gameImage, "Celeste", "DisplacementRenderer",
		                            "BeforeRender", 1);
	}
	if (strstr (spec, "backdrops") != NULL) {
		/* BackdropRenderer.Render draws the parallax layers -- in Celeste that is many
		 * full-screen sprite draws per frame, and sprite submission is managed CPU work
		 * (Draw measured at ~20 ms per gameplay frame against 12 ms of Update, with the
		 * GXM driver accounting for only 270 us of it). Cutting it is the cheapest test
		 * of whether Draw cost scales with sprite count here.
		 *
		 * VISIBLE: the sky, clouds and parallax scenery disappear, leaving the
		 * background colour. That is a real fidelity loss and the reason it is
		 * opt-in. */
		cut += mv_noop_void_method (gameImage, "Celeste", "BackdropRenderer",
		                            "Render", 1);
	}
	if (strstr (spec, "lighting") != NULL) {
		/* NOTE: this one is visible. Celeste uses the lighting pass for the
		 * darkness around the player, so cutting it does not just remove a
		 * subtle effect -- levels that rely on darkness will look wrong. Kept
		 * selectable because "wrong but playable at 30fps" is a legitimate
		 * thing to be able to measure. */
		/* BeforeRender builds the lighting buffer and is the expensive half;
		 * Render only composites it. */
		cut += mv_noop_void_method (gameImage, "Celeste", "LightingRenderer",
		                            "BeforeRender", 1);
	}
	mv_log ("cut-effects.txt = '%s': %d pass(es) cut", spec, cut);
}

static void
install_content_hook (MonoDomain *domain, MonoAssembly *game, const char *runtimeRoot)
{
	char hookPath[512];
	MonoAssembly *hookAsm;
	MonoClass *klass;
	MonoMethod *reload;
	unsigned char *code;
	unsigned int target;

	path_join (hookPath, sizeof (hookPath), runtimeRoot,
	           "managed/CelesteVitaContent.dll");
	hookAsm = mono_domain_assembly_open (domain, hookPath);
	if (hookAsm == NULL) {
		mv_log ("content hook: %s not found; atlases will use Monocle's own "
		        "decoder and will not fit in RAM", hookPath);
		return;
	}

	klass = mono_class_from_name (mono_assembly_get_image (hookAsm),
	                              "CelesteVita", "VirtualTextureLoader");
	{
		MonoMethod *managed = klass
			? mono_class_get_method_from_name (klass, "Reload", 1) : NULL;
		if (managed == NULL) {
			mv_log ("content hook: CelesteVita.VirtualTextureLoader.Reload missing");
			return;
		}
		/* Compile it now, so the first atlas load does not pay for it inside a
		 * detour, and so a failure is reported here rather than as a crash. */
		g_cvtx_reload = (cvtx_reload_fn) mono_compile_method (managed);
		if (g_cvtx_reload == NULL) {
			mv_log ("content hook: could not compile the managed replacement");
			return;
		}
	}

	/* Second detour: the map decoder.
	 *
	 * Celeste.RunLengthEncoding.Decode is the port's worst hot spot. It appends
	 * char-by-char into a StringBuilder with no capacity, so a map's strings cost a
	 * chain of chunk allocations plus a final copy -- which is where the process
	 * used to die (ExpandByABlock, out of memory) and where it still spends minutes
	 * per area with the game at ~10 fps. CelesteVita.FastRle.Decode computes the
	 * output length first and fills one exact-sized buffer.
	 *
	 * Signatures match exactly -- static, one byte[] in, string out -- so the game's
	 * entry point can jump straight at the managed replacement with no native stub
	 * in between, unlike the Reload hook which needs one.
	 *
	 * Non-fatal: a failure here leaves the game's own decoder in place, which is
	 * correct but slow. Loading working slowly beats not loading. */
	/* OPT-IN, and the reason has changed: it is no longer suspicion, it is that the
	 * optimisation barely pays.
	 *
	 * The decoder is verified: src/contenthook/tests/rletest.cs compares it against
	 * the game's own implementation over 4010 cases -- every edge shape (zero-length
	 * runs, odd input length, maximum run, NUL, high bytes) plus 4000 randomised
	 * inputs -- with zero mismatches.
	 *
	 * The DETOUR was the doubt: two hardware runs with it enabled stalled at two
	 * load stages, indistinguishable from the port's known intermittent stall. That
	 * has since been retested with scripts/vita-loadtest.sh, after the
	 * suspend-state crash was fixed: two of three runs completed and one stalled at
	 * two stages again. What clears the detour is the CONTROL, not that absence --
	 * work/stalled-2stage-nowait.log is the same two-stage stall with the decoder
	 * off, by its own log line. The stall is the port's long-standing intermittent
	 * one and is independent of this option.
	 *
	 * What the same measurement showed is that it is worth about one second of
	 * seventy-three (LEVELS LOAD 26.6-27.2s against a 27.0-28.0s baseline). Map
	 * loading is not dominated by RLE decoding, so this stays opt-in on its merits
	 * rather than on any remaining fear of it: a 1.4% win is not worth changing the
	 * default behaviour of the content path for. See docs/mono-port.md.
	 *
	 * Enable with ux0:data/Celeste/fast-rle.txt. */
	if (!mv_file_exists (DATA_MARKER_FAST_RLE)) {
		mv_log ("content hook: fast RLE decoder disabled (create %s to enable). "
		        "Map loading uses the game's own decoder.", DATA_MARKER_FAST_RLE);
	} else {
		MonoClass *fastKlass = mono_class_from_name (
			mono_assembly_get_image (hookAsm), "CelesteVita", "FastRle");
		MonoMethod *fast = fastKlass
			? mono_class_get_method_from_name (fastKlass, "Decode", 1) : NULL;
		MonoClass *rleKlass = mono_class_from_name (
			mono_assembly_get_image (game), "Celeste", "RunLengthEncoding");
		MonoMethod *slow = rleKlass
			? mono_class_get_method_from_name (rleKlass, "Decode", 1) : NULL;

		if (fast == NULL || slow == NULL) {
			mv_log ("content hook: RLE decoder not replaced (%s missing) -- map "
			        "loading will use the game's own decoder and stay slow",
			        fast == NULL ? "CelesteVita.FastRle.Decode"
			                     : "Celeste.RunLengthEncoding.Decode");
		} else {
			extern void vita_jit_no_inline(MonoMethod *method);
			vita_jit_no_inline(slow);
			unsigned char *fastCode = (unsigned char *) mono_compile_method (fast);
			unsigned char *slowCode = (unsigned char *) mono_compile_method (slow);

			if (fastCode == NULL || slowCode == NULL) {
				mv_log ("content hook: could not compile the RLE decoder pair");
			} else if (vita_codeman_is_aot_image (slowCode)) {
				mv_log ("content hook: RLE decoder is precompiled AOT code; not patched");
			} else {
				unsigned int target = (unsigned int) (uintptr_t) fastCode;
				int isThumb = ((uintptr_t) slowCode & 1) != 0;
				unsigned char *patch =
					(unsigned char *) ((uintptr_t) slowCode & ~(uintptr_t) 1);

				/* Same 8-byte absolute-jump shape the Reload hook uses, and the same
				 * requirement to hold the VM domain while writing it. */
				vita_codeman_begin_write ();
				if (isThumb) {
					patch[0] = 0xDF; patch[1] = 0xF8; patch[2] = 0x00; patch[3] = 0xF0;
				} else {
					patch[0] = 0x04; patch[1] = 0xF0; patch[2] = 0x1F; patch[3] = 0xE5;
				}
				patch[4] = (unsigned char) (target & 0xFF);
				patch[5] = (unsigned char) ((target >> 8) & 0xFF);
				patch[6] = (unsigned char) ((target >> 16) & 0xFF);
				patch[7] = (unsigned char) ((target >> 24) & 0xFF);
				vita_codeman_flush_icache (patch, 8);
				vita_codeman_end_write ();
				mv_log ("content hook: RLE decoder replaced (Decode at %p (%s) -> %p)",
				        (void *) slowCode, isThumb ? "thumb" : "arm",
				        (void *) (uintptr_t) target);
			}
		}
	}

	{
		/* The menu reflects into the game assembly, and the settings file is
		 * applied BEFORE cut-effects.txt so a marker still overrides a saved
		 * preference -- the measurement harness drives arms with markers and they
		 * have to mean what they say. */
		extern void vita_settings_set_game_assembly (MonoAssembly *a);
		extern void vita_settings_load (void);

		vita_settings_set_game_assembly (game);
		mv_cut_effects (mono_assembly_get_image (game));
		vita_settings_load ();
	}

	klass = mono_class_from_name (mono_assembly_get_image (game),
	                              "Monocle", "VirtualTexture");
	reload = klass ? mono_class_get_method_from_name (klass, "Reload", 0) : NULL;
	if (reload == NULL) {
		mv_log ("content hook: Monocle.VirtualTexture.Reload not found; the game "
		        "is not the build this port expects");
		return;
	}

	/* Force it to be JITted so there is real code to overwrite; the address of
	 * an uncompiled method is a trampoline that would be replaced later. */
	{
		extern void vita_jit_no_inline(MonoMethod *method);
		vita_jit_no_inline(reload);
	}
	code = (unsigned char *) mono_compile_method (reload);
	if (code == NULL) {
		mv_log ("content hook: could not compile Reload");
		return;
	}
	if (vita_codeman_is_aot_image (code)) {
		mv_log ("%s: target is precompiled AOT code; not patched (rebuild the AOT images)", "content hook");
		return;
	}

	/* Plant a PC-relative load of the target, in the instruction set the JIT
	 * actually emitted for this method.
	 *
	 * Both forms are eight bytes -- one instruction plus the literal -- and the
	 * prologue is never a branch destination, so nothing can land mid-patch. The
	 * target keeps its low bit: on a Thumb function pointer that is the
	 * interworking flag, and LDR-to-PC honours it, so the CPU switches state on
	 * its own.
	 *
	 * Choosing the wrong form is silent and fatal: a Thumb encoding planted into
	 * ARM code is not a branch at all, so the method simply falls through into
	 * nonsense -- the detour never fires and the process dies somewhere
	 * unrelated. Mono's low bit on the code pointer is the discriminator. */
	target = (unsigned int) (uintptr_t) &cvtx_reload_stub;
	{
		int isThumb = ((uintptr_t) code & 1) != 0;
		unsigned char *patch = (unsigned char *) ((uintptr_t) code & ~(uintptr_t) 1);

		/* This patches JIT memory, so it needs the VM domain open on THIS thread
		 * -- a write without it is an unrecoverable fault, not an error code
		 * (src/monovita/vita_codeman.h). The bracket is recursive, so the
		 * flush_icache below taking it again is fine. Easy to overlook because
		 * this is the port's own code rather than Mono's, and it was: with the
		 * domain no longer held open for the process lifetime, this was the first
		 * thing to fault after the ARM32 emitters were bracketed -- twice, at
		 * mono_boot.c:542, in two consecutive coredumps. */
		vita_codeman_begin_write ();

		if (isThumb) {
			/* ldr.w pc, [pc, #0]  (F8DF F000) */
			patch[0] = 0xDF; patch[1] = 0xF8; patch[2] = 0x00; patch[3] = 0xF0;
		} else {
			/* ldr pc, [pc, #-4]  (E51FF004); ARM reads PC as addr+8. */
			patch[0] = 0x04; patch[1] = 0xF0; patch[2] = 0x1F; patch[3] = 0xE5;
		}
		patch[4] = (unsigned char) (target & 0xFF);
		patch[5] = (unsigned char) ((target >> 8) & 0xFF);
		patch[6] = (unsigned char) ((target >> 16) & 0xFF);
		patch[7] = (unsigned char) ((target >> 24) & 0xFF);
		vita_codeman_flush_icache (patch, 8);
		vita_codeman_end_write ();
		mv_log ("content hook installed: Reload at %p (%s) -> %p",
		        (void *) code, isThumb ? "thumb" : "arm",
		        (void *) (uintptr_t) target);
	}
}

int
monovita_run (const char *runtimeRoot, const char *gameRoot,
              int argc, char **argv)
{
	/* Stage markers. Mono's startup can hang or fault without printing
	 * anything, and the only evidence of how far it got is the last line that
	 * reached the log -- which is why these go through the embedder's sink and
	 * are written synchronously, one file write each. */
	#define MV_STAGE(msg) mv_log ("stage: " msg)

	if (!runtimeRoot || !*runtimeRoot || !gameRoot || !*gameRoot) {
		monovita_logf ("monovita: monovita_run: both roots are required");
		return -1;
	}
	if (g_running) {
		monovita_logf ("monovita: monovita_run called twice; Mono cannot be "
		                 "re-initialised in one process\n");
		return -1;
	}

	MV_STAGE("virtual memory");

	/* ---- 1. Virtual memory ------------------------------------------
	 * First, because everything else allocates. vita_mmap_init only creates a
	 * mutex, but doing it explicitly here means a failure is reported at a
	 * point where the message is meaningful, instead of from inside SGen. */
	if (vita_mmap_init () != 0) {
		monovita_logf ("monovita: vita_mmap_init failed");
		return -1;
	}

	MV_STAGE("thread table");

	/* ---- 2. Thread name table and main-thread identity -------------- */
	if (vita_thread_init () != 0) {
		monovita_logf ("monovita: vita_thread_init failed");
		return -1;
	}

	MV_STAGE("executable memory");

	/* ---- 3. Executable memory ---------------------------------------
	 * Must happen before mono_jit_init_version, because the JIT emits
	 * trampolines during initialisation — there is no "later" to defer this
	 * to. If the VM domain is unavailable the JIT genuinely cannot work, so we
	 * downgrade to the interpreter and say so, rather than proceeding to write
	 * code into non-executable pages and crashing on the first call. */
	if (g_interp_mode == MONOVITA_INTERP_OFF) {
		if (vita_codeman_init () == 0) {
			g_jit_available = 1;
		} else {
			g_jit_available = 0;
			g_interp_mode = MONOVITA_INTERP_ALL;
			monovita_logf ("monovita: no VM domain, so no executable memory: "
			         "falling back to the interpreter.\n"
			         "  Expect roughly 5-10x slower managed code. See "
			         "docs/mono-port.md.\n");
		}
	} else {
		/* Interpreter was requested explicitly. Still open the domain if we
		 * can: Mono's interpreter build continues to emit a small amount of
		 * native code for interpreter entry trampolines. */
		g_jit_available = (vita_codeman_init () == 0);
		if (!g_jit_available)
			monovita_logf ("monovita: interpreter mode and no VM domain; "
			                 "interpreter entry trampolines will fail\n");
	}

	if (g_jit_available) {
		extern void vita_aot_load_all (const char *data_root);
		MV_STAGE("aot images");
		vita_aot_load_all (gameRoot);
	}

	MV_STAGE("runtime directories");

	/* ---- 4. Runtime directories -------------------------------------
	 * mono_set_dirs tells Mono where to find the class libraries
	 * (<assembly_dir>/mono/<profile>) and the machine config
	 * (<config_dir>/mono/...). Both must be set before mono_jit_init_version,
	 * which loads mscorlib.
	 *
	 * The BCL is the port's own, not the player's: it ships inside the VPK, so
	 * it is found under runtimeRoot ("app0:"), never under the directory the
	 * player copied their game into. Keeping the two apart is what lets the
	 * port ship no game content at all.
	 *
	 * mono_set_dirs appends "mono/<profile>" to assembly_dir itself, so
	 * assembly_dir is runtimeRoot directly and the BCL sits at
	 * app0:mono/4.5 -- which is exactly how src/launcher/CMakeLists.txt stages
	 * it into the VPK. See docs/mono-port.md; its MONO_CORLIB_VERSION must
	 * match this runtime exactly. */
	char libdir[512], etcdir[512], exepath[512];
	/* Resolve assemblies ourselves.
	 *
	 * mono_set_dirs covers mscorlib, which the runtime loads straight out of
	 * <assembly_dir>/mono/<profile>. Nothing else is covered: System,
	 * System.Core, System.Xml and our Steamworks.NET stub all go through ordinary
	 * resolution, which searches the GAC, MONO_PATH and the requesting
	 * assembly's own directory -- and none of those is where they are. The BCL
	 * and the stub ship inside the VPK; the assembly asking for them sits in the
	 * player's data directory.
	 *
	 * mono_set_assemblies_path (the MONO_PATH equivalent) cannot express this:
	 * it splits its argument on G_SEARCHPATH_SEPARATOR, which is ":" -- the same
	 * character every Vita path uses for its device prefix, so "app0:/mono/4.5"
	 * is torn into "app0" and "/mono/4.5".
	 *
	 * A preload hook avoids the parsing entirely and is a better fit anyway:
	 * there is no GAC on a console, and we know exactly where each of the three
	 * kinds of assembly lives. */
	snprintf (g_runtime_root, sizeof (g_runtime_root), "%s", runtimeRoot);
	snprintf (g_game_root, sizeof (g_game_root), "%s", gameRoot);
	mono_install_assembly_preload_hook (mv_preload_assembly, NULL);
	mv_log ("assembly preload hook installed (runtime=%s, game=%s)",
	        g_runtime_root, g_game_root);

	/* assembly_dir is the GAME's directory, not the runtime's.
	 *
	 * This is what AppDomain.CurrentDomain.BaseDirectory follows, and FNA builds
	 * TitleLocation.Path -- and therefore every content path -- from that. Point
	 * it at app0: and Celeste looks for "app0:/Content/..." inside the VPK, where
	 * the player's content is not and cannot be.
	 *
	 * Pointing it at the game does not lose the BCL: mono_set_dirs' role in
	 * finding mscorlib is now redundant, because the preload hook installed above
	 * resolves the BCL from runtimeRoot explicitly. That hook made this possible;
	 * before it existed, this directory had to serve both purposes and could not
	 * be right for both. */
	/* The RUNTIME's root, and it cannot be anything else.
	 *
	 * Pointing this at the game is tempting, because
	 * AppDomain.CurrentDomain.BaseDirectory follows it and FNA turns that into
	 * TitleLocation.Path and hence every content path. But Mono loads mscorlib
	 * through mono_assembly_load_corlib, which goes straight to
	 * <assembly_dir>/mono/<profile>/mscorlib.dll and does NOT consult the preload
	 * hook -- so the runtime then fails to start at all with "The assembly
	 * mscorlib.dll was not found". Tried; that is what happens.
	 *
	 * BaseDirectory therefore has to be corrected some other way. */
	snprintf (libdir, sizeof (libdir), "%s", runtimeRoot);
	path_join (etcdir, sizeof (etcdir), runtimeRoot, "etc");
	mv_log ("BCL from %s/mono/4.5, config %s", libdir, etcdir);
	mono_set_dirs (libdir, etcdir);


	MV_STAGE("config");

	/* ---- 5. Config ---------------------------------------------------
	 * mono_config_parse_memory instead of mono_config_parse(NULL): the latter
	 * reads <etcdir>/mono/config from the filesystem, one more thing to ship
	 * and to get wrong. Must precede jit_init so the dllmaps are in place
	 * before any assembly is loaded. */
	mono_config_parse_memory (g_machine_config);

	MV_STAGE("pinvoke resolver");

	/* ---- 6. P/Invoke resolver ---------------------------------------
	 * Registered before jit_init because mscorlib's own module initialisers can
	 * P/Invoke. mono_dl_fallback_register does not need a live runtime. */
	if (vita_dl_register () != 0) {
		monovita_logf ("monovita: could not register the P/Invoke resolver; "
		                 "no native call would resolve\n");
		return -1;
	}
	report_missing_pinvokes ();

	MV_STAGE("engine selection");

	/* ---- 7. Engine ---------------------------------------------------
	 * mono_jit_set_aot_mode is not used: we are not AOT. The interpreter is
	 * selected the same way the `mono` driver does it, through the runtime
	 * option parser, because there is no public API for it. */
	if (g_interp_mode == MONOVITA_INTERP_ALL) {
		/* NOT mono_jit_parse_options ("--interpreter").
		 *
		 * That was the original approach, on the stated reasoning that it is "the
		 * same way the mono driver does it". It is not: "--interpreter" is handled
		 * only by the driver's own argument loop in driver.c, which an embedder
		 * never runs, and mono_jit_parse_options rejects the unknown option and
		 * exits the process. On hardware that produced a silent clean exit at
		 * "stage: engine selection" -- no fault, no coredump, and the watchdog
		 * correctly stayed quiet because there was nothing left to watch.
		 *
		 * patches/mono/0020 exposes the setter the driver actually calls. */
		extern void mono_vita_use_interpreter (void);
		mono_vita_use_interpreter ();
		mv_log ("interpreter engine selected");
	}

	/* ---- 7b. JIT optimisation set ------------------------------------
	 * Mono's embedding default (DEFAULT_OPTIMIZATIONS in mini/driver.c) already
	 * includes inline, loop, intrins, float32, simd, cmov and alias-analysis, so
	 * there is no free win in the obvious flags -- that was checked rather than
	 * assumed. What it does NOT include is `abcrem` (array bound checks removal),
	 * `sched` (instruction scheduling) and `leaf`, all of which are safe, plus
	 * `unsafe`, which is not.
	 *
	 * Which of those actually helps a 444 MHz Cortex-A9 running Celeste's frame
	 * loop is an empirical question, and rebuilding Mono per experiment is a
	 * ~12-minute round trip. So the set is a marker file: put a comma-separated
	 * list in jit-opt.txt and it is added to the default.
	 *
	 * The names are validated first: an unknown one makes Mono exit(1). */
	{
		char optSpec[128];
		if (mv_read_line_file ("ux0:data/Celeste/jit-opt.txt", optSpec,
		                       sizeof (optSpec))
		    && mv_optflags_valid (optSpec)) {
			char arg[160];
			char *argv[1];
			snprintf (arg, sizeof (arg), "-O=%s", optSpec);
			argv[0] = arg;
			mono_jit_parse_options (1, argv);
			mv_log ("JIT optimisations: default plus '%s'", optSpec);
		}
	}
	/* Mono's default inline limit is only 20 IL bytes. Sprite wrappers and
	 * vector operators exceed it. Test a larger budget without changing the
	 * game's code or arithmetic; the JIT's cost and recursion guards still apply. */
	{
		char limit[16];
		if (mv_read_line_file("ux0:data/Celeste/jit-inline-limit.txt", limit, sizeof(limit))
		    && (!strcmp(limit, "100") || !strcmp(limit, "500")))
			setenv("MONO_INLINELIMIT", limit, 1);
		mv_log("JIT inline limit: %s", getenv("MONO_INLINELIMIT") ? getenv("MONO_INLINELIMIT") : "20");
	}

	/* SGen's nursery default is 4 MiB, which is a reasonable fraction of the
	 * ~340 MiB budget and is left alone. What is NOT left alone: Mono's
	 * default is to use a separate thread per major collection worker, one per
	 * core. Only 3 of the Vita's 4 Cortex-A9 cores are available to user code
	 * (the fourth is reserved for the system), and each worker's stack is
	 * committed up front, so cap the count. */
	/* SERIAL marksweep, not concurrent, while a hardware fault is open.
	 *
	 * This was "marksweep-conc". The concurrent major collector marks alongside
	 * running mutators and leans on write barriers and the card table being exactly
	 * right -- and this port is weak in precisely that area: mprotect does not change
	 * hardware permissions at all (weakness 3), and there is no W^X.
	 *
	 * On hardware the port faults reproducibly inside the sweep
	 * (sweep_block_for_size, sgen-marksweep.c:1435) with the block's memory mapped,
	 * nothing unmapped, nothing zeroed and no failed allocation -- i.e. the block's
	 * in-band MSBlockInfo header looks corrupt rather than absent. A collector that
	 * runs concurrently with mutators is the most plausible remaining producer of
	 * that, and switching to the serial one is a single-variable test costing one
	 * launch, which is cheaper than any instrumentation left to write.
	 *
	 * If this fixes it the answer is NOT to ship serial silently: it is slower, and
	 * the real question becomes which barrier this port fails to honour. Serial did
	 * move the fault -- the sweep crash vanished and the run advanced from
	 * "preload: System.Xml" to the content hook's first texture -- so it stays for now.
	 *
	 * 144m, chosen to be a bound the partition can actually HONOUR.
	 *
	 * 176m could not be: USER_RW is ~241 MiB, the C heap reserves 32 and the
	 * graphics driver holds 50-65 in main RAM, so a heap allowed to reach 176 sums to
	 * 258-273 against 241. A 25-minute run duly died reaching for it --
	 * sceKernelAllocMemBlock refused, three pools at zero, exit(). An unreachable
	 * bound is worse than a smaller one: SGen grows toward it instead of collecting,
	 * and the failure arrives as exhaustion rather than pressure.
	 *
	 * 32 + 65 + 144 = 241, i.e. exactly the partition with nothing spare, which is
	 * the most that can be offered without over-committing again. Whether Celeste's
	 * full map set fits inside it is a separate question the arithmetic in
	 * docs/mono-port.md suggests it may not.
	 *
	 * MEASURED WHAT THIS ACTUALLY BOUNDS (sgen-memory-governor.c:463-477): one
	 * counter, charged by exactly three things -- the nursery once, major-heap
	 * blocks at 16 KiB each, and LOS sections. NOT bounded: the 8 MiB card table
	 * (sgen-cardtable.c:601), SGen's internal slabs, mmap'd assembly images, and
	 * alignment slack. So monovita_status_line's heap= figure, which is
	 * vita_mmap's committed total, is a strict superset and cannot be compared
	 * with this number: heap=104268K against a 96m cap meant the governed heap
	 * was around 85-90 MiB with ~14 MiB of ungoverned overhead, not a cap being
	 * exceeded. Tried on hardware: 64m dies earlier (VirtualTexture's static
	 * ctor), 128m dies in the same place as 96m. The cap is not the binding
	 * constraint; the partition is.
	 *
	 * max-heap-size is the other half, and it is the structural one. USER_RW is about
	 * 241 MiB on hardware; the C heap reserves 96 up front, and SGen was free to grow
	 * into all of the remainder, which is why sceGxmCreateRenderTarget found -2048K
	 * free and could not get the 944 KiB it needed for its own driver memblock. An
	 * unbounded collector on a partition shared with the C heap and the GPU driver is
	 * not something the driver can be tuned around.
	 *
	 * 96m leaves roughly 145 - 96 = 49 MiB for the driver, the loaded assemblies and
	 * everything else. That is a guess at the split, not a measurement, and it may be
	 * too tight: the emulator's heap reached 165 MiB with no cap at all, so Celeste
	 * may simply not fit until the atlas and audio residency work is revisited. If the
	 * game now dies of OOM instead of a fault, that is progress of a kind -- a bounded
	 * failure with a number attached rather than a corrupt sweep. */
	/* Every name here must be one SGen actually defines. It validates the list,
	 * and on an unknown option it prints its whole usage block to stderr and
	 * IGNORES that option -- it does not fail, so a misspelling is silent unless
	 * something is reading stderr. This carried "max-heap-workers=2" for a while,
	 * which SGen has never had; the intended meaning (do not collect in parallel)
	 * is already what "major=marksweep" selects, as against marksweep-conc and
	 * marksweep-par. It was found in a coredump's TTY_INFO note, which is the only
	 * place this port's stderr survives a hard fault. */
	/* nursery-size was tried at 16 MiB and REVERTED. Kept as a record so it is not
	 * re-tried blind.
	 *
	 * Reasoning was sound and the result was not: the churn is short-lived
	 * (Celeste.RunLengthEncoding.Decode appends char-by-char into a StringBuilder
	 * per tile of every map), which is what a nursery absorbs. Measured on
	 * hardware it made things worse -- committed heap went 104 -> 128 MiB, free
	 * USER_RW fell 43 -> 18 MiB, and the loader still did not progress. A 16 MiB
	 * nursery on this CPU trades more frequent short pauses for rarer long ones,
	 * which does not help a thread that is already the bottleneck, and it costs 16
	 * MiB of a partition that has none to spare.
	 *
	 * The original note, for the next attempt:
	 *
	 * Symptom that motivated it, seen on the panel: during AreaData.Load the game
	 * froze on one frame and the audio broke up badly. That is not a deadlock, it
	 * is collection frequency -- every stop-the-world starves the render thread and
	 * underruns the mixer.
	 *
	 * The workload is the reason a bigger nursery is the right lever rather than a
	 * bigger heap. Celeste.RunLengthEncoding.Decode appends char-by-char into a
	 * StringBuilder for every tile of every map, so the churn is enormous and
	 * almost entirely short-lived -- objects that die before they are ever promoted.
	 * That is precisely what a nursery absorbs. The heap cap is NOT the constraint
	 * here: it sits at 104 MiB against a 176m bound, so collections are being
	 * triggered by the survivor-plus-33% rule (sgen-memory-governor.c:90-121), not
	 * by exhaustion, and raising the bound again would change nothing.
	 *
	 * 16 MiB is charged once against max-heap-size at init and the nursery is
	 * static here (dynamic-nursery is off), so this is a fixed 16 MiB, not a
	 * growth allowance. */
	static const char *gc_params =
		"major=marksweep,minor=simple,max-heap-size=144m";
	/* mono_gc_params_set is not public in 6.12; the environment variable is the
	 * supported route and is read during mono_jit_init_version. */
	setenv ("MONO_GC_PARAMS", gc_params, 0 /* do not override a user setting */);

	/* Optional: make SGen check its own structures, gated on a file.
	 *
	 * Hardware faults reproducibly inside the sweep with a block whose in-band
	 * MSBlockInfo looks corrupt, and every path this port has for damaging it has
	 * been eliminated by test. Guard pages cannot help find the culprit because
	 * mprotect does not change hardware permissions here (weakness 3), so an
	 * overrun writes through silently and is only discovered a collection later.
	 *
	 * SGen ships better checking than anything worth hand-rolling for this:
	 * verify-before-collections walks and validates the heap before each
	 * collection, and check-mark-bits validates the mark bitmap. Either turns
	 * "something corrupted a block" into "this structure was already wrong at
	 * collection N", which is the difference between a symptom and a location.
	 *
	 * This asked for "check-at-collect" for a while, which is not an option SGen
	 * has -- so it was ignored with a usage dump to stderr, and the verification
	 * that did run was only whatever the other names bought. Cross-check any
	 * option added here against the list SGen prints, not against memory.
	 *
	 * Both are slow -- debugging modes, not something to ship -- so this is opt-in
	 * like the port's other diagnostics. */
	if (mv_file_exists ("ux0:data/Celeste/gc-verify.txt")) {
		/* The leading "1" is a verbosity level, not an option name, and it is what
		 * makes this diagnostic self-interpreting. SGen logs "Start nursery
		 * collection" and "Start major collection" at level 1 (sgen-gc.c), so the log
		 * shows whether any collection actually ran.
		 *
		 * That matters because the first run with verification on reported nothing and
		 * still faulted, which reads like "the heap was clean" but is equally
		 * consistent with "no collection completed first" -- verification only
		 * happens AT a collection. Without the level the result cannot distinguish
		 * the two, and a silent pass would be mistaken for evidence. */
		setenv ("MONO_GC_DEBUG", "1,verify-before-collections,check-mark-bits", 1);
		mv_log ("SGen self-verification enabled (gc-verify.txt present); "
		        "collections will be much slower");
	}

	/* Cooperative suspend is a build-time property (--enable-cooperative-suspend
	 * gives MONO_THREADS_SUSPEND_FULL_COOP), but MONO_THREADS_SUSPEND can
	 * override it at run time — and any other value aborts in
	 * vita_thread.c's suspend_not_available(). Pin it so a stray environment
	 * cannot turn the GC into a heap corruptor. Overriding unconditionally
	 * (not with setenv's no-override flag) is deliberate here. */
	setenv ("MONO_THREADS_SUSPEND", "coop", 1);

	/* eglib's logging, through our sink.
	 *
	 * This is the one that matters most. Mono reports fatal problems -- failed
	 * assertions, corlib mismatches, "cannot open assembly" -- with g_error and
	 * g_assert, which go to eglib's default log handler and then to stderr, and
	 * are then followed by abort(). On this platform stderr is discarded, so the
	 * process simply vanished into _kill_r with no explanation: the coredump
	 * showed abort() but not why. Routing these three hooks turns that into a
	 * readable message.
	 *
	 * Installed before anything else that can fail. */
	monoeg_log_set_default_handler (mv_glib_log, NULL);
	monoeg_set_print_handler (mv_glib_print);
	monoeg_set_printerr_handler (mv_glib_print);

	/* Mono's own tracing, through our sink.
	 *
	 * mono_jit_init_version loads mscorlib and can sit there indefinitely if an
	 * assembly cannot be opened or a probing path is wrong. From outside it is
	 * indistinguishable from a hang in the JIT. The "asm" mask names each
	 * assembly as it is looked up and loaded, which turns that into a specific
	 * question. Installed before jit_init because that is what it is for. */
	/* Send Mono's log to a real file.
	 *
	 * Mono's fatal errors take a path our log sink never sees: g_error goes to
	 * mono_log_write_logfile, which fprintf()s to its own logFile handle and then
	 * aborts by design (mono-log-common.c:137). logFile defaults to stderr, and
	 * on this platform stdio output is discarded -- so the runtime aborted with
	 * the reason written to nowhere, which is why the coredump showed abort()
	 * and nothing else. Pointing the destination at a file on the card makes
	 * that message readable. */
	mono_trace_set_logdest_string (MONOVITA_MONO_LOG);

	mono_trace_set_log_handler (mv_mono_log, NULL);
	{
		extern void vita_managed_prof_init(void);
		vita_managed_prof_init();
	}
	{
		/* Off unless asked for.
		 *
		 * Assembly tracing at debug level is what made the startup failures
		 * diagnosable, but every line is a separate open/write/close on the
		 * memory card -- 150 of them just to load the BCL. That is far too slow
		 * to leave on, and slow enough to look like a hang. MONO_LOG_LEVEL and
		 * MONO_LOG_MASK are Mono's own knobs, so a future run can turn it back
		 * on from the launcher without a rebuild. */
		const char *level = getenv ("MONO_LOG_LEVEL");
		const char *mask = getenv ("MONO_LOG_MASK");

		if (mv_file_exists (DATA_MARKER_PROFILE)) {
			vita_prof_enable (1);
			mv_log ("profile.txt present; sampling managed code (1 poll in 64). "
			        "Reports name the hottest methods, which is what to detour.");
		}

		/* A marker file stands in for the environment the console does not have. */
		if (level == NULL && mv_file_exists (DATA_MARKER_GC_LOG)) {
			setenv ("MONO_LOG_LEVEL", "info", 1);
			setenv ("MONO_LOG_MASK", "gc", 1);
			level = getenv ("MONO_LOG_LEVEL");
			mask = getenv ("MONO_LOG_MASK");
			mv_log ("gc-log.txt present; SGen will report each collection");
		}
		{
			/* mono-log.txt: "<level> <mask>", e.g. "debug aot". */
			static char spec[64], lvl[16], msk[40];
			if (level == NULL && mv_read_line_file ("ux0:data/Celeste/mono-log.txt", spec, sizeof (spec))
			    && sscanf (spec, "%15s %39s", lvl, msk) == 2) {
				level = lvl;
				mask = msk;
			}
		}
		if (level != NULL) {
			mono_trace_set_level_string (level);
			mono_trace_set_mask_string (mask != NULL ? mask : "all");
			mv_log ("mono tracing on: level=%s mask=%s", level,
			        mask != NULL ? mask : "all");
		} else {
			/* Errors still come through, which is what actually matters:
			 * a fatal g_error reaches the log either way. */
			mono_trace_set_level_string ("error");
		}
	}

	/* Tell the ARM backend what this CPU is.
	 *
	 * Mono detects ARM features through mono_hwcap, which on Linux reads
	 * /proc/self/auxv or /proc/cpuinfo. The Vita has neither, so every feature
	 * comes back false -- including thumb_supported -- and the JIT then dies on
	 * `g_assert (thumb_supported)' in mini-arm.c the first time it emits a
	 * Thumb-requiring sequence. That assertion was the entire startup failure,
	 * and it was invisible because the message goes through Mono's own log
	 * destination rather than our sink.
	 *
	 * MONO_CPU_ARCH is Mono's supported override, applied after detection
	 * precisely so it can correct it. The Vita's CPU is a Cortex-A9: ARMv7-A
	 * with Thumb-2. Set here rather than in the launcher so the runtime states
	 * its own hardware requirements. */
	if (!getenv ("MONO_CPU_ARCH"))
		setenv ("MONO_CPU_ARCH", "armv7-thumb2", 1);
	mv_log ("CPU arch override: MONO_CPU_ARCH=%s", getenv ("MONO_CPU_ARCH"));

	MV_STAGE("mono_jit_init_version");

	/* ---- 8. Initialise --------------------------------------------- */
	g_running = 1;
	MonoDomain *domain = mono_jit_init_version (MONOVITA_DOMAIN_NAME,
	                                            MONOVITA_RUNTIME_VERSION);
	if (!domain) {
		monovita_logf ("monovita: mono_jit_init_version(\"%s\", \"%s\") failed."
		         "  The usual cause is that the BCL under %s/mono/4.5 is missing, or\n"
		         "  its MONO_CORLIB_VERSION does not match this runtime "
		         "(expected 1A5E0066-58DC-428A-B21C-0AD6CDAE2789).\n",
		         MONOVITA_DOMAIN_NAME, MONOVITA_RUNTIME_VERSION, libdir);
		return -3;
	}

	MV_STAGE("loading the game assembly");

	/* ---- 9. Load the game ------------------------------------------- */
	/* The game assembly comes from the player's own copy. */
	path_join (exepath, sizeof (exepath), gameRoot, "Celeste.exe");

	MonoAssembly *asm_ = mono_domain_assembly_open (domain, exepath);
	if (!asm_) {
		monovita_logf ("monovita: could not open %s."
		         "  Check the file exists and is the unmodified Celeste.exe "
		         "(1.4.0.0).\n", exepath);
		mono_jit_cleanup (domain);
		return -2;
	}

	/* ---- 10. Run ---------------------------------------------------
	 * mono_jit_exec wants argv[0] to be the assembly path; the managed
	 * Environment.GetCommandLineArgs() is derived from it. Build a private
	 * argv so we never mutate the launcher's. */
	int margc = argc > 0 ? argc : 1;
	char **margv = (char **) calloc ((size_t) margc + 1, sizeof (char *));
	if (!margv) {
		monovita_logf ("monovita: out of memory building argv");
		mono_jit_cleanup (domain);
		return -1;
	}
	margv[0] = exepath;
	for (int i = 1; i < margc; i++)
		margv[i] = argv[i];

	{
		char status[256];
		monovita_status_line (status, sizeof (status));
		monovita_logf ("%s", status);
	}

	/* Installed as late as possible but before any managed code runs, so it is
	 * in place for the game's own static constructors. */
	mono_install_unhandled_exception_hook (mv_unhandled_exception, NULL);

	install_content_hook (domain, asm_, runtimeRoot);
	{
		extern void vita_sprite_hook_install(void);
		vita_sprite_hook_install();
	}
	{
		char hook_path[512];
		extern void vita_sprite_fast_install(MonoDomain *domain, const char *hook_path);
		extern void vita_tile_fast_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path);
		extern void vita_particle_fast_install(MonoDomain *domain, MonoAssembly *game, const char *hook_path);
		extern void vita_jit_sprite_inline(MonoImage *game);
		extern void vita_jit_list_inline(void);
		path_join(hook_path, sizeof(hook_path), runtimeRoot, "managed/CelesteVitaContent.dll");
		/* Before any hook installer JIT-compiles game code (and so inflates
		 * List<Entity> and friends). */
		vita_jit_list_inline();
		vita_sprite_fast_install(domain, hook_path);
		vita_tile_fast_install(domain, asm_, hook_path);
		vita_particle_fast_install(domain, asm_, hook_path);
		vita_jit_sprite_inline(mono_assembly_get_image(asm_));
		{
			extern void vita_microbench_run(MonoDomain *domain, const char *hook_path);
			vita_microbench_run(domain, hook_path);
		}
		{
			extern void vita_layout_probe (MonoImage *game);
			vita_layout_probe (mono_assembly_get_image (asm_));
		}
		{
			extern void vita_jitdump_start(MonoDomain *domain);
			vita_jitdump_start(domain);
		}
	}

	MV_STAGE ("entering managed Main");
	int rc = mono_jit_exec (domain, asm_, margc, margv);
	/* Reaching this line at all is the useful part: without it there is no way
	 * to tell a game that ran and exited from one that died inside managed
	 * code, since both leave the log ending at the last thing the runtime
	 * happened to say. */
	mv_log ("managed Main returned %d", rc);

	/* mono_jit_exec returns 0 when the entry point is void Main(); the real
	 * exit code (if the game called Environment.Exit) is here. */
	int envrc = mono_environment_exitcode_get ();
	if (envrc != 0)
		rc = envrc;

	free (margv);

	/* ---- 11. Shutdown ----------------------------------------------
	 * mono_jit_cleanup runs finalizers and stops the GC threads. After it
	 * returns, no managed code can run, so it is safe to tear down the
	 * platform layer — and it must be in this order: freeing the JIT slabs
	 * while a finalizer thread is still executing JITted code would unmap the
	 * code under it. */
	mono_jit_cleanup (domain);
	g_running = 0;

	vita_dl_unregister ();
	vita_codeman_shutdown ();
	vita_thread_shutdown ();

	return rc;
}
