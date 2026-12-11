/* vita_dl.c — see vita_dl.h for the design and the rationale.
 *
 * Two responsibilities, both forced on us by the absence of dlopen:
 *
 *   1. A MonoDlFallbackHandler that answers every mono_dl_open/mono_dl_symbol
 *      out of a statically generated table.
 *
 *   2. The mono_dl_* *platform* backend, because mono/utils/mono-dl-posix.c is
 *      guarded by `#if defined(_POSIX_VERSION) && !defined (HOST_WASM)` and
 *      vitasdk's newlib does not define _POSIX_VERSION, so that file compiles
 *      to nothing and its symbols would otherwise be undefined at link time.
 */

#include "vita_dl.h"
#include "vita_fmod_dispatch.h"

#include "mono_boot.h"
#include <stdio.h>
#include <string.h>

/* mono/utils/mono-dl-fallback.h is a *public* Mono header: it includes only
 * mono-publib.h, needs no config.h and no glib, and compiles standalone
 * (verified). That is the only Mono header this file may include — see the
 * note on MonoDl below. */
#include <mono/utils/mono-dl-fallback.h>

/* Prototypes for the platform backend we are standing in for.
 *
 * We deliberately do NOT include mono/utils/mono-dl.h: it pulls in
 * mono-compiler.h, refcount.h and glib, none of which are available without
 * the Mono build tree's generated config.h, and this file must also compile
 * standalone. mono-dl.h declares these taking `MonoDl *`, which is an
 * ANONYMOUS-struct typedef (`typedef struct { ... } MonoDl;`) and therefore
 * cannot be forward-declared compatibly. We never dereference the pointer, so
 * `void *` is used instead; it is ABI-identical on ARM and C performs no
 * cross-translation-unit type checking.
 *
 * Upstream reference, keep in sync — mono/utils/mono-dl.h:43-53:
 *     const char*  mono_dl_get_so_prefix (void);
 *     const char** mono_dl_get_so_suffixes (void);
 *     void*        mono_dl_open_file (const char *file, int flags);
 *     void         mono_dl_close_handle (MonoDl *module);
 *     void*        mono_dl_lookup_symbol (MonoDl *module, const char *name);
 *     int          mono_dl_convert_flags (int flags);
 *     char*        mono_dl_current_error_string (void);
 *     int          mono_dl_get_executable_path (char *buf, int buflen);
 *     const char*  mono_dl_get_system_dir (void);
 */
const char  *mono_dl_get_so_prefix (void);
const char **mono_dl_get_so_suffixes (void);
void        *mono_dl_open_file (const char *file, int flags);
void         mono_dl_close_handle (void *module);
void        *mono_dl_lookup_symbol (void *module, const char *name);
int          mono_dl_convert_flags (int flags);
char        *mono_dl_current_error_string (void);
int          mono_dl_get_executable_path (char *buf, int buflen);
const char  *mono_dl_get_system_dir (void);

/* Error strings handed back through the fallback API are freed by Mono with
 * g_free (mono/utils/mono-dl.c:224 and the MonoDlFallbackLoad contract in
 * mono-dl-fallback.h: "The err variable contents must be allocated using
 * g_malloc or g_strdup"). So they must come from Mono's allocator, not strdup.
 *
 * g_strdup cannot be called from here: eglib defines it as a static inline in
 * glib.h, so it is never an exported symbol and an extern declaration of it
 * simply fails to link. What eglib does export is the remapped allocator that
 * inline is built on -- eglib-remap.h maps g_memdup to monoeg_g_memdup -- and
 * that allocates through g_malloc, which is exactly the pairing g_free needs.
 * Using it directly keeps this file free of glib.h. */
extern void *monoeg_g_memdup (const void *mem, unsigned int byte_size);

static char *
monovita_dl_strdup (const char *str)
{
	if (str == NULL)
	{
		return NULL;
	}
	return (char *) monoeg_g_memdup (str, (unsigned int) strlen (str) + 1);
}

#include <stdint.h>

/* The generated table. Path comes from the build system so it can live in the
 * build directory: see src/monovita/CMakeLists.txt. */
#include MONOVITA_PINVOKE_TABLE

/* ---------------------------------------------------------------------- */

/* Sentinel handle for DllImport("__Internal"), which Mono turns into
 * mono_dl_open(NULL) (mono/metadata/native-library.c:758-760, and again at
 * :1068 for the non-netcore path). A lookup on this handle searches every
 * module, which is the right meaning: "resolve out of the running process". */
