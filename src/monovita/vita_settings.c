/* The runtime side of the in-game graphics settings.
 *
 * WHY THIS FILE EXISTS. Every quality knob this port added started life as a
 * marker file in ux0:data/Celeste, read once at startup. That is the right shape
 * for an experiment and the wrong one for a player: nobody is going to FTP a file
 * called bloom-scale.txt onto a memory card to turn bloom down. These functions
 * are what the settings menu calls instead, and they are exported to managed code
 * through the port's ordinary P/Invoke table (vita_settings.def) rather than any
 * new machinery.
 *
 * WHAT APPLIES IMMEDIATELY AND WHAT DOES NOT, which the menu has to be honest
 * about:
 *
 *   effect on/off      immediate -- it is a prologue patch, reversible now that
 *                     mv_effect_register keeps the original bytes.
 *   render resolution  NEXT LEVEL LOAD. The buffers are allocated by
 *                     GameplayBuffers.Create, and resizing a live render target
 *                     means handing the GPU a surface that no longer exists.
 *                     Faulting the console to avoid a reload prompt is a bad
 *                     trade, so the menu says "on next reload" instead.
 *
 * Settings persist to one small file, written on change. The marker files are
 * still read at startup and still win, because they are how the measurement
 * harness drives arms and that has to keep working.
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#include <psp2/registrymgr.h>

#include <mono/jit/jit.h>
#include <mono/metadata/assembly.h>
#include <mono/metadata/object.h>
#include <mono/metadata/class.h>

extern void monovita_logf (const char *fmt, ...);
extern int  mv_effect_set (const char *name, int cut);
extern int  mv_effect_get (const char *name);

#define CV_SETTINGS_PATH "ux0:data/Celeste/graphics.cfg"

/* Resolution percentages. Read by the GXM driver at render-target creation, which
 * is why they are plain globals with getters rather than living in the driver:
 * the driver is a separate translation unit and this keeps the ownership one-way. */
/* BALANCED BY DEFAULT, and the numbers are why.
 *
 * Measured on hardware with clocks pinned and defertex on, all four effects
 * enabled:
 *
 *   100% lighting/bloom resolution   32.2 fps
 *    50% lighting/bloom resolution   36.4 fps      <- this
 *    25%                             36.9 fps      (saturated; see below)
 *   bloom+lighting+backdrops CUT     46.7 fps
 *
 * 50% keeps every effect in the game and buys 4 fps. Going to 25% buys another
 * 0.5 fps -- inside the noise floor -- while visibly softening the image, which is
 * why the menu does not offer it.
 *
 * The effects themselves default ON, including backdrops: cutting backdrops was
 * measured at 18.7 fps against an 18.8 control, so it costs the parallax scenery
 * and buys NOTHING. It sat in the shipping config for a while on the strength of a
 * combined arm that never isolated it. */
static int g_light_scale = 50;
static int g_bloom_scale = 50;

/* Which preset is selected: 0 performance, 1 balanced, 2 quality, 3 custom.
 *
 * Stored here rather than derived from the individual settings, because "these
 * values happen to match Balanced" and "the player chose Balanced" are different
 * facts -- only the second should re-apply the preset's values after an update
 * changes what Balanced means. */
static int g_preset = 1;              /* balanced */

int  vita_settings_get_preset (void) { return g_preset; }
void vita_settings_set_preset (int p)
{
	g_preset = (p < 0 || p > 3) ? 1 : p;
}

int  vita_settings_light_scale (void) { return g_light_scale; }
int  vita_settings_bloom_scale (void) { return g_bloom_scale; }

/* Only the values the measurements support.
 *
 * 25% and 33% are deliberately NOT offered. Measured on hardware, lighting and
 * bloom at 25% gave 36.9 fps against 50%'s 36.4 -- inside the noise floor -- while
 * visibly softening the image. Offering them would be offering a worse picture for
 * no frame rate, so the setting snaps to the nearest supported step. */
static int
clamp_scale (int pct)
{
	if (pct <= 62) return 50;
	if (pct <= 87) return 75;
	return 100;
}

