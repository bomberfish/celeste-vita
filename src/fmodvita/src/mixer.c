/* mixer.c -- see mixer.h */

#include <psp2/io/fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#include <psp2/audioout.h>
#include <psp2/kernel/threadmgr.h>

#include "mixer.h"
#include "fmodvita_log.h"
#include "fmodvita_internal.h"

#define SRC_BUF_FRAMES 4096
#define FADE_FRAMES    (FV_MIX_RATE / 50)     /* 20 ms ALLOWFADEOUT ramp */

/* sceAudioOutOutput is documented (psp2/audioout.h) as blocking until the
 * PREVIOUSLY submitted buffer has drained -- so when it returns, the hardware is
 * still reading the buffer we just handed it.  Writing the next block into that
 * same memory corrupts audio that has not been played yet.  Rotate through
 * several buffers instead, so the one being refilled is never the one in flight.
 * Three rather than two costs 4 KB and tolerates the scheduler running us early
 * on the first block, when there is nothing queued to block on. */
/* Ring depth. Deep enough to absorb a preemption of the OUTPUT thread, which is what
 * the deadline misses turned out to be: the mixer's compute measured 12-17 ms of a
 * 21.3 ms grain (57-80%), and a late iteration was 33-37 ms with only 13 ms of compute
 * -- so ~20 ms of simply not running. Six grains is ~128 ms of decoded audio queued
 * ahead, which swallows that.
 *
 * Raising this was useless while ONE thread did decode, mix and output: the loop was
 * paced by sceAudioOutOutput blocking, so it could never run ahead no matter how many
 * buffers existed. It only becomes slack once a separate thread does the submitting,
 * which is what mix_thread/out_thread now are. */
#define OUT_BUFFERS 6

typedef struct Voice {
    /* --- owned by the mixer thread once state != FV_VOICE_FREE ----------- */
    FSB5_Decoder *dec;
    float        *src;             /* interleaved source frames             */
    unsigned int  srcChannels;
    unsigned int  srcRate;
    int           srcFrames;       /* valid frames in src                   */
    int           srcPos;          /* consumed frames                       */
    unsigned int  frac;            /* 16.16 fraction into src[srcPos]       */
    int           endOfStream;
    int           fadeLeft;

    /* --- plain scalars, written by the game thread ----------------------- */
    volatile int   state;          /* FV_VoiceState                          */
    volatile int   loop;
    volatile int   wantFree;
    volatile int   wantStop;       /* 1 = immediate, 2 = fade out            */
    volatile float volume, panL, panR, pitch;

    volatile unsigned int gen;     /* bumped on every reclaim                */
} Voice;

/* Log the healthy once-a-second mixer line? Off by default: see the call site. */
static int g_logSteady = -1;

static void fv_log_steady_init(void)
{
	SceUID fd;

	if (g_logSteady >= 0)
		return;
	fd = sceIoOpen("ux0:data/Celeste/fv-log-audio.txt", SCE_O_RDONLY, 0777);
	if (fd >= 0) {
		sceIoClose(fd);
		g_logSteady = 1;
	} else {
		g_logSteady = 0;
	}
}

static Voice        g_voice[FV_MAX_VOICES];
static SceUID       g_thread = -1;
static pthread_mutex_t g_allocLock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_run;
static int          g_port = -1;
static short       *g_out[OUT_BUFFERS];
/* Single-producer / single-consumer ring over g_out.
 *
 * mix_thread produces at g_ringHead, out_thread consumes at g_ringTail; both only ever
 * increase, and the difference is the number of filled grains. One writer per index
 * means no lock is needed -- only that each index is written by exactly one thread and
 * read by the other, which is why they are separate words rather than a count. */
static volatile unsigned int g_ringHead;
static volatile unsigned int g_ringTail;
static SceUID      g_outThread = -1;
static unsigned int g_outIdx;         /* mixer thread only */

