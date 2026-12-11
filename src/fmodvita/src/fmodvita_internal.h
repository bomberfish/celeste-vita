/* fmodvita_internal.h -- shared internals.  Not part of the published ABI. */
#ifndef FMODVITA_INTERNAL_H
#define FMODVITA_INTERNAL_H

#include <stddef.h>
#include "fmod.h"
#include "fmod_studio.h"

/* ---- diagnostics -------------------------------------------------------- */
/* Deliberately loud: this port has no debugger and a silent wrong answer in
 * the audio path is very hard to find from the outside. */
void fv_logv(const char *fmt, ...);
#define FV_LOG(...) fv_logv(__VA_ARGS__)

/* Sink for the above. Set once, before FMOD_Studio_System_Create, by whoever
 * owns the log; until then, and in the host test harnesses, output goes to
 * stderr. Declared in fmodvita_log.h too, which is the copy the launcher
 * includes -- this layer publishes only the FMOD ABI otherwise. */
#include "fmodvita_log.h" 

/* ---- file I/O ----------------------------------------------------------- */
/* Thin wrappers so the rest of the code does not care that the Vita has no
 * mmap and that pread() is not declared by the SDK's unistd.h. */
int  fv_open_ro(const char *path);
void fv_close(int fd);
/* Positioned read implemented as lseek+read; callers must not share an fd
 * across threads (each streaming decoder owns its own). */
int  fv_pread(int fd, void *buf, unsigned int len, unsigned int off);
long fv_size(int fd);

/* ---- small helpers ------------------------------------------------------ */
int  fv_stricmp(const char *a, const char *b);
unsigned int fv_rand(void);

/* ---- Vorbis setup sidecar (vorbis_setup.c) ------------------------------ */
/* Loads <dir of bankPath>/fmod_vorbis_setup.bin into the fsb5.c registry.
 * Idempotent while the registry stays populated; if the registry has been freed
 * (System_Release) it loads again, so audio survives an Audio.Unload/Audio.Init
 * cycle.  See docs/fmod-abi.md 6.5. */
FMOD_RESULT fv_load_vorbis_setup_sidecar(const char *bankPath);
/* Loads one explicit FVVS file; no guard at all. */
FMOD_RESULT fv_load_vorbis_setup_file(const char *path);
/* Clears the "this sidecar path already failed" memo.  Must be called wherever
 * fsb5_registry_free() is called. */
void        fv_vorbis_setup_forget(void);

#endif /* FMODVITA_INTERNAL_H */