void
vita_settings_set_scale (const char *which, int pct)
{
	if (which == NULL)
		return;
	pct = clamp_scale (pct);
	if (strcmp (which, "light") == 0)
		g_light_scale = pct;
	else if (strcmp (which, "bloom") == 0)
		g_bloom_scale = pct;
	else
		return;
	monovita_logf ("settings: %s scale -> %d%% (applies at the next level load)",
	               which, pct);
}

int
vita_settings_get_scale (const char *which)
{
	if (which == NULL)
		return 100;
	if (strcmp (which, "light") == 0)
		return g_light_scale;
	if (strcmp (which, "bloom") == 0)
		return g_bloom_scale;
	return 100;
}

/* enabled = 1 means the effect runs; the patch is the inverse of that. */
void
vita_settings_set_effect (const char *name, int enabled)
{
	if (name == NULL)
		return;
	if (mv_effect_set (name, enabled ? 0 : 1))
		monovita_logf ("settings: %s -> %s", name, enabled ? "on" : "off");
}

int
vita_settings_get_effect (const char *name)
{
	return (name != NULL && mv_effect_get (name)) ? 0 : 1;
}

/* --------------------------------------------------------------- persistence */

void
vita_settings_save (void)
{
	char buf[256];
	int n;
	SceUID fd;

	n = snprintf (buf, sizeof (buf),
	              "# Written by the in-game graphics menu.\n"
	              "preset=%d\n"
	              "bloom=%d\nlighting=%d\nbackdrops=%d\ndisplacement=%d\n"
	              "detail=%d\n"
	              "light-scale=%d\nbloom-scale=%d\n",
	              g_preset,
	              vita_settings_get_effect ("bloom"),
	              vita_settings_get_effect ("lighting"),
	              vita_settings_get_effect ("backdrops"),
	              vita_settings_get_effect ("displacement"),
	              vita_settings_get_effect ("detail"),
	              g_light_scale, g_bloom_scale);
	if (n <= 0)
		return;
	fd = sceIoOpen (CV_SETTINGS_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC,
	                0777);
	if (fd < 0) {
		monovita_logf ("settings: could not write %s (0x%08X)",
		               CV_SETTINGS_PATH, (unsigned) fd);
		return;
	}
	sceIoWrite (fd, buf, (unsigned) n);
	sceIoClose (fd);
}

/* Applied after the effects are registered, and BEFORE cut-effects.txt is read,
 * so a marker file still overrides a saved setting -- the harness depends on
 * markers meaning what they say. */
void
vita_settings_load (void)
{
	char buf[512];
	SceUID fd;
	int n;
	char *line, *save;

	fd = sceIoOpen (CV_SETTINGS_PATH, SCE_O_RDONLY, 0777);
	if (fd < 0)
		return;
	n = sceIoRead (fd, buf, sizeof (buf) - 1);
	sceIoClose (fd);
	if (n <= 0)
		return;
	buf[n] = '\0';

	for (line = strtok_r (buf, "\r\n", &save); line != NULL;
	     line = strtok_r (NULL, "\r\n", &save)) {
		char *eq;
		int val;

		if (line[0] == '#')
			continue;
		eq = strchr (line, '=');
		if (eq == NULL)
			continue;
		*eq = '\0';
		val = atoi (eq + 1);

		if (strcmp (line, "preset") == 0)
			vita_settings_set_preset (val);
		else if (strcmp (line, "light-scale") == 0)
			g_light_scale = clamp_scale (val);
		else if (strcmp (line, "bloom-scale") == 0)
			g_bloom_scale = clamp_scale (val);
		else
			vita_settings_set_effect (line, val ? 1 : 0);
	}
	monovita_logf ("settings: loaded %s (light %d%%, bloom %d%%)",
	               CV_SETTINGS_PATH, g_light_scale, g_bloom_scale);
}


/* ------------------------------------------------------- the managed tick --- */