/* Reporting window, mixer thread only. See the FV_LOG in mix_thread. */
static unsigned int g_blocks;
static unsigned int g_underruns;    /* voice ran dry mid-block, this window */
static int          g_peakWindow;
static unsigned int g_voicesWindow;
static unsigned int g_lastVoices;
static unsigned int g_clipped;
static unsigned int g_compressed;
/* Output-deadline misses: iterations that took more than 1.5 grains. */
/* Loudest single-voice contribution seen this window, before summing.
 *
 * WHY THIS EXISTS. The mix reaches 1.60 of full scale and the cause is genuinely
 * undiagnosed. Two guesses were made and both were wrong: that the port was not
 * applying a master/bus volume (buses and VCAs are implemented, and `route_gain`
 * walks them), and that a constant-power pan law was missing (the pan law
 * deliberately never boosts above 2-D). Celeste's own defaults are MusicVolume 10
 * and SFXVolume 10 of 10, i.e. VCA volume 1.0, so `route 1.000` is correct.
 *
 * That leaves exactly two possibilities, and one number separates them: if a single
 * voice's own contribution exceeds 1.0, something upstream of the mix is too hot
 * (decode gain, or an event volume not applied). If every voice stays under 1.0 and
 * only the SUM exceeds it, this is ordinary mixing headroom and the limiter is the
 * right answer rather than a workaround. */
static float        g_voicePeak;
/* Compute time inside one iteration, against that iteration's wall time.
 *
 * WHY. With the decoder's read cache in place, card I/O fell from 88-96 reads and
 * 45-64 ms per second to 3-6 reads and 6-8 ms, and the missed deadlines barely moved
 * (36-39 ms -> 32-34 ms against a 21.3 ms grain). So reads were a real cost but not
 * the cause, and the two remaining explanations need opposite fixes:
 *
 *   compute ~= wall   -> the mixer genuinely cannot decode and mix a grain in time
 *                        (Vorbis on a 444 MHz A9); the fix is decoding ahead on
 *                        another thread.
 *   compute << wall   -> the mixer is ready but not running; the fix is scheduling,
 *                        not throughput.
 *
 * Guessing between those is how this session produced eight wrong hypotheses. */
static uint64_t     g_computeStartUs;
static uint64_t     g_computeUs;
static uint64_t     g_worstComputeUs;
static unsigned int g_lateBlocks;
static uint64_t     g_worstLateUs;
static uint64_t     g_lastLoopUs;

/* Where the limiter starts working. Below this, samples are untouched, so normal
 * material keeps its level; above it, peaks bend toward 1.0 instead of hitting a
 * wall. 0.75 leaves the measured 1.60 excursion landing at ~0.94. */
#define FV_SOFT_KNEE 0.75f
static float        g_excursion;   /* worst |sample| seen before the clamp */
static float       *g_acc;

/* ------------------------------------------------------------------------- */

static FV_Voice pack(unsigned int idx, unsigned int gen)
{
    return ((gen & 0x00FFFFFFu) << 8) | ((idx + 1u) & 0xFFu);
}

static Voice *unpack(FV_Voice h)
{
    unsigned int idx, gen;
    if (h == 0) return NULL;
    idx = (h & 0xFFu);
    if (idx == 0 || idx > FV_MAX_VOICES) return NULL;
    idx--;
    gen = (h >> 8) & 0x00FFFFFFu;
    if (g_voice[idx].gen != gen) return NULL;
    return &g_voice[idx];
}

static void voice_reset(Voice *v)
{
    if (v->dec) fsb5_decoder_close(v->dec);
    free(v->src);
    v->dec = NULL;
    v->src = NULL;
    v->srcFrames = v->srcPos = 0;
    v->frac = 0;
    v->endOfStream = 0;
    v->fadeLeft = 0;
    v->wantStop = 0;
    v->wantFree = 0;
    v->loop = 0;
    v->gen = (v->gen + 1u) & 0x00FFFFFFu;
    __sync_synchronize();
    v->state = FV_VOICE_FREE;
}

/* Refill so that at least 2 frames are available from srcPos. */
static int voice_fill(Voice *v)
{
    int remain = v->srcFrames - v->srcPos;
    if (remain >= 2) return 1;
    if (remain > 0 && v->srcPos > 0)
        memmove(v->src, v->src + (size_t)v->srcPos * v->srcChannels,
                (size_t)remain * v->srcChannels * sizeof(float));
    else if (remain <= 0)
        remain = 0;
    v->srcPos = 0;
    v->srcFrames = remain;

    while (v->srcFrames < SRC_BUF_FRAMES) {
        int want = SRC_BUF_FRAMES - v->srcFrames;
        int got = fsb5_decoder_read(v->dec,
                                    v->src + (size_t)v->srcFrames * v->srcChannels, want);
        if (got < 0) { v->endOfStream = 1; break; }
        if (got == 0) {
            if (v->loop && fsb5_decoder_rewind(v->dec) == FMOD_OK) {
                int again = fsb5_decoder_read(v->dec,
                        v->src + (size_t)v->srcFrames * v->srcChannels, want);
                if (again > 0) { v->srcFrames += again; continue; }
            }
            v->endOfStream = 1;
            break;
        }
        v->srcFrames += got;
    }
    return (v->srcFrames - v->srcPos) >= 2 || (v->srcFrames - v->srcPos) > 0;
}

