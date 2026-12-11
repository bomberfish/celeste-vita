/* fmodvita_log.h -- where the audio layer's diagnostics go.
 *
 * The only part of fmodvita that is not the FMOD ABI. It exists because the
 * console has no terminal behind stderr and vitasdk's write(2) cannot be
 * replaced, so the layer's default output is discarded on the device: the
 * launcher points this at its own log instead, the same way it does for FNA3D.
 *
 * Call it before FMOD_Studio_System_Create. Passing NULL restores stderr.
 */
#ifndef FMODVITA_LOG_H
#define FMODVITA_LOG_H

#ifdef __cplusplus
extern "C" {
#endif

/* One formatted line, no trailing newline. */
typedef void (*fv_log_fn) (const char *line);

void fv_set_log (fv_log_fn fn);

#ifdef __cplusplus
}
#endif

/* Stop the mixer thread and release the audio port.
 *
 * Normally reached through FMOD_Studio_System_Release, which the game calls on a
 * clean shutdown. This is the other door: a process that exits any other way --
 * an abort, a fatal, sceKernelExitProcess -- never runs that, and the CRT then
 * frees the C heap while the mixer thread is still decoding out of it. Two
 * consecutive coredumps caught exactly that (sceKernelFreeMemBlock via
 * _free_vita_heap on one thread, vorbis_book_decodevv_add on another), which is a
 * use-after-free and, just as costly, destroys the evidence: a dump taken during
 * teardown says nothing about why the process decided to exit.
 *
 * Idempotent and safe to call when audio never started. */
void fmodvita_stop_audio (void);

#endif /* FMODVITA_LOG_H */
