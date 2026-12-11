/* Scripted controller input, for testing the port without a pair of hands.
 *
 * Everything past Celeste's title screen is behind a button press, so "does the
 * gameplay path render" could not be answered at all from a headless run: the
 * emulator's keyboard mapping cannot be driven from a script (synthetic key
 * events do not reach the guest -- five were sent and the game's own pad state
 * never showed a press), and on hardware there is nobody in the room. The
 * consequence was that the whole 320x180 gameplay pipeline -- lighting, bloom,
 * mirrors, the level render targets -- stayed untested while the menus were being
 * fixed, which is the wrong way round: the render-target padding bug lived
 * exactly there and took a day to find.
 *
 * So the port can replay a script. FNA reads the pad by polling
 * SDL_GameControllerGetButton per button per frame (SDL2_FNAPlatform.GetGamePadState),
 * and the static P/Invoke table lets a managed entry point be pointed at our own
 * C function instead. This wrapper calls the real SDL and ORs in whatever the
 * script says is held, so a scripted press is indistinguishable from a real one
 * to everything above it -- including Celeste's own input remapping.
 *
 * It is inert unless the script file exists, so a shipped build behaves exactly
 * as if this file were not linked in.
 *
 * SCRIPT FORMAT -- ux0:data/Celeste/autoinput.txt, one press per line:
 *
 *     # comment
 *     <at seconds> <button> <hold seconds>
 *
 *     3.0   start   0.15
 *     4.0   a       0.15      # confirm; "a" is the position, drawn as cross
 *     6.0   down    0.15
 *
 * Times are measured from the first poll, which is the game's first frame of
 * input rather than process start, so they line up with what is on screen.
 * Button names are SDL's own (a, b, x, y, back, guide, start, leftstick,
 * rightstick, leftshoulder, rightshoulder, dpup, dpdown, dpleft, dpright), which
 * is what SDL_GameControllerGetButtonFromString accepts.
 */

#include <SDL.h>
#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <stdlib.h>
#include <string.h>

#define SCRIPT_PATH "ux0:data/Celeste/autoinput.txt"

/* Raised from 64, which silently truncated real scripts.
 *
 * The five-minute soak script is 145 presses. The parser stopped at 64 -- the
 * 64th is at t=141s -- so the last two and a half minutes of that run had no
 * input at all, and the memory trace it produced was measuring an idle level
 * rather than the walking-and-jumping one its own header described. Nothing said
 * so, which is the actual defect; the cap is secondary. Both are fixed: the limit
 * is high enough for a long script, and exceeding it now says so. */
#define MAX_PRESSES 512

typedef struct
{
	uint64_t startUs;
	uint64_t endUs;
	int button;      /* SDL_GameControllerButton */
} ScriptedPress;

/* SDL_Log goes to stderr, and this platform discards that -- the launcher
 * established it while chasing lost printf output, and fmodvita's whole audio
 * diagnostic stream was lost the same way. So none of this file's output was ever
 * readable on the device, including the truncation warning below and the
 * confirmation that a script had loaded at all. monovita_logf is the port's own
 * line-oriented sink, which the launcher points at its log file.
 *
 * Declared here rather than through a header to keep this file's dependencies as
 * they are; it is linked into the same binary. */
extern void monovita_logf (const char *fmt, ...);

static ScriptedPress g_presses[MAX_PRESSES];
static int g_count;
static int g_loaded;
static int g_stopped;
static uint64_t g_baseUs;
static int g_fromLevel;
static int g_levelStarted;

/* Keep physical controls usable, but do not score a manually driven replay or
 * idle-menu profile as a repeatable benchmark. Check the marker at most once,
 * on the first physical input, so normal polling does no extra file I/O. */
static void note_physical_input(void)
{
	static int reported;
	static int profiling = -1;
	if (reported) return;
	if (profiling < 0)
	{
		SceUID fd = sceIoOpen("ux0:data/Celeste/profile.txt", SCE_O_RDONLY, 0777);
		profiling = fd >= 0;
		if (fd >= 0) sceIoClose(fd);
	}
	if (g_count > 0 || profiling)
	{
		reported = 1;
		monovita_logf("autoinput: physical input detected; discard this benchmark run");
	}
}

Sint16 vita_SDL_GameControllerGetAxis(SDL_GameController *controller,
	SDL_GameControllerAxis axis)
{
	Sint16 value = SDL_GameControllerGetAxis(controller, axis);
	/* Ignore stick noise well inside FNA's normal gameplay dead zone. */
	if (value > 8000 || value < -8000) note_physical_input();
	return value;
}

/* Confirm is also Dash on this console. Repeated menu-confirm presses kept
 * killing the player after resuming Old Site, so the benchmark mixed rendering
 * with deaths, respawns and audio reinitialization. This opt-in mode releases
 * scripted input as soon as the renderer first sees a gameplay buffer. */
void vita_autoinput_level_started(void)
{
	static int checked;
	SceUID fd;
	if (checked) return;
	checked = 1;
	fd = sceIoOpen("ux0:data/Celeste/autoinput-from-level.txt", SCE_O_RDONLY, 0777);
	if (fd >= 0)
	{
		sceIoClose(fd);
		g_levelStarted = 1;
		g_baseUs = sceKernelGetProcessTimeWide();
		monovita_logf("autoinput: level-relative replay started; t=0 at first gameplay buffer");
	}
	fd = sceIoOpen("ux0:data/Celeste/autoinput-stop-at-level.txt", SCE_O_RDONLY, 0777);
	if (fd < 0) return;
	sceIoClose(fd);
	g_stopped = 1;
	monovita_logf("autoinput: stopped at first gameplay buffer; physical controls remain active");
}