/* Accumulates `frames` stereo frames into acc.  Returns 0 when the voice ended. */
static int voice_render(Voice *v, float *acc, int frames)
{
    unsigned int step;
    float vol = v->volume, pl = v->panL, pr = v->panR;
    int i;
    float ratio = (float)v->srcRate / (float)FV_MIX_RATE * v->pitch;

    if (ratio < 0.01f) ratio = 0.01f;
    if (ratio > 16.0f) ratio = 16.0f;
    step = (unsigned int)(ratio * 65536.0f + 0.5f);
    if (step == 0) step = 1;

    for (i = 0; i < frames; i++) {
        const float *a, *b;
        float t, l, r, g = vol;

        if (v->srcFrames - v->srcPos < 2) {
            if (!voice_fill(v) && v->endOfStream) return 0;
            if (v->srcFrames - v->srcPos < 2) {
                if (v->endOfStream) return 0;
                /* Underrun: the decoder could not keep ahead of playback, so the
                 * rest of this block stays silent. That is audible as a gap, and
                 * it used to be invisible -- "the audio is breaking up really
                 * badly" was reported with nothing in the log to confirm or deny
                 * it. Count it so the per-second line can say so. */
                g_underruns++;
                break;
            }
        }
        a = v->src + (size_t)v->srcPos * v->srcChannels;
        b = a + v->srcChannels;
        t = (float)v->frac * (1.0f / 65536.0f);

        if (v->srcChannels >= 2) {
            l = a[0] + (b[0] - a[0]) * t;
            r = a[1] + (b[1] - a[1]) * t;
        } else {
            l = r = a[0] + (b[0] - a[0]) * t;
        }

        if (v->fadeLeft > 0) {
            g *= (float)v->fadeLeft / (float)FADE_FRAMES;
            if (--v->fadeLeft == 0) {
                {
                    float cl = l * g * pl, cr = r * g * pr;
                    float m = cl < 0.0f ? -cl : cl;
                    float m2 = cr < 0.0f ? -cr : cr;
                    if (m2 > m) m = m2;
                    if (m > g_voicePeak) g_voicePeak = m;
                    acc[i * 2 + 0] += cl;
                    acc[i * 2 + 1] += cr;
                }
                return 0;
            }
        }
        {
            float cl = l * g * pl, cr = r * g * pr;
            float m = cl < 0.0f ? -cl : cl;
            float m2 = cr < 0.0f ? -cr : cr;
            if (m2 > m) m = m2;
            if (m > g_voicePeak) g_voicePeak = m;
            acc[i * 2 + 0] += cl;
            acc[i * 2 + 1] += cr;
        }

        {
            unsigned int f = v->frac + step;
            v->srcPos += (int)(f >> 16);
            v->frac = f & 0xFFFFu;
        }
    }
    return 1;
}

/* Submits already-mixed grains. Does nothing else, so it is cheap enough to hit a
 * 21.3 ms deadline even when the scheduler is unkind -- which is the whole point of
 * splitting it out of mix_thread. */
static volatile int g_helpers_audio_run = 1;

/* Ring-empty events: the only honest starvation metric once decode and output are
 * separate threads.
 *
 * The pre-existing late-block counter times mix_thread's loop, and after the split that
 * loop is paced by its own polling wait rather than by sceAudioOutOutput -- so it no
 * longer says anything about whether the hardware ran dry, even though its log line
 * still claimed to. That is the same mistake as g_underruns counting voice starvation
 * instead of output starvation, made again by moving the code the counter watched.
 *
 * What matters now is whether out_thread ever wants a grain and finds none. */
static unsigned int g_ringEmpty;
static unsigned int g_ringMinFill = OUT_BUFFERS;

static int out_thread(SceSize args, void *argp)
{
    (void) args; (void) argp;

    while (g_helpers_audio_run) {
        unsigned int fill = g_ringHead - g_ringTail;

        if (fill < g_ringMinFill) g_ringMinFill = fill;
        if (g_ringHead == g_ringTail) {
            g_ringEmpty += 1;
            sceKernelDelayThread (1000);            /* nothing ready yet */
            continue;
        }
        /* Blocks until the previously submitted buffer has drained. */
        sceAudioOutOutput (g_port, g_out[g_ringTail % OUT_BUFFERS]);
        g_ringTail += 1;
    }
    return 0;
}

