/* Choosing between the official FMOD module and the port's own fallback.
 *
 * WHY A RUNTIME CHOICE AND NOT A BUILD-TIME ONE. The official modules
 * (libfmodstudio.suprx and its two dependencies) are proprietary and
 * user-supplied, exactly like the game's content -- the port must run whether or
 * not the player has them. So the same binary carries both implementations:
 *
 *   FMOD_Studio_System_Create            src/fmodvita, always present
 *   fmodreal_FMOD_Studio_System_Create   the official module, weak import by NID
 *
 * A Vita import resolves by NID rather than by name, so the real module's stubs can
 * be given any C label; prefixing them is what lets both live in one link without
 * duplicate symbols. See tools/build-fmod-stub.sh.
 *
 * Celeste reaches FMOD through P/Invoke, so the decision belongs in the P/Invoke
 * resolver: one lookup, no per-function wrappers, and no attempt to patch a const
 * table at runtime.
 */

#ifndef VITA_FMOD_DISPATCH_H
#define VITA_FMOD_DISPATCH_H

#include <stdint.h>

typedef struct {
	const char *name;   /* the managed EntryPoint name, e.g. FMOD_Studio_System_Create */
	void       *addr;   /* the official module's implementation, or NULL if absent */
} monovita_fmod_entry_t;

extern const monovita_fmod_entry_t g_fmod_official[];
extern const unsigned int          g_fmod_official_count;

/* Is the official module loaded and usable?
 *
 * Decided once, and deliberately NOT by asking whether the .suprx files exist on
 * the card: a file being present says nothing about whether the module loaded and
 * its imports resolved. The test is whether a representative weak import actually
 * has an address. */
int   vita_fmod_official_active (void);

/* Names an FMOD_RESULT. Generated from src/fmodvita/include/fmod.h -- a hand-written
 * table was once off by one and turned two benign results into an apparent float-ABI
 * bug, so never retype it. Defined in vita_fmod_trace.c. */
const char *vita_fmod_result_name (int r);

/* One-shot ATRAC9 container probe. Loads a bare FSB5 through the core API so a broken
 * bank yields an FMOD_RESULT instead of silence. No-op unless the probe file exists. */
void  vita_fmod_at9_probe (void *core);
void  vita_fmod_at9_debug_init (void);
void  vita_fmod_at9_probe_watch (void *chan);
void  vita_fmod_at9_probe_tick (void);

/* The official implementation of `name`, or NULL to use the fallback. */
void *vita_fmod_official_lookup (const char *name);

/* Pool usage for the status heartbeat: current and peak against the pool ceiling,
 * all in KiB. Returns 0 when there is nothing to report. */
int vita_fmod_official_mem (unsigned int *cur_k, unsigned int *max_k,
                            unsigned int *pool_k);

/* Return-code tracing (vita_fmod_trace.c), gated on
 * ux0:data/Celeste/fmod-trace.txt. Returns a wrapper around the official entry point
 * for a small set of playback-critical names, or NULL. */
void *vita_fmod_trace_lookup (const char *name);
int vita_fmod_trace_enabled (void);

/* Sample-data residency (vita_fmod_samples.c). Called from the policy wrapper around
 * FMOD_Studio_System_Update: preloads the frequently-played events during the load
 * screen, then keeps the pool below its high watermark by unloading idle events --
 * the reclaim Celeste's own Audio.ReleaseUnusedDescriptions would do if anything
 * ever called it. */
void vita_fmod_samples_tick (void *system);

void vita_fmod_trace_update (void *system);

#endif /* VITA_FMOD_DISPATCH_H */
