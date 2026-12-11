/* mixer.h -- voice mixer on sceAudioOut.
 *
 * One pthread owns a 48 kHz stereo S16 sceAudioOut port and mixes up to
 * FV_MAX_VOICES streaming Vorbis voices into it.  Per-voice volume, pitch, pan,
 * pause, loop and stop are supported.  There is no DSP graph: see
 * docs/fmod-abi.md section 5 for what that costs.
 *
 * Threading contract:
 *   - the game thread only ever writes scalar voice parameters and flags;
 *   - voice publication is a single store of `state` after the voice is fully
 *     built, and reclamation is deferred to the mixer thread, so no lock is held
 *     across a mix block and setVolume() never blocks on the audio period.
 */
#ifndef FMODVITA_MIXER_H
#define FMODVITA_MIXER_H

#include "fmod.h"
#include "fsb5.h"

#define FV_MIX_RATE     48000
#define FV_MIX_CHANNELS 2
/* Frames per sceAudioOutOutput; multiple of 64.
 *
 * 2048 WAS TRIED AND IS WORSE ON EVERY AXIS. The reasoning was that at 1024 frames the
 * deadline is 21.3 ms while the mixer's own compute measured 12-17 ms of it (56-80%
 * utilisation), and that doubling the grain would double compute and deadline together
 * -- leaving utilisation unchanged but growing absolute slack from ~8 ms to ~17 ms.
 *
 * Hardware disagreed with every part of that:
 *
 *   |                  | grain 1024        | grain 2048          |
 *   |------------------|-------------------|---------------------|
 *   | compute          | 12-17 ms of 21    | 32-44 ms of 42      |
 *   | utilisation      | 57-80%            | **76-105%**         |
 *   | stream reads/s   | 3-6               | **178-224**         |
 *   | read time/s      | 6-8 ms            | **355-456 ms**      |
 *   | worst late block | 33-37 ms          | **65-84 ms**        |
 *
 * Compute did not scale linearly, and the decoder's 8 KiB read cache stopped being
 * effective: twice the compressed data per iteration against the same cache, and
 * 24 voices each wanting 8 KiB in a partition with a few MiB free, so some allocations
 * fall back to direct reads. The read count landing at almost exactly twice the
 * pre-cache rate is the signature of that.
 *
 * NOTE ON WHAT ALSO DOES NOT WORK: raising OUT_BUFFERS buys no slack.
 * sceAudioOutOutput blocks until the previously submitted buffer has drained, so the
 * hardware holds one or two grains regardless of how many userspace buffers rotate;
 * the extras only stop a refill landing on audio still in flight.
 *
 * The fix is not a constant. Decode has to be decoupled from output -- a decoder
 * thread filling a ring buffer well ahead, with the output thread doing nothing but
 * copying -- so the ~20 ms preemptions measured on the output thread are absorbed
 * instead of heard. */
#define FV_MIX_GRAIN    1024
#define FV_MAX_VOICES   24

typedef unsigned int FV_Voice;      /* 0 == invalid */

typedef enum FV_VoiceState {
    FV_VOICE_FREE = 0,
    FV_VOICE_PLAYING,
    FV_VOICE_PAUSED,
    FV_VOICE_STOPPING,              /* short fade-out, then FINISHED */
    FV_VOICE_FINISHED
} FV_VoiceState;

FMOD_RESULT fv_mixer_init(void);
void        fv_mixer_shutdown(void);
int         fv_mixer_running(void);

/* Takes ownership of `dec` on success (including on a later stop/finish). */
FV_Voice    fv_mixer_start(FSB5_Decoder *dec, int loop, float volume,
                           float pitch, float panL, float panR);
void        fv_mixer_set_gain(FV_Voice v, float volume, float panL, float panR);
void        fv_mixer_set_pitch(FV_Voice v, float pitch);
void        fv_mixer_set_paused(FV_Voice v, int paused);
void        fv_mixer_stop(FV_Voice v, int allowFadeOut);
FV_VoiceState fv_mixer_state(FV_Voice v);
/* Releases the handle; the mixer thread closes the decoder when it is safe. */
void        fv_mixer_release(FV_Voice v);
int         fv_mixer_active_count(void);

#endif /* FMODVITA_MIXER_H */