/* A Vita thread, not a pthread, so its priority can be set.
 *
 * Audio underran badly whenever the loader saturated the CPU -- "the audio is
 * breaking up really badly" during map decode, with the game at ~10 fps. Nothing
 * in this port had ever set a thread priority: the mixer took pthread defaults,
 * which is the same band Mono's threads run in, so a busy loader competes with
 * the one thread that has a hard realtime deadline. sceAudioOutOutput blocks
 * until the previous grain is consumed, so missing that window is an audible gap,
 * not a dropped frame.
 *
 * 0x40 matches what the launcher already uses for its own threads and is above
 * the pthread default the runtime's threads get. pthread_create cannot express
 * this, hence the conversion. */
static int mix_thread(SceSize args, void *argp)
{
    (void)args; (void)argp;
    while (g_run) {
        int i, n;
        unsigned int live = 0u;
        g_computeStartUs = (uint64_t) sceKernelGetSystemTimeWide ();
        memset(g_acc, 0, (size_t)FV_MIX_GRAIN * 2u * sizeof(float));

        for (i = 0; i < FV_MAX_VOICES; i++) {
            Voice *v = &g_voice[i];
            int st = v->state;

            if (st == FV_VOICE_FREE) continue;

            if (v->wantStop) {
                if (v->wantStop == 1) {
                    v->fadeLeft = 0;
                    v->state = FV_VOICE_FINISHED;
                } else if (st != FV_VOICE_STOPPING) {
                    v->fadeLeft = FADE_FRAMES;
                    v->state = FV_VOICE_STOPPING;
                }
                v->wantStop = 0;
                st = v->state;
            }

            if (st == FV_VOICE_FINISHED) {
                if (v->wantFree) voice_reset(v);
                continue;
            }
            if (st == FV_VOICE_PAUSED) continue;

            if (!voice_render(v, g_acc, FV_MIX_GRAIN)) {
                v->state = FV_VOICE_FINISHED;
                if (v->wantFree) voice_reset(v);
            } else {
                live += 1u;
            }
        }

        {
            short *out = g_out[g_ringHead % OUT_BUFFERS];
            int peak = 0;
            for (n = 0; n < FV_MIX_GRAIN * 2; n++) {
                float s = g_acc[n];
                int q;
                /* Count what the clamp had to take off, not just that it fired:
                 * a single sample at 1.0 is a loud note, and thousands of them
                 * is audible distortion. Measured before the clamp, so the true
                 * excursion is visible rather than the clipped value. */
                /* Track how far past unity the mix actually went, not only that
                 * it did. The count alone cannot distinguish a mix that needs a
                 * few percent of headroom from one that is wildly too hot, and
                 * that difference decides whether a small trim is the answer or
                 * whether something upstream is wrong. Recorded before the clamp,
                 * as a percentage over full scale. */
                float mag = s < 0.0f ? -s : s;
                if (mag > g_excursion) g_excursion = mag;
                /* SOFT KNEE INSTEAD OF A HARD CLAMP.
                 *
                 * MEASURED REASON. A player reported audible crackling that was
                 * present even on a screen running at a solid 60 fps -- so not a
                 * timing problem. The mixer's own accounting said why: zero
                 * underruns, but **18 windows reporting clipping, up to 1618
                 * samples at once, and excursion reaching 60% over full scale**.
                 * The crackle is this clamp shattering peaks.
                 *
                 * A flat gain trim is the wrong answer at that excursion: taming
                 * 1.60 by attenuation costs about 4 dB across everything,
                 * including the quiet parts that were never a problem. So peaks
                 * above the knee are compressed along a curve that approaches 1.0
                 * asymptotically and never reaches it, while anything below the
                 * knee passes through untouched. One divide, and only for samples
                 * that are actually loud.
                 *
                 * THIS TREATS A SYMPTOM. Two voices at `gain 1.000` summing to 1.6
                 * suggests the port is not applying a master/bus volume that real
                 * FMOD would (Celeste has music and sfx volume settings). That is
                 * the actual bug; this stops it sounding broken meanwhile. */
                if (mag > FV_SOFT_KNEE) {
                    float over = mag - FV_SOFT_KNEE;
                    float room = 1.0f - FV_SOFT_KNEE;
                    float comp = FV_SOFT_KNEE + room * (over / (over + room));
                    s = (s < 0.0f) ? -comp : comp;
                    g_compressed += 1u;
                }
                if (s > 1.0f) { s = 1.0f; g_clipped += 1u; }
                else if (s < -1.0f) { s = -1.0f; g_clipped += 1u; }
                q = (int)(s * 32767.0f);
                out[n] = (short)q;
                if (q > peak) peak = q;
                else if (-q > peak) peak = -q;
            }

            /* What actually reached the port, once a second.
             *
             * Audio is the one subsystem no screenshot can check, and "no errors
             * in the log" is not the same as "sound came out" -- a mixer that
             * renders silence perfectly reports nothing wrong. So say what left
             * here: how many voices were live and the peak sample of the block
             * submitted. A nonzero peak is the evidence that non-silent PCM is
             * being handed to sceAudioOut; voices>0 with peak 0 would mean the
             * voices are rendering silence, which is a different bug from having
             * no voices at all.
             *
             * Counted in blocks, not by a clock: this thread's period IS the
             * audio clock, so at 48 kHz with a 1024-frame grain that is 46.9
             * blocks a second and needs no timer. */
            g_blocks += 1u;
            if (g_peakWindow < peak) g_peakWindow = peak;
            if (g_voicesWindow < live) g_voicesWindow = live;
            if (g_blocks >= FV_MIX_RATE / FV_MIX_GRAIN) {
                fv_log_steady_init();
                /* Silence is the steady state in menus, so only speak when
                 * something is playing or when that has just changed -- an
                 * idle mixer must not fill the log. */
                if (g_voicesWindow != 0 || g_lastVoices != 0) {
                    if (g_lateBlocks != 0) {
                        uint64_t rdTot = 0, rdWorst = 0;
                        unsigned int rdN = 0;
                        extern void fsb5_take_read_stats (uint64_t *, uint64_t *,
                                                          unsigned int *);
                        fsb5_take_read_stats (&rdTot, &rdWorst, &rdN);
                        FV_LOG("mixer: %u voice(s), %u LATE BLOCK(S) over the last "
                               "second, worst %ums against a %ums grain -- the "
                               "mix loop slow; ring empty %u time(s), min fill %u/%u; "
                               "compute worst %ums of a %ums grain; "
                               "stream reads %ums total over %u read(s), worst "
                               "single %ums",
                               g_voicesWindow, g_lateBlocks,
                               (unsigned) (g_worstLateUs / 1000u),
                               (unsigned) (FV_MIX_GRAIN * 1000u / FV_MIX_RATE),
                               g_ringEmpty, g_ringMinFill,
                               (unsigned) OUT_BUFFERS,
                               (unsigned) (g_worstComputeUs / 1000u),
                               (unsigned) (FV_MIX_GRAIN * 1000u / FV_MIX_RATE),
                               (unsigned) (rdTot / 1000u), rdN,
                               (unsigned) (rdWorst / 1000u));
                    }
                    else if (g_clipped != 0)
                        FV_LOG("mixer: %u voice(s), peak %d/32767, %u sample(s) "
                               "clipped, %u limited, worst %d%% over full scale, "
                               "loudest single voice %d%% of full scale, "
                               "over the last second",
                               g_voicesWindow, g_peakWindow, g_clipped,
                               g_compressed,
                               (int) ((g_excursion - 1.0f) * 100.0f + 0.5f),
                               (int) (g_voicePeak * 100.0f + 0.5f));
                    else if (g_compressed != 0)
                        FV_LOG("mixer: %u voice(s), peak %d/32767, %u sample(s) "
                               "limited (no hard clipping), worst %d%% over full "
                               "scale, over the last second",
                               g_voicesWindow, g_peakWindow, g_compressed,
                               (int) ((g_excursion - 1.0f) * 100.0f + 0.5f));
                    else if (g_underruns != 0)
                        FV_LOG("mixer: %u voice(s), peak %d/32767, %u UNDERRUN(S) "
                               "over the last second -- a voice ran dry mid-block "
                               "and the rest was silence",
                               g_voicesWindow, g_peakWindow, g_underruns);
                    else if (g_logSteady)
                        /* The healthy case, once a second, forever.
                         *
                         * Clipping and underruns above are real events worth a line
                         * each. This one reports that nothing happened, and it is a
                         * memory-card write on a one-second cadence -- which is a
                         * one-second cadence of stutter, reported from actual play.
                         * Behind fv-log-audio.txt now. */
                        FV_LOG("mixer: %u voice(s), peak %d/32767 over the last "
                               "second", g_voicesWindow, g_peakWindow);
                }
                g_lastVoices = g_voicesWindow;
                g_blocks = 0u;
                g_peakWindow = 0;
                g_voicesWindow = 0u;
                g_clipped = 0u;
                g_compressed = 0u;
                g_lateBlocks = 0u;
                g_worstLateUs = 0u;
                g_computeUs = 0u;
                g_worstComputeUs = 0u;
                g_ringEmpty = 0u;
                g_ringMinFill = OUT_BUFFERS;
                g_underruns = 0u;
                g_excursion = 0.0f;
                g_voicePeak = 0.0f;
            }

            /* DID WE MISS THE OUTPUT DEADLINE?
             *
             * WHY THIS COUNTER HAD TO BE ADDED. The mixer reported **zero
             * underruns** for an entire session in which a player was plainly
             * hearing audio skip -- worse while moving, worst on a busy screen.
             * g_underruns counts a *voice* running out of source data. It says
             * nothing about the *output* missing its deadline, which is the
             * failure that is actually audible, so the honest reading of "0
             * underruns" was "this was never measured".
             *
             * That is the fourth counter in this port to read zero or wrong
             * because it measured the wrong thing (profUploadUs incremented by
             * nothing, the profile report billed to its own subject, the
             * code-write waiter count drifting negative). A counter reading zero
             * is not a measurement.
             *
             * In steady state each iteration is paced to exactly one grain by the
             * blocking output call below, so an iteration taking substantially
             * longer than a grain means the hardware ran dry in between. */
            {
                uint64_t cUs = (uint64_t) sceKernelGetSystemTimeWide ()
                               - g_computeStartUs;
                g_computeUs += cUs;
                if (cUs > g_worstComputeUs) g_worstComputeUs = cUs;
            }

            {
                uint64_t nowUs = (uint64_t) sceKernelGetSystemTimeWide();
                if (g_lastLoopUs != 0) {
                    uint64_t elapsed = nowUs - g_lastLoopUs;
                    /* One grain, in microseconds, plus half again as slack. */
                    const uint64_t grainUs =
                        (uint64_t) FV_MIX_GRAIN * 1000000u / FV_MIX_RATE;
                    if (elapsed > grainUs + grainUs / 2u) {
                        g_lateBlocks += 1u;
                        if (elapsed > g_worstLateUs) {
                            g_worstLateUs = elapsed;
                        }
                    }
                }
                g_lastLoopUs = nowUs;
            }

            /* Publish the grain and move on. The output thread submits it.
             *
             * Waiting for a free slot paces this loop instead of sceAudioOutOutput
             * doing it, so the mixer can run up to OUT_BUFFERS-1 grains ahead of the
             * hardware and a stall on either side is absorbed by the ring. */
            g_ringHead += 1;
            /* OUT_BUFFERS - 2, not - 1.
             *
             * sceAudioOutOutput blocks until the PREVIOUS buffer drained, so when the
             * consumer has advanced to `tail`, slot (tail-1) can still be in flight in
             * hardware. Capping at OUT_BUFFERS-1 would let the producer land on exactly
             * that slot ((tail+5)%6 == (tail-1)%6 at depth 6) and overwrite audio that
             * has not played yet -- the hazard the ring was built to avoid. One extra
             * slot is kept clear for it. */
            while (g_helpers_audio_run &&
                   (g_ringHead - g_ringTail) >= (unsigned int) (OUT_BUFFERS - 2)) {
                sceKernelDelayThread (1000);        /* 1 ms; a grain is 21 ms */
            }
            g_outIdx = g_ringHead % OUT_BUFFERS;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------------- */

static void free_buffers(void)
{
    unsigned int i;
    for (i = 0; i < OUT_BUFFERS; i++) { free(g_out[i]); g_out[i] = NULL; }
    free(g_acc); g_acc = NULL;
}

FMOD_RESULT fv_mixer_init(void)
{
    unsigned int i;
    if (g_run) return FMOD_OK;

    for (i = 0; i < OUT_BUFFERS; i++) {
        g_out[i] = (short *)malloc((size_t)FV_MIX_GRAIN * 2u * sizeof(short));
        if (!g_out[i]) { free_buffers(); return FMOD_ERR_MEMORY; }
        memset(g_out[i], 0, (size_t)FV_MIX_GRAIN * 2u * sizeof(short));
    }
    g_outIdx = 0;
    g_acc = (float *)malloc((size_t)FV_MIX_GRAIN * 2u * sizeof(float));
    if (!g_acc) { free_buffers(); return FMOD_ERR_MEMORY; }

    g_port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_BGM, FV_MIX_GRAIN,
                                 FV_MIX_RATE, SCE_AUDIO_OUT_MODE_STEREO);
    if (g_port < 0) {
        FV_LOG("mixer: sceAudioOutOpenPort failed 0x%08x -- there will be no "
               "audio; System_Initialize reports FMOD_ERR_OUTPUT_INIT",
               (unsigned)g_port);
        free_buffers();
        return FMOD_ERR_OUTPUT_INIT;
    }

    g_run = 1;
    /* 0x60, not 0x40.
     *
     * Vita user priorities run 0x40 (highest) to 0xBF, and 0x40 was too greedy: the
     * launcher's helper threads use it, but they sleep almost all the time, whereas
     * this thread mixes continuously. With the mixer at the very top of the range a
     * loading run got dramatically worse -- seven minutes without even reaching
     * GFX LOAD, against 28 seconds before -- which is the audio thread starving the
     * work it exists to accompany. 0x60 keeps it above the runtime's
     * default-priority threads without outranking everything.
     *
     * The two priorities are logged below rather than assumed, because the pthread
     * default the runtime's threads inherit is not stated in any header here and
     * the whole point is the gap between them. */
    g_thread = sceKernelCreateThread("fv_mixer", mix_thread, 0x60, 0x10000,
                                     0, 0, NULL);
    g_outThread = sceKernelCreateThread("fv_out", out_thread, 0x60, 0x4000,
                                        0, 0, NULL);
    if (g_outThread >= 0)
        sceKernelStartThread(g_outThread, 0, NULL);
    if (g_thread < 0 || g_outThread < 0 || sceKernelStartThread(g_thread, 0, NULL) < 0) {
        g_run = 0;
        sceAudioOutReleasePort(g_port);
        g_port = -1;
        free_buffers();
        FV_LOG("mixer: pthread_create failed -- there will be no audio");
        return FMOD_ERR_OUTPUT_INIT;
    }
    {
        SceKernelThreadInfo self, mine;

        memset(&self, 0, sizeof(self)); self.size = sizeof(self);
        memset(&mine, 0, sizeof(mine)); mine.size = sizeof(mine);
        if (sceKernelGetThreadInfo(sceKernelGetThreadId(), &self) == 0 &&
            sceKernelGetThreadInfo(g_thread, &mine) == 0) {
            FV_LOG("mixer: priority %d (this caller runs at %d; lower is higher "
                   "priority on this platform)",
                   mine.currentPriority, self.currentPriority);
        }
    }
    FV_LOG("mixer: %d Hz stereo, grain %d, %d output buffers, %d voices",
           FV_MIX_RATE, FV_MIX_GRAIN, OUT_BUFFERS, FV_MAX_VOICES);
    return FMOD_OK;
}

void fv_mixer_shutdown(void)
{
    int i;
    if (!g_run) return;
    g_run = 0;
    if (g_thread >= 0) {
        sceKernelWaitThreadEnd(g_thread, NULL, NULL);
        g_helpers_audio_run = 0;
        if (g_outThread >= 0) {
            sceKernelWaitThreadEnd(g_outThread, NULL, NULL);
            sceKernelDeleteThread(g_outThread);
            g_outThread = -1;
        }
        sceKernelDeleteThread(g_thread);
        g_thread = -1;
    }
    for (i = 0; i < FV_MAX_VOICES; i++) {
        Voice *v = &g_voice[i];
        if (v->state != FV_VOICE_FREE) { v->state = FV_VOICE_FINISHED; voice_reset(v); }
    }
    if (g_port >= 0) { sceAudioOutReleasePort(g_port); g_port = -1; }
    free_buffers();
}

int fv_mixer_running(void) { return g_run; }

FV_Voice fv_mixer_start(FSB5_Decoder *dec, int loop, float volume,
                        float pitch, float panL, float panR)
{
    int i;
    Voice *v = NULL;
    unsigned int idx = 0;

    if (!dec) return 0;
    if (!g_run) { fsb5_decoder_close(dec); return 0; }

    pthread_mutex_lock(&g_allocLock);
    for (i = 0; i < FV_MAX_VOICES; i++) {
        if (g_voice[i].state == FV_VOICE_FREE && !g_voice[i].wantFree) {
            v = &g_voice[i]; idx = (unsigned int)i;
            v->state = FV_VOICE_PAUSED;      /* claim it; not yet audible */
            break;
        }
    }
    pthread_mutex_unlock(&g_allocLock);

    if (!v) {
        /* Real FMOD would steal the lowest-priority voice.  We do not model
         * priority, so refuse rather than cut off something audible. */
        FV_LOG("mixer: all %d voices busy, dropping a sound", FV_MAX_VOICES);
        fsb5_decoder_close(dec);
        return 0;
    }

    v->srcChannels = fsb5_decoder_channels(dec);
    v->srcRate     = fsb5_decoder_rate(dec);
    if (v->srcChannels == 0 || v->srcChannels > 2 || v->srcRate == 0) {
        v->state = FV_VOICE_FREE;
        fsb5_decoder_close(dec);
        return 0;
    }
    v->src = (float *)malloc((size_t)(SRC_BUF_FRAMES + 2) * v->srcChannels * sizeof(float));
    if (!v->src) {
        v->state = FV_VOICE_FREE;
        fsb5_decoder_close(dec);
        return 0;
    }
    v->dec         = dec;
    v->srcFrames   = 0;
    v->srcPos      = 0;
    v->frac        = 0;
    v->endOfStream = 0;
    v->fadeLeft    = 0;
    v->wantStop    = 0;
    v->wantFree    = 0;
    v->loop        = loop;
    v->volume      = volume;
    v->pitch       = (pitch > 0.0f) ? pitch : 1.0f;
    v->panL        = panL;
    v->panR        = panR;

    __sync_synchronize();
    v->state = FV_VOICE_PLAYING;
    return pack(idx, v->gen);
}

void fv_mixer_set_gain(FV_Voice h, float volume, float panL, float panR)
{
    Voice *v = unpack(h);
    if (!v) return;
    v->volume = volume; v->panL = panL; v->panR = panR;
}

void fv_mixer_set_pitch(FV_Voice h, float pitch)
{
    Voice *v = unpack(h);
    if (!v) return;
    v->pitch = (pitch > 0.0f) ? pitch : 1.0f;
}

void fv_mixer_set_paused(FV_Voice h, int paused)
{
    Voice *v = unpack(h);
    if (!v) return;
    if (v->state == FV_VOICE_FINISHED || v->state == FV_VOICE_STOPPING) return;
    v->state = paused ? FV_VOICE_PAUSED : FV_VOICE_PLAYING;
}

void fv_mixer_stop(FV_Voice h, int allowFadeOut)
{
    Voice *v = unpack(h);
    if (!v) return;
    if (v->state == FV_VOICE_PAUSED && allowFadeOut) {
        /* A paused voice never reaches the mixer, so fading it would hang. */
        allowFadeOut = 0;
    }
    v->wantStop = allowFadeOut ? 2 : 1;
    if (!allowFadeOut) v->state = FV_VOICE_FINISHED;
}

FV_VoiceState fv_mixer_state(FV_Voice h)
{
    Voice *v = unpack(h);
    if (!v) return FV_VOICE_FREE;
    return (FV_VoiceState)v->state;
}

void fv_mixer_release(FV_Voice h)
{
    Voice *v = unpack(h);
    if (!v) return;
    v->wantFree = 1;
    if (v->state == FV_VOICE_PAUSED) v->state = FV_VOICE_FINISHED;
    if (!g_run && v->state != FV_VOICE_FREE) { v->state = FV_VOICE_FINISHED; voice_reset(v); }
}

int fv_mixer_active_count(void)
{
    int i, n = 0;
    for (i = 0; i < FV_MAX_VOICES; i++) {
        int s = g_voice[i].state;
        if (s == FV_VOICE_PLAYING || s == FV_VOICE_STOPPING) n++;
    }
    return n;
}

/* Public wrapper; see fmodvita_log.h for why this exists separately from
 * FMOD_Studio_System_Release. fv_mixer_shutdown already returns immediately when
 * the mixer never ran, so no extra guard is needed here. */
void fmodvita_stop_audio (void)
{
    fv_mixer_shutdown();
}
