/* SDL_GetBasePath, answered for this port's layout.
 *
 * FNA decides where the game's content lives in SDL2_FNAPlatform.GetBaseDirectory:
 * on Windows, macOS, Linux and FreeBSD it uses AppDomain.CurrentDomain.
 * BaseDirectory, and on every other platform -- which includes this one -- it
 * falls back to SDL_GetBasePath. FNAPlatform.TitleLocation is set from the
 * result, and every content path is built on that.
 *
 * SDL's own answer is the application's install directory, "app0:/", which is
 * inside the VPK. The player's content cannot be there: the port ships no game
 * data, and the VPK is read-only. So Celeste looked for
 * "app0:/Content/Monocle/MonocleDefault.xnb" and failed on its very first asset.
 *
 * The honest answer for this port is the directory holding Celeste.exe, which is
 * exactly what SDL_GetBasePath means -- "the directory where the application was
 * run from". The game was run from there in every sense that matters.
 *
 * This overrides SDL's implementation through the static P/Invoke table
 * (src/monovita/vita_pinvoke.def maps the managed entry point here), so it
 * changes what MANAGED callers see and leaves native SDL callers alone -- native
 * code that wants the real install directory still gets it.
 */

#include <SDL.h>
#include <string.h>

/* Must match DATA_ROOT in src/launcher/main.c. Kept as a literal rather than
 * shared through a header because this file is deliberately independent of the
 * launcher: it is linked into the same binary but describes a fact about the
 * on-device layout, which docs/packaging.md also states. */
#define CV_GAME_ROOT "ux0:data/Celeste/"

char *
vita_SDL_GetBasePath (void)
{
	/* SDL's contract: the caller frees this with SDL_free, so it must come from
	 * SDL's allocator, and it ends with a path separator. */
	size_t len = strlen (CV_GAME_ROOT) + 1;
	char *out = (char *) SDL_malloc (len);

	if (out == NULL)
	{
		return NULL;
	}
	memcpy (out, CV_GAME_ROOT, len);
	return out;
}
