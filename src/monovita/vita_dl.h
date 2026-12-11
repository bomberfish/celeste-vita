/* vita_dl.h — P/Invoke resolution for Mono on PS Vita.
 *
 * THE PROBLEM
 * -----------
 * The Vita has no dlopen. There is no runtime loader we can drive: modules
 * (.suprx) can be loaded by the kernel, but user code cannot resolve a symbol
 * by name out of one, and a homebrew .velf has no dynamic symbol table at all.
 * Meanwhile every native call the game makes is a managed
 *
 *     [DllImport("SDL2")] static extern int SDL_Init(uint flags);
 *
 * which Mono services by mono_dl_open("SDL2") + mono_dl_symbol("SDL_Init").
 *
 * THE SHAPE OF THE FIX
 * --------------------
 * Everything is statically linked into one ELF, and we hand Mono a table that
 * maps ("module", "symbol") -> address. Mono has a first-class hook for
 * exactly this, mono/utils/mono-dl-fallback.h:
 *
 *     MonoDlFallbackHandler *mono_dl_fallback_register (load, symbol, close, ud);
 *
 * mono_dl_open() tries mono_dl_open_file() first, then walks the registered
 * fallback handlers (mono/utils/mono-dl.c:215-232). Since mono_dl_open_file()
 * can never succeed here, our handler serves every lookup.
 *
 * There is a second, separate obligation. mono/utils/mono-dl-posix.c is
 * wrapped in `#if defined(_POSIX_VERSION) && !defined (HOST_WASM)`, and
 * vitasdk's newlib does not define _POSIX_VERSION (verified: compiling
 * `#include <unistd.h>` + `#ifdef _POSIX_VERSION #error` does not trip), so
 * that file compiles to an empty translation unit and the whole mono_dl_*
 * platform layer goes missing. vita_dl.c therefore also supplies
 * mono_dl_open_file, mono_dl_close_handle, mono_dl_lookup_symbol,
 * mono_dl_convert_flags, mono_dl_current_error_string,
 * mono_dl_get_so_prefix/_suffixes, mono_dl_get_executable_path and
 * mono_dl_get_system_dir.
 *
 * WHERE THE TABLE COMES FROM
 * --------------------------
 * Not from C. vita_dl.c #includes a generated file, and the generator reads
 * .def text files:
 *
 *     src/monovita/gen_pinvoke.py  <out.inc>  <one-or-more .def files>
 *
 * so another component can add its own entries by shipping its own .def and
 * appending it to the MONOVITA_PINVOKE_DEFS CMake list — no C is edited and
 * no merge conflict is created in this directory. Format is documented at the
 * top of src/monovita/vita_pinvoke.def.
 *
 * WHY EVERY ENTRY IS A WEAK REFERENCE
 * -----------------------------------
 * The generated table takes the address of each native symbol. If the library
 * that defines it is not linked in yet — and while this port is in progress
 * most are not: src/fna3d_gxm and src/fmodvita are separate work items — a
 * strong reference would break the link for the whole project and block
 * everyone. So the generator emits
 *
 *     extern void SDL_Init (void) __attribute__((weak));
 *
 * which produces an R_ARM_ABS32 relocation that resolves to 0 when nothing
 * defines it (verified with arm-vita-eabi-nm/objdump). The resolver treats a
 * zero address as "not linked", logs it by name, and returns NULL — so Mono
 * raises EntryPointNotFoundException naming the exact symbol instead of
 * calling address 0. Diagnosable, and never a silent success.
 *
 * The declared type `void (void)` is a deliberate lie: we only ever take the
 * address, never call through it, and C does not type-check symbols across
 * translation units at link time. It is safe precisely because no real header
 * for these libraries is included here — including one would produce a
 * conflicting-declaration error, which is the desired failure mode.
 */

#ifndef MONOVITA_VITA_DL_H
#define MONOVITA_VITA_DL_H

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	const char *name;   /* managed EntryPoint name  */
	void       *addr;   /* NULL when not linked in  */
} monovita_dl_symbol_t;

typedef struct {
	const char                 *canonical;  /* e.g. "SDL2"                    */
	const char *const          *aliases;    /* NULL-terminated, or NULL       */
	const monovita_dl_symbol_t *symbols;
	unsigned int                nsymbols;
} monovita_dl_module_t;

/* Install the fallback handler. Must be called after mono_config_parse* and
 * before the first managed P/Invoke — monovita_run() does it before
 * mono_jit_init_version(). Returns 0 on success, -1 if Mono refused to
 * register the handler. Safe to call twice (second call is a no-op). */
int vita_dl_register (void);

/* Remove the handler again. Only needed for a clean shutdown. */
void vita_dl_unregister (void);

/* Direct lookup, bypassing Mono. `module` may be NULL to search every module
 * (this is what DllImport("__Internal") maps to, because Mono turns that into
 * mono_dl_open(NULL) — see mono/metadata/native-library.c:758). Returns NULL
 * if absent or present-but-not-linked. Exposed for the launcher's self-test
 * and for the crash reporter. */
void *vita_dl_lookup (const char *module, const char *symbol);

/* How many table entries have a NULL address, i.e. are declared in a .def but
 * not actually linked into this build. The launcher prints this at startup so
 * the gap is visible before the game trips over it rather than after. */
unsigned int vita_dl_missing_count (void);

/* Walk the missing entries. `idx` in [0, vita_dl_missing_count()). Writes
 * borrowed pointers (static storage, do not free). Returns 0 on success. */
int vita_dl_missing_at (unsigned int idx, const char **out_module, const char **out_symbol);

#ifdef __cplusplus
}
#endif

#endif /* MONOVITA_VITA_DL_H */