/* No stdio: this is called from the render loop every frame, and the file layer
 * is the one place this port has had to be careful about re-entry. */
static char* read_script(void)
{
	SceUID fd;
	char *buf;
	int size, got = 0;

	fd = sceIoOpen(SCRIPT_PATH, SCE_O_RDONLY, 0777);
	if (fd < 0)
	{
		return NULL;
	}
	size = (int) sceIoLseek(fd, 0, SCE_SEEK_END);
	sceIoLseek(fd, 0, SCE_SEEK_SET);
	if (size <= 0 || size > 64 * 1024)
	{
		sceIoClose(fd);
		return NULL;
	}
	buf = (char*) malloc((size_t) size + 1);
	if (buf == NULL)
	{
		sceIoClose(fd);
		return NULL;
	}
	while (got < size)
	{
		int n = sceIoRead(fd, buf + got, (SceSize) (size - got));
		if (n <= 0)
		{
			break;
		}
		got += n;
	}
	sceIoClose(fd);
	buf[got] = '\0';
	return buf;
}

static void parse_script(void)
{
	char *text = read_script();
	char *line, *next;

	if (text == NULL)
	{
		return;
	}

	for (line = text; line != NULL && *line != '\0' && g_count < MAX_PRESSES; line = next)
	{
		char name[32];
		double at, hold;
		int button;
		char *p;

		next = strchr(line, '\n');
		if (next != NULL)
		{
			*next = '\0';
			next += 1;
		}

		p = strchr(line, '#');
		if (p != NULL)
		{
			*p = '\0';
		}
		if (line[0] == '\0')
		{
			continue;
		}

		/* No sscanf %f: newlib's floating-point scanf pulls in a large chunk of
		 * libc and this needs two numbers and a word. */
		at = strtod(line, &p);
		if (p == line)
		{
			continue;
		}
		while (*p == ' ' || *p == '\t')
		{
			p += 1;
		}
		{
			size_t n = 0;
			while (p[n] != '\0' && p[n] != ' ' && p[n] != '\t' && n < sizeof(name) - 1)
			{
				name[n] = p[n];
				n += 1;
			}
			name[n] = '\0';
			p += n;
		}
		hold = strtod(p, NULL);
		if (hold <= 0.0)
		{
			hold = 0.15;   /* about nine frames: long enough for any Pressed test */
		}

		button = (int) SDL_GameControllerGetButtonFromString(name);
		if (button < 0)
		{
			monovita_logf ("autoinput: unknown button '%s' -- line ignored", name);
			continue;
		}

		g_presses[g_count].startUs = (uint64_t) (at * 1000000.0);
		g_presses[g_count].endUs = g_presses[g_count].startUs
		                           + (uint64_t) (hold * 1000000.0);
		g_presses[g_count].button = button;
		g_count += 1;
	}

	/* Did the script have more to say than we can hold? Count what is left
	 * rather than just noting that we stopped, so the log says how much of the
	 * run will be unscripted. */
	if (g_count >= MAX_PRESSES)
	{
		int extra = 0;
		char *p;
		for (; line != NULL && *line != '\0'; line = next)
		{
			next = strchr (line, '\n');
			if (next != NULL)
			{
				*next = '\0';
				next += 1;
			}
			p = strchr (line, '#');
			if (p != NULL)
			{
				*p = '\0';
			}
			if (line[0] != '\0' && strtod (line, &p) >= 0.0 && p != line)
			{
				extra += 1;
			}
		}
		monovita_logf ("autoinput: TRUNCATED -- %d presses held, %d more in the "
		               "file were dropped. Everything after the last held press "
		               "runs with no input; raise MAX_PRESSES.",
		               g_count, extra);
	}

	free(text);

	if (g_count > 0)
	{
		monovita_logf ("autoinput: replaying %d scripted press(es) from "
		               SCRIPT_PATH ", last at t=%.1fs", g_count,
		               (double) g_presses[g_count - 1].startUs / 1000000.0);
	}
}

/* Managed callers reach this instead of SDL's own, through the static P/Invoke
 * table; native SDL users are untouched. */
Uint8 vita_SDL_GameControllerGetButton(
	SDL_GameController *gamecontroller,
	SDL_GameControllerButton button
) {
	Uint8 real = SDL_GameControllerGetButton(gamecontroller, button);
	uint64_t now;
	int i;

	if (real) note_physical_input();
	if (real || g_stopped)
	{
		return real;
	}
	if (!g_loaded)
	{
		SceUID fd;
		g_loaded = 1;
		if (!g_levelStarted) g_baseUs = sceKernelGetProcessTimeWide();
		fd = sceIoOpen("ux0:data/Celeste/autoinput-from-level.txt", SCE_O_RDONLY, 0777);
		g_fromLevel = fd >= 0;
		if (fd >= 0) sceIoClose(fd);
		parse_script();
	}
	if (g_count == 0 || (g_fromLevel && !g_levelStarted))
	{
		return 0;
	}

	now = sceKernelGetProcessTimeWide() - g_baseUs;
	for (i = 0; i < g_count; i += 1)
	{
		if (g_presses[i].button == (int) button &&
		    now >= g_presses[i].startUs && now < g_presses[i].endUs)
		{
			return 1;
		}
	}
	return 0;
}