/* Give the managed settings menu a periodic call ON THE MAIN THREAD.
 *
 * WHY NOT A BACKGROUND THREAD, which is the obvious answer. StateProbe already
 * tried that and it crashed shutdown:
 *
 *   suspend-state failure on thread ('CV_STATE_PROBE'), state ASYNC_SUSPEND_REQUESTED
 *   mono FATAL Cannot read suspend state when target ... is in the ASYNC_SUSPEND_REQUESTED state
 *
 * Mono's shutdown suspends every managed thread through the PREEMPTIVE mechanism
 * while this port is cooperative-only, so any extra managed thread can be the one
 * that kills the process. StateProbe is opt-in for exactly that reason, and adding
 * a permanent one to ship a settings menu would be a poor trade.
 *
 * WHY NOT A DETOUR. The natural hook is MenuOptions.Create -- it returns the
 * TextMenu -- but its second parameter is EventInstance?, an FMOD struct this port
 * cannot name, so an ABI-matching replacement means guessing a struct layout. A
 * wrong guess corrupts the pause menu rather than failing cleanly.
 *
 * WHAT THIS DOES INSTEAD. The GXM driver's SwapBuffers already runs on the main
 * thread, in managed context, once a frame. It calls this (weakly, so the driver
 * still links without the runtime) every so often, and this invokes the managed
 * tick. No new threads, no ABI guesswork, and the injection happens on the thread
 * that owns the menu -- so there is no race with the menu being enumerated.
 *
 * Every 30 frames is about twice a second: imperceptible for a settings screen and
 * cheap enough not to matter.
 */
#define CV_TICK_EVERY 30

static MonoMethod *g_menu_tick;
static int g_menu_tick_looked;
static MonoAssembly *g_game_asm;

/* TOUCH RUNS EVERY FRAME, unlike the settings poll.
 *
 * CV_TICK_EVERY 30 is about twice a second -- fine for noticing that a settings menu has
 * appeared, useless for input, where a whole second of latency would make a swipe feel
 * broken. So touch gets its own invoke with no divider, on the same main-thread call site
 * and with the method handle cached so the per-frame cost is one mono_runtime_invoke of a
 * method that early-outs when nothing is touched. */
static MonoMethod *g_touch_tick;
static int g_touch_tick_looked;

static void
touch_tick (void)
{
	MonoObject *exc = NULL;
	void *args[1];

	if (g_touch_tick == NULL) {
		MonoAssembly *hook;
		MonoImage *img;
		MonoClass *klass;

		if (g_touch_tick_looked)
			return;
		g_touch_tick_looked = 1;
		hook = mono_domain_assembly_open (mono_domain_get (), "CelesteVitaContent");
		if (hook == NULL)
			return;
		img = mono_assembly_get_image (hook);
		klass = img ? mono_class_from_name (img, "CelesteVita", "TouchMenu") : NULL;
		g_touch_tick = klass
		    ? mono_class_get_method_from_name (klass, "Tick", 1) : NULL;
		if (g_touch_tick == NULL) {
			monovita_logf ("settings: CelesteVita.TouchMenu.Tick not found; touch "
			               "menu navigation is off");
			return;
		}
		monovita_logf ("settings: touch tick armed (every frame, on the main thread)");
	}
	if (g_game_asm == NULL)
		return;
	args[0] = mono_assembly_get_object (mono_domain_get (), g_game_asm);
	mono_runtime_invoke (g_touch_tick, NULL, args, &exc);
	if (exc != NULL) {
		static int said;

		if (!said) {
			said = 1;
			monovita_logf ("settings: TouchMenu.Tick threw; touch navigation is "
			               "disabled for this run (reported once)");
		}
		g_touch_tick = NULL;      /* stop calling it rather than throw every frame */
	}
}

void
vita_settings_set_game_assembly (MonoAssembly *asm_)
{
	g_game_asm = asm_;
}

void vita_settings_on_resume(void)
{
	static MonoMethod *resume;
	static int disabled;
	if (disabled || g_game_asm == NULL)
		return;
	if (resume == NULL) {
		MonoAssembly *hook = mono_domain_assembly_open(mono_domain_get(), "CelesteVitaContent");
		MonoClass *klass = hook ? mono_class_from_name(mono_assembly_get_image(hook),
			"CelesteVita", "VitaLifecycle") : NULL;
		resume = klass ? mono_class_get_method_from_name(klass, "OnResume", 1) : NULL;
		if (resume == NULL) {
			disabled = 1;
			monovita_logf("vita-lifecycle: managed resume handler unavailable");
			return;
		}
	}
	MonoObject *exception = NULL;
	void *args[] = { mono_assembly_get_object(mono_domain_get(), g_game_asm) };
	mono_runtime_invoke(resume, NULL, args, &exception);
	if (exception != NULL) {
		disabled = 1;
		monovita_logf("vita-lifecycle: managed resume handler failed; disabled");
	}
}