static const int g_main_handle_storage = 0;
#define MAIN_HANDLE ((void *) &g_main_handle_storage)

static MonoDlFallbackHandler *g_handler;

/* ------------------------------------------------------- name normalisation */

static int
ascii_lower (int c)
{
	return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static int
ends_with_ci (const char *s, size_t len, const char *suf)
{
	size_t n = strlen (suf);
	if (len < n)
		return 0;
	for (size_t i = 0; i < n; i++)
		if (ascii_lower ((unsigned char) s[len - n + i]) != ascii_lower ((unsigned char) suf[i]))
			return 0;
	return 1;
}

/* Reduce a module name to a canonical key.
 *
 * Mono may hand us any of the spellings a DllImport or a <dllmap> can produce:
 *   "SDL2"                  the raw DllImport name
 *   "libSDL2-2.0.so.0"      FNA.dll.config's linux dllmap target
 *   "SDL2.dll"              its windows target
 *   "libSDL2-2.0.0.dylib"   its osx target
 * plus, from Mono's own probing in mono_dl_build_path, prefixed/suffixed
 * variants. All of those must reach the same table entry.
 *
 * MUST stay in lockstep with normalise_module() in
 * src/monovita/gen_pinvoke.py — if the two disagree, a module listed in a .def
 * silently becomes unreachable, which is the worst failure mode available here
 * because the generated table still looks correct.
 *
 * Returns the number of bytes written (excluding the NUL). */
static size_t
normalise_module (const char *name, char *out, size_t outsz)
{
	if (!name || outsz == 0) {
		if (outsz)
			out[0] = 0;
		return 0;
	}

	/* basename: tolerate both separators */
	const char *b = name;
	for (const char *p = name; *p; p++)
		if (*p == '/' || *p == '\\')
			b = p + 1;

	size_t len = strlen (b);

	/* drop a leading "lib" */
	if (len > 3 &&
	    ascii_lower ((unsigned char) b[0]) == 'l' &&
	    ascii_lower ((unsigned char) b[1]) == 'i' &&
	    ascii_lower ((unsigned char) b[2]) == 'b') {
		b += 3;
		len -= 3;
	}

	/* drop .dll / .dylib / .so and any numeric .N tails, repeatedly, so
	 * "SDL2-2.0.so.0" -> "SDL2-2.0" */
	for (;;) {
		if (ends_with_ci (b, len, ".dll"))   { len -= 4; continue; }
		if (ends_with_ci (b, len, ".dylib")) { len -= 6; continue; }
		if (ends_with_ci (b, len, ".so"))    { len -= 3; continue; }
		/* trailing ".<digits>" */
		size_t k = len;
		while (k > 0 && b[k - 1] >= '0' && b[k - 1] <= '9')
			k--;
		if (k > 0 && k < len && b[k - 1] == '.') {
			len = k - 1;
			continue;
		}
		break;
	}

	/* drop a trailing "-N(.N)*" version tail: "SDL2-2.0" -> "SDL2" */
	{
		size_t k = len;
		while (k > 0 && ((b[k - 1] >= '0' && b[k - 1] <= '9') || b[k - 1] == '.'))
			k--;
		if (k > 0 && k < len && b[k - 1] == '-')
			len = k - 1;
	}

	size_t n = len < outsz - 1 ? len : outsz - 1;
	for (size_t i = 0; i < n; i++)
		out[i] = (char) ascii_lower ((unsigned char) b[i]);
	out[n] = 0;
	return n;
}

/* ------------------------------------------------------------ table search */

static const monovita_dl_module_t *
find_module (const char *name)
{
	char want[128];
	normalise_module (name, want, sizeof (want));
	if (!want[0])
		return NULL;

	char have[128];
	for (unsigned int i = 0; i < MONOVITA_DL_NMODULES; i++) {
		const monovita_dl_module_t *m = &g_modules[i];
		normalise_module (m->canonical, have, sizeof (have));
		if (strcmp (have, want) == 0)
			return m;
		if (m->aliases) {
			for (const char *const *a = m->aliases; *a; a++) {
				normalise_module (*a, have, sizeof (have));
				if (strcmp (have, want) == 0)
					return m;
			}
		}
	}
	return NULL;
}

static void *
find_in_module (const monovita_dl_module_t *m, const char *sym)
{
	for (unsigned int i = 0; i < m->nsymbols; i++) {
		if (m->symbols[i].name && strcmp (m->symbols[i].name, sym) == 0)
			return m->symbols[i].addr;   /* may be NULL: declared, not linked */
	}
	return NULL;
}

void *
vita_dl_lookup (const char *module, const char *symbol)
{
	if (!symbol)
		return NULL;

	if (module) {
		const monovita_dl_module_t *m = find_module (module);
		return m ? find_in_module (m, symbol) : NULL;
	}

	for (unsigned int i = 0; i < MONOVITA_DL_NMODULES; i++) {
		void *p = find_in_module (&g_modules[i], symbol);
		if (p)
			return p;
	}
	return NULL;
}

/* ------------------------------------------------------ missing-entry query */

unsigned int
vita_dl_missing_count (void)
{
	unsigned int n = 0;
	for (unsigned int i = 0; i < MONOVITA_DL_NMODULES; i++)
		for (unsigned int j = 0; j < g_modules[i].nsymbols; j++)
			if (g_modules[i].symbols[j].name && !g_modules[i].symbols[j].addr)
				n++;
	return n;
}

int
vita_dl_missing_at (unsigned int idx, const char **out_module, const char **out_symbol)
{
	unsigned int n = 0;
	for (unsigned int i = 0; i < MONOVITA_DL_NMODULES; i++) {
		for (unsigned int j = 0; j < g_modules[i].nsymbols; j++) {
			const monovita_dl_symbol_t *s = &g_modules[i].symbols[j];
			if (!s->name || s->addr)
				continue;
			if (n == idx) {
				if (out_module)
					*out_module = g_modules[i].canonical;
				if (out_symbol)
					*out_symbol = s->name;
				return 0;
			}
			n++;
		}
	}
	return -1;
}

/* --------------------------------------------------------- fallback handler */

static void *
vita_dl_load (const char *name, int flags, char **err, void *user_data)
{
	(void) flags;
	(void) user_data;

	if (err)
		*err = NULL;

	/* name == NULL is mono_dl_open(NULL), i.e. "the running process". */
	if (name == NULL)
		return MAIN_HANDLE;

	const monovita_dl_module_t *m = find_module (name);
	if (m)
		return (void *) m;

	/* Returning NULL lets Mono try its remaining probing paths and then
	 * raise DllNotFoundException naming this module — which is exactly the
	 * diagnosis we want. Record why, once, so the log says which module. */
	if (err)
		*err = monovita_dl_strdup ("monovita: module is not in the static P/Invoke table "
		                 "(add it to a .def; see src/monovita/vita_pinvoke.def)");
	return NULL;
}

static void *
vita_dl_symbol (void *handle, const char *name, char **err, void *user_data)
{
	(void) user_data;

	if (err)
		*err = NULL;
	if (!name)
		return NULL;

	/* The official FMOD module wins over the built-in engine, per symbol.
	 *
	 * WHY HERE AND NOT IN vita_dl_lookup, where this used to be. vita_dl_lookup only
	 * serves the MAIN_HANDLE branch below. Celeste declares its FMOD entry points as
	 * [DllImport("fmodstudio")], so Mono opens a handle for that module and every
	 * FMOD symbol takes the *other* branch -- find_in_module -- which never consulted
	 * this. The result was a log that said "routing 478 entry points to the official
	 * engine" while every single call still went to src/fmodvita. Placing it at the
	 * top of the one function Mono actually calls covers both handle kinds.
	 *
	 * PER SYMBOL, not all-or-nothing. An entry that did not bind returns NULL here
	 * and the search falls through to src/fmodvita's implementation of the same name.
	 * That matters because an unbound import is not a link error -- it would surface
	 * as an EntryPointNotFoundException somewhere unpredictable in the game.
	 *
	 * Costs one strcmp walk per distinct entry point at startup; Mono caches the
	 * resolved address, so it is not on any call path. */
	{
		void *official = vita_fmod_official_lookup (name);

		if (official != NULL)
			return official;
	}

	void *addr;
	const char *modname;

	if (handle == MAIN_HANDLE) {
		addr = vita_dl_lookup (NULL, name);
		modname = "__Internal";
	} else {
		const monovita_dl_module_t *m = (const monovita_dl_module_t *) handle;
		addr = find_in_module (m, name);
		modname = m->canonical;
	}

	if (addr)
		return addr;

	/* Distinguish the two failure modes, because they need different fixes:
	 *
	 *   - present in the table with a zero address: the .def declares it but
	 *     no library in this build defines it. The fix is to link the native
	 *     library (src/fna3d_gxm, src/fmodvita, an SDL2 port).
	 *   - absent from the table: the .def is incomplete. The fix is to add
	 *     the entry, or regenerate with defs_from_assembly.py.
	 *
	 * Either way we return NULL, so Mono raises EntryPointNotFoundException
	 * naming the symbol. We never return a non-NULL placeholder. */
	int declared = 0;
	if (handle != MAIN_HANDLE) {
		const monovita_dl_module_t *m = (const monovita_dl_module_t *) handle;
		for (unsigned int i = 0; i < m->nsymbols; i++)
			if (m->symbols[i].name && strcmp (m->symbols[i].name, name) == 0) {
				declared = 1;
				break;
			}
	}

	monovita_logf ("monovita: P/Invoke unresolved: %s!%s (%s)",
	         modname, name,
	         declared ? "declared in a .def but the native library is not linked "
	                    "into this build"
	                  : "not in the static P/Invoke table");

	if (err)
		*err = monovita_dl_strdup (declared
		                 ? "monovita: symbol declared but its native library is "
		                   "not linked into this build"
		                 : "monovita: symbol is not in the static P/Invoke table");
	return NULL;
}

static void *
vita_dl_close (void *handle, void *user_data)
{
	(void) handle;
	(void) user_data;
	/* Nothing is loaded, so nothing to unload. Our handles point at static
	 * storage and must not be freed. */
	return NULL;
}

int
vita_dl_register (void)
{
	if (g_handler)
		return 0;
	g_handler = mono_dl_fallback_register (vita_dl_load, vita_dl_symbol,
	                                      vita_dl_close, NULL);
	if (!g_handler) {
		monovita_logf ("monovita: mono_dl_fallback_register failed; no "
		                 "P/Invoke will resolve\n");
		return -1;
	}
	return 0;
}

void
vita_dl_unregister (void)
{
	if (!g_handler)
		return;
	mono_dl_fallback_unregister (g_handler);
	g_handler = NULL;
}

/* =====================================================================
 * Platform backend, standing in for mono/utils/mono-dl-posix.c.
 * ===================================================================== */

const char *
mono_dl_get_so_prefix (void)
{
	/* Managed code names modules without a prefix ("SDL2"), and our resolver
	 * normalises anyway, so there is nothing useful to prepend. */
	return "";
}

const char **
mono_dl_get_so_suffixes (void)
{
	/* Used by mono_dl_build_path to enumerate candidate filenames. The empty
	 * string must be present and last: it is what produces the bare,
	 * unsuffixed name that our table is keyed on. */
	static const char *suffixes[] = {
		".suprx",   /* the only shared-object form the Vita has a concept of */
		"",
		NULL,
	};
	return suffixes;
}

int
mono_dl_get_executable_path (char *buf, int buflen)
{
	/* Mono uses this to locate the runtime's own directory. On Vita the
	 * application lives at a fixed mount point; the launcher passes the real
	 * data root to monovita_run() and we call mono_set_dirs with it, so this
	 * value is only a fallback. */
	if (!buf || buflen <= 0)
		return -1;
	const char *p = "app0:/eboot.bin";
	size_t n = strlen (p);
	if (n + 1 > (size_t) buflen)
		return -1;
	memcpy (buf, p, n + 1);
	return 0;
}

const char *
mono_dl_get_system_dir (void)
{
	/* No system library directory to probe. */
	return NULL;
}

void *
mono_dl_open_file (const char *file, int flags)
{
	(void) file;
	(void) flags;
	/* There is no dlopen. Always failing here is what routes every lookup to
	 * the fallback handler registered above (mono/utils/mono-dl.c:212-232).
	 * This is not a stub standing in for missing work: it is the correct
	 * answer for this platform. */
	return NULL;
}

void
mono_dl_close_handle (void *module)
{
	(void) module;
}

void *
mono_dl_lookup_symbol (void *module, const char *name)
{
	(void) module;
	(void) name;
	/* Only reached for a MonoDl whose dl_fallback is NULL
	 * (mono/utils/mono-dl.c:306-321). Every module we hand out comes from the
	 * fallback handler, so this cannot resolve anything. */
	return NULL;
}

int
mono_dl_convert_flags (int flags)
{
	/* There are no RTLD_* flags to translate into. Pass the value through so
	 * the fallback handler still sees MONO_DL_LAZY/LOCAL if it ever wants
	 * them. */
	return flags;
}

char *
mono_dl_current_error_string (void)
{
	/* Must be g_free-able by the caller. */
	return monovita_dl_strdup ("monovita: the PS Vita has no dynamic loader");
}