void
vita_settings_tick (void)
{
	static unsigned int frames;
	static int flag_setup_attempted;
	static int debris_setup_attempted;
	static int platform_setup_attempted;
	static int rider_setup_attempted;
	static int update_lists_setup_attempted;
	static int render_lists_setup_attempted;
	static int clutter_wave_setup_attempted;
	static int clutter_cull_setup_attempted;
	static int blackhole_mesh_setup_attempted;
	static int target_setup_attempted;
	static int barrier_setup_attempted;
	static int tentacle_setup_attempted;
	static int tentacle_mesh_setup_attempted;
	static int boss_starfield_math_setup_attempted;
	static int water_mesh_setup_attempted;
	static int crystal_debris_budget_setup_attempted;
	static int starfield_setup_attempted;
	static int collision_setup_attempted;
	static int camera_edges_setup_attempted;
	static int crystal_fillers_setup_attempted;
	static int static_clouds_setup_attempted;
	static int dialogue_voice_setup_attempted;
	static int lightning_setup_attempted;
	static int sine_setup_attempted;
	static int blackhole_setup_attempted;
	static int interval_setup_attempted;
	static int pathfinder_setup_attempted;
	MonoObject *exc = NULL;
	void *args[1];

	/* The flag verifier needs Engine.DeltaTime. Engine's static initializer
	 * reads GetEntryAssembly(), which is still null in the boot-time hooks. */
	if (!dialogue_voice_setup_attempted && g_game_asm != NULL) {
		extern void vita_dialogue_voice_install(MonoDomain *, MonoAssembly *, const char *);
		dialogue_voice_setup_attempted = 1;
		vita_dialogue_voice_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!camera_edges_setup_attempted && g_game_asm != NULL) {
		extern void vita_camera_edges_install(MonoDomain *, MonoAssembly *, const char *);
		camera_edges_setup_attempted = 1;
		vita_camera_edges_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!static_clouds_setup_attempted && g_game_asm != NULL) {
		extern void vita_static_clouds_install(MonoDomain *, MonoAssembly *, const char *);
		static_clouds_setup_attempted = 1;
		vita_static_clouds_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!crystal_fillers_setup_attempted && g_game_asm != NULL) {
		extern void vita_crystal_fillers_install(MonoDomain *, MonoAssembly *, const char *);
		crystal_fillers_setup_attempted = 1;
		vita_crystal_fillers_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!flag_setup_attempted && g_game_asm != NULL) {
		extern void vita_flag_fast_install(MonoDomain *, MonoAssembly *, const char *);
		flag_setup_attempted = 1;
		vita_flag_fast_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!target_setup_attempted && g_game_asm != NULL) {
		extern void vita_target_names_install(MonoDomain *, MonoAssembly *, const char *);
		target_setup_attempted = 1;
		vita_target_names_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!barrier_setup_attempted && g_game_asm != NULL) {
		extern void vita_barrier_cull_install(MonoDomain *, MonoAssembly *, const char *);
		barrier_setup_attempted = 1;
		vita_barrier_cull_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!tentacle_setup_attempted && g_game_asm != NULL) {
		extern void vita_tentacle_math_install(MonoDomain *, MonoAssembly *, const char *);
		tentacle_setup_attempted = 1;
		vita_tentacle_math_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!tentacle_mesh_setup_attempted && g_game_asm != NULL) {
		extern void vita_tentacle_mesh_install(MonoDomain *, MonoAssembly *, const char *);
		tentacle_mesh_setup_attempted = 1;
		vita_tentacle_mesh_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!boss_starfield_math_setup_attempted && g_game_asm != NULL) {
		extern void vita_boss_starfield_math_install(MonoDomain *, MonoAssembly *, const char *);
		boss_starfield_math_setup_attempted = 1;
		vita_boss_starfield_math_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!water_mesh_setup_attempted && g_game_asm != NULL) {
		extern void vita_water_mesh_install(MonoDomain *, MonoAssembly *, const char *);
		water_mesh_setup_attempted = 1;
		vita_water_mesh_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!crystal_debris_budget_setup_attempted && g_game_asm != NULL) {
		extern void vita_crystal_debris_budget_install(MonoDomain *, MonoAssembly *, const char *);
		crystal_debris_budget_setup_attempted = 1;
		vita_crystal_debris_budget_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!starfield_setup_attempted && g_game_asm != NULL) {
		extern void vita_starfield_pause_install(MonoDomain *, MonoAssembly *, const char *);
		starfield_setup_attempted = 1;
		vita_starfield_pause_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!collision_setup_attempted && g_game_asm != NULL) {
		extern void vita_collision_fast_install(MonoDomain *, MonoAssembly *, const char *);
		collision_setup_attempted = 1;
		vita_collision_fast_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!lightning_setup_attempted && g_game_asm != NULL) {
		extern void vita_lightning_edges_install(MonoDomain *, MonoAssembly *, const char *);
		lightning_setup_attempted = 1;
		vita_lightning_edges_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!sine_setup_attempted && g_game_asm != NULL) {
		extern void vita_sine_ease_install(MonoDomain *, const char *);
		sine_setup_attempted = 1;
		vita_sine_ease_install(mono_domain_get(), "CelesteVitaContent");
	}

	if (!blackhole_setup_attempted && g_game_asm != NULL) {
		extern void vita_blackhole_colors_install(MonoDomain *, MonoAssembly *, const char *);
		blackhole_setup_attempted = 1;
		vita_blackhole_colors_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!interval_setup_attempted && g_game_asm != NULL) {
		extern void vita_scene_intervals_install(MonoDomain *, MonoAssembly *, const char *);
		interval_setup_attempted = 1;
		vita_scene_intervals_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!pathfinder_setup_attempted && g_game_asm != NULL) {
		extern void vita_pathfinder_grid_install(MonoDomain *, MonoAssembly *, const char *);
		pathfinder_setup_attempted = 1;
		vita_pathfinder_grid_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!debris_setup_attempted && g_game_asm != NULL) {
		extern void vita_debris_pause_install(MonoDomain *, MonoAssembly *, const char *);
		debris_setup_attempted = 1;
		vita_debris_pause_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!platform_setup_attempted && g_game_asm != NULL) {
		extern void vita_platform_round_install(MonoDomain *, MonoAssembly *, const char *);
		platform_setup_attempted = 1;
		vita_platform_round_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!rider_setup_attempted && g_game_asm != NULL) {
		extern void vita_rider_list_install(MonoDomain *, MonoAssembly *, const char *);
		rider_setup_attempted = 1;
		vita_rider_list_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!update_lists_setup_attempted && g_game_asm != NULL) {
		extern void vita_update_lists_install(MonoDomain *, MonoAssembly *, const char *);
		update_lists_setup_attempted = 1;
		vita_update_lists_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	{
		static int tracker_types_setup_attempted;
		if (!tracker_types_setup_attempted && g_game_asm != NULL) {
			extern void vita_tracker_types_install(MonoDomain *, MonoAssembly *, const char *);
			tracker_types_setup_attempted = 1;
			vita_tracker_types_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
		}
	}
	{
		static int ignorecase_setup_attempted;
		if (!ignorecase_setup_attempted && g_game_asm != NULL) {
			extern void vita_ignorecase_lookups_install(MonoDomain *, MonoAssembly *, const char *);
			ignorecase_setup_attempted = 1;
			vita_ignorecase_lookups_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
		}
	}
	{
		static int compiled_render_setup_attempted;
		if (!compiled_render_setup_attempted && g_game_asm != NULL) {
			extern void vita_compiled_render_install(MonoDomain *, MonoAssembly *, const char *);
			compiled_render_setup_attempted = 1;
			vita_compiled_render_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
			{
				extern void vita_string_hooks_install(MonoDomain *, const char *);
				vita_string_hooks_install(mono_domain_get(), "CelesteVitaContent");
			}
		}
	}
	if (!render_lists_setup_attempted && g_game_asm != NULL) {
		extern void vita_render_lists_install(MonoDomain *, MonoAssembly *, const char *);
		render_lists_setup_attempted = 1;
		vita_render_lists_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!clutter_wave_setup_attempted && g_game_asm != NULL) {
		extern void vita_clutter_wave_install(MonoDomain *, MonoAssembly *, const char *);
		clutter_wave_setup_attempted = 1;
		vita_clutter_wave_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}
	if (!clutter_cull_setup_attempted && g_game_asm != NULL) {
		extern void vita_clutter_cull_install(MonoDomain *, MonoAssembly *, const char *);
		clutter_cull_setup_attempted = 1;
		vita_clutter_cull_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	if (!blackhole_mesh_setup_attempted && g_game_asm != NULL) {
		extern void vita_blackhole_mesh_install(MonoDomain *, MonoAssembly *, const char *);
		blackhole_mesh_setup_attempted = 1;
		vita_blackhole_mesh_install(mono_domain_get(), g_game_asm, "CelesteVitaContent");
	}

	touch_tick ();                    /* every frame: input cannot wait 30 */

	if ((++frames % CV_TICK_EVERY) != 0)
		return;
	if (g_menu_tick == NULL) {
		MonoAssembly *hook;
		MonoImage *img;
		MonoClass *klass;

		if (g_menu_tick_looked)
			return;
		g_menu_tick_looked = 1;
		hook = mono_domain_assembly_open (mono_domain_get (),
		                                 "CelesteVitaContent");
		if (hook == NULL)
			return;
		img = mono_assembly_get_image (hook);
		klass = img ? mono_class_from_name (img, "CelesteVita", "GraphicsMenu")
		            : NULL;
		g_menu_tick = klass
		    ? mono_class_get_method_from_name (klass, "Tick", 1) : NULL;
		if (g_menu_tick == NULL) {
			monovita_logf ("settings: CelesteVita.GraphicsMenu.Tick not found; "
			               "the in-game menu will not appear");
			return;
		}
		monovita_logf ("settings: managed menu tick armed (every %d frames, on "
		               "the main thread)", CV_TICK_EVERY);
	}
	if (g_game_asm == NULL)
		return;
	args[0] = mono_assembly_get_object (mono_domain_get (), g_game_asm);
	mono_runtime_invoke (g_menu_tick, NULL, args, &exc);
	if (exc != NULL) {
		/* Once: a per-frame exception log would be its own performance bug. */
		static int warned;
		if (!warned) {
			warned = 1;
			monovita_logf ("settings: the managed menu tick threw; menu disabled");
		}
		g_menu_tick = NULL;
	}
}


/* ------------------------------------------------- system button assignment --- */

/* Does this console use CIRCLE to confirm?
 *
 * The Vita has a system-wide setting for which face button means "enter", and it
 * is not cosmetic: a player who has set circle-confirm expects circle to confirm
 * in every application, and Celeste hardcodes Buttons.A (cross) for Confirm and
 * Buttons.B (circle) for Cancel. On such a console every menu is inverted.
 *
 * The setting lives in the system registry at /CONFIG/SYSTEM button_assign.
 *
 * THE RAW VALUE IS LOGGED because the mapping is asserted from documentation
 * rather than measured here: 0 is understood to mean circle-enter (the Japanese
 * convention) and 1 cross-enter. If a console with circle-confirm reports 1, this
 * has the sense backwards and the log is what shows it -- which beats a player
 * discovering it as inverted menus.
 *
 * Applies only to Confirm and Cancel. Jump and Dash are gameplay bindings and are
 * left exactly as Celeste sets them; swapping those would be a different and much
 * less welcome change. */
int
vita_settings_circle_confirm (void)
{
	static int loaded = 0;
	static int on = 0;

	if (!loaded) {
		int value = -1;
		int rc;

		loaded = 1;
		rc = sceRegMgrGetKeyInt ("/CONFIG/SYSTEM", "button_assign", &value);
		if (rc < 0) {
			monovita_logf ("settings: could not read button_assign (0x%08X); "
			               "leaving Celeste's cross-confirm default", (unsigned) rc);
		} else {
			on = (value == 0) ? 1 : 0;
			monovita_logf ("settings: system button_assign = %d -> %s confirms "
			               "(0 is understood to mean circle; if this console "
			               "confirms with circle and reports 1, the sense is "
			               "inverted here)",
			               value, on ? "CIRCLE" : "cross");
		}
	}
	return on;
}
