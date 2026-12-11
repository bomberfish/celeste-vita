/* Return-code tracing for the official FMOD module.
 *
 * WHY. With the official engine routed in, Celeste plays the world-map ambience and
 * then goes completely silent in a level. Nothing is logged, because the port hands
 * P/Invoke calls straight to the module and Celeste itself only wraps some of them in
 * CheckFmod -- Audio.Play in particular discards the result, so a failing sound is
 * indistinguishable from a quiet one.
 *
 * These wrappers sit in front of the playback-critical entry points, forward the call
 * unchanged, and log any non-OK result. Off unless ux0:data/Celeste/fmod-trace.txt
 * exists, so the shipping path pays nothing.
 *
 * The wrappers are FULLY TYPED on purpose. A generic 4-word forwarder would have been
 * less code, but two of these take a float, and on this ABI float arguments travel in
 * VFP registers that an integer-only trampoline is not guaranteed to preserve across
 * its own call. Copying the prototypes from src/fmodvita/include/fmod_studio.h costs
 * a few lines and removes the question.
 *
 * A second job: capture the FMOD_STUDIO_SYSTEM handle. Celeste owns it and never hands
 * it to native code, but it is the first argument to System_Update, which is called
 * every frame -- so tracing that call yields the handle, which is what makes the
 * periodic bank-state dump below possible without any cooperation from managed code.
 */

#include <psp2/io/fcntl.h>
#include <psp2/kernel/processmgr.h>
#include <string.h>

#include "vita_fmod_dispatch.h"

extern void monovita_logf (const char *fmt, ...);

/* Copied from fmod.h / fmod_studio.h rather than including them: this file must call
 * the OFFICIAL module (fmodreal_*), and those headers also declare the fallback's
 * identically named prototypes. */
typedef int FMOD_RESULT;
typedef int FMOD_STUDIO_LOADING_STATE;
#define FMOD_OK 0

#define WEAK __attribute__((weak))

extern FMOD_RESULT fmodreal_FMOD_Studio_System_Update (void *system) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetEvent (void *system, const char *path,
                                                         void **description) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_CreateInstance (void *ed,
                                                                        void **inst) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_GetPath(
    void *ed, char *path, int capacity, int *retrieved) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_Start (void *inst) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_SetParameterValue (void *inst,
                                                                        const char *name,
                                                                        float value) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_SetVolume (void *inst,
                                                                 float volume) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_LoadSampleData (void *ed) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_GetSampleLoadingState(void *ed, int *state) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_Release(void *inst) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_Bank_GetSampleLoadingState (void *bank,
                                                                    FMOD_STUDIO_LOADING_STATE *st) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_Bank_GetLoadingState (void *bank,
                                                              FMOD_STUDIO_LOADING_STATE *st) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetBankCount (void *system, int *count) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetBankList (void *system, void **array,
                                                            int capacity, int *count) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_GetPlaybackState (void *inst,
                                                                       int *state) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_GetTimelinePosition(
    void *inst, int *position) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_GetVolume(
    void *inst, float *volume, float *finalvolume) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_IsVirtual(
    void *inst, int *virtualstate) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_GetParameterValue(
    void *inst, const char *name, float *value, float *finalvalue) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_GetChannelGroup(
    void *inst, void **group) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetDSP(
    void *group, int index, void **dsp) WEAK;
extern FMOD_RESULT fmodreal_FMOD_DSP_SetMeteringEnabled(
    void *dsp, int input, int output) WEAK;
typedef struct {
    int numsamples;
    float peaklevel[32];
    float rmslevel[32];
    short numchannels;
} TraceMeteringInfo;
extern FMOD_RESULT fmodreal_FMOD_DSP_GetMeteringInfo(
    void *dsp, TraceMeteringInfo *input, TraceMeteringInfo *output) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetVCA (void *system, const char *path,
                                                       void **vca) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_VCA_GetVolume (void *vca, float *volume,
                                                       float *finalvolume) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetLowLevelSystem (void *studio,
                                                                 void **system) WEAK;
extern FMOD_RESULT fmodreal_FMOD_System_GetCPUUsage (void *system, float *dsp,
                                                     float *stream, float *geometry,
                                                     float *update, float *total) WEAK;
extern FMOD_RESULT fmodreal_FMOD_System_GetChannelsPlaying (void *system, int *channels,
                                                            int *real) WEAK;
extern FMOD_RESULT fmodreal_FMOD_System_GetMasterChannelGroup(void *system, void **group) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetNumGroups(void *group, int *count) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetGroup(void *group, int index, void **child) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetNumChannels(void *group, int *count) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetChannel(void *group, int index, void **channel) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetName(void *group, char *name, int capacity) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetVolume(void *group, float *volume) WEAK;
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_GetAudibility(void *group, float *audibility) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Channel_IsVirtual(void *channel, int *is_virtual) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Channel_GetAudibility(void *channel, float *audibility) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Channel_GetVolume(void *channel, float *volume) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Channel_GetCurrentSound(void *channel, void **sound) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Channel_GetMode(void *channel, unsigned int *mode) WEAK;
extern FMOD_RESULT fmodreal_FMOD_Sound_GetName(void *sound, char *name, int capacity) WEAK;

static int   g_on = -1;
static void *g_system;

/* Music watcher.
 *
 * Level music has never played through the official module, while sfx do, and the usual
 * suspects are ruled out: the path is identical (Audio.SetMusic -> CreateInstance ->
 * start, Audio.cs:604), MusicVolume is 10 of 10 in settings.celeste, and the pool no
 * longer saturates. What has NOT been established is whether the music instance ever
 * reaches PLAYING. A streamed event whose stream never opens sits in STARTING forever
 * and returns FMOD_OK from every call, which is indistinguishable from "playing
 * silently" unless you ask.
 *
 * So: remember the description for a base-game or DLC music path, remember the
 * instance created from it, and report that instance's playback state once a second
 * alongside the music VCA's volume. */
static void *g_music_desc;
static void *g_music_inst;
static char  g_music_path[128];

/* Trace individual speaking turns without logging once per character. */
typedef struct {
    void *description, *instance;
    char path[128];
    float portrait, peak;
    unsigned line, measured, audible;
    SceUInt64 began, first_audio, next;
} DialogueTrace;
static DialogueTrace g_dialogue[16];

static void dialogue_end(DialogueTrace *voice)
{
    if (voice->portrait <= 0)
        return;
    monovita_logf("fmod-dialogue: end %s line=%u duration=%ums audible=%u/%u "
        "first-audio=%dms peak=%d", voice->path, voice->line,
        (unsigned)((sceKernelGetProcessTimeWide() - voice->began) / 1000),
        voice->audible, voice->measured,
        voice->first_audio ? (int)((voice->first_audio - voice->began) / 1000) : -1,
        (int)(voice->peak * 1000000.0f));
    voice->portrait = 0;
}

static void report_dialogue(void)
{
    SceUInt64 now = sceKernelGetProcessTimeWide();
    for (unsigned i = 0; i < 16; i++) {
        DialogueTrace *voice = &g_dialogue[i];
        void *group = NULL, *dsp = NULL;
        int state = -1;
        TraceMeteringInfo meter = {0};
        if (!voice->instance || voice->portrait <= 0 || now < voice->next)
            continue;
        voice->next = now + 20000;
        voice->measured++;
        if (fmodreal_FMOD_Studio_EventInstance_GetPlaybackState(voice->instance, &state) ||
            state != 0 ||
            fmodreal_FMOD_Studio_EventInstance_GetChannelGroup(voice->instance, &group) ||
            !group || fmodreal_FMOD_ChannelGroup_GetDSP(group, -1, &dsp) || !dsp ||
            fmodreal_FMOD_DSP_SetMeteringEnabled(dsp, 0, 1) ||
            fmodreal_FMOD_DSP_GetMeteringInfo(dsp, NULL, &meter))
            continue;
        float peak = 0;
        for (int channel = 0; channel < meter.numchannels && channel < 32; channel++)
            if (meter.peaklevel[channel] > peak)
                peak = meter.peaklevel[channel];
        if (peak > voice->peak)
            voice->peak = peak;
        if (peak > 0.0001f) {
            voice->audible++;
            if (!voice->first_audio)
                voice->first_audio = now;
        }
    }
}

int
vita_fmod_trace_enabled (void)
{
	if (g_on < 0) {
		SceUID fd = sceIoOpen ("ux0:data/Celeste/fmod-trace.txt", SCE_O_RDONLY, 0777);

		g_on = 0;
		if (fd >= 0) {
			sceIoClose (fd);
			g_on = 1;
		}
	}
	return g_on;
}

/* GENERATED from src/fmodvita/include/fmod.h -- do not hand-edit.
 *
 * An earlier hand-written version of this table was off by one across the whole range:
 * it reported code 30 as ERR_INVALID_FLOAT when 30 is ERR_INVALID_HANDLE, and 74 as
 * ERR_STUDIO_UNINITIALIZED when 74 is ERR_EVENT_NOTFOUND. That turned two entirely
 * benign results -- a parameter set on a released instance, and a parameter name an
 * event does not define, both of which Celeste ignores on purpose -- into an apparent
 * float-marshalling ABI bug. Derive this from the header; never retype it.
 *
 * Regenerate with:
 *   grep -oE '#define FMOD_(OK|ERR_[A-Z_]+) +\(\(FMOD_RESULT\)[0-9]+\)' \
 *     src/fmodvita/include/fmod.h
 */
/* Non-static so the AT9 probe can name results too; the short alias below keeps
 * this file's existing call sites unchanged. */
const char *
vita_fmod_result_name (FMOD_RESULT r)
{
	switch (r) {
	case 0: return "OK";
	case 1: return "ERR_BADCOMMAND";
	case 2: return "ERR_CHANNEL_ALLOC";
	case 3: return "ERR_CHANNEL_STOLEN";
	case 4: return "ERR_DMA";
	case 5: return "ERR_DSP_CONNECTION";
	case 6: return "ERR_DSP_DONTPROCESS";
	case 7: return "ERR_DSP_FORMAT";
	case 8: return "ERR_DSP_INUSE";
	case 9: return "ERR_DSP_NOTFOUND";
	case 10: return "ERR_DSP_RESERVED";
	case 11: return "ERR_DSP_SILENCE";
	case 12: return "ERR_DSP_TYPE";
	case 13: return "ERR_FILE_BAD";
	case 14: return "ERR_FILE_COULDNOTSEEK";
	case 15: return "ERR_FILE_DISKEJECTED";
	case 16: return "ERR_FILE_EOF";
	case 17: return "ERR_FILE_ENDOFDATA";
	case 18: return "ERR_FILE_NOTFOUND";
	case 19: return "ERR_FORMAT";
	case 20: return "ERR_HEADER_MISMATCH";
	case 21: return "ERR_HTTP";
	case 22: return "ERR_HTTP_ACCESS";
	case 23: return "ERR_HTTP_PROXY_AUTH";
	case 24: return "ERR_HTTP_SERVER_ERROR";
	case 25: return "ERR_HTTP_TIMEOUT";
	case 26: return "ERR_INITIALIZATION";
	case 27: return "ERR_INITIALIZED";
	case 28: return "ERR_INTERNAL";
	case 29: return "ERR_INVALID_FLOAT";
	case 30: return "ERR_INVALID_HANDLE";
	case 31: return "ERR_INVALID_PARAM";
	case 32: return "ERR_INVALID_POSITION";
	case 33: return "ERR_INVALID_SPEAKER";
	case 34: return "ERR_INVALID_SYNCPOINT";
	case 35: return "ERR_INVALID_THREAD";
	case 36: return "ERR_INVALID_VECTOR";
	case 37: return "ERR_MAXAUDIBLE";
	case 38: return "ERR_MEMORY";
	case 39: return "ERR_MEMORY_CANTPOINT";
	case 40: return "ERR_NEEDS3D";
	case 41: return "ERR_NEEDSHARDWARE";
	case 42: return "ERR_NET_CONNECT";
	case 43: return "ERR_NET_SOCKET_ERROR";
	case 44: return "ERR_NET_URL";
	case 45: return "ERR_NET_WOULD_BLOCK";
	case 46: return "ERR_NOTREADY";
	case 47: return "ERR_OUTPUT_ALLOCATED";
	case 48: return "ERR_OUTPUT_CREATEBUFFER";
	case 49: return "ERR_OUTPUT_DRIVERCALL";
	case 50: return "ERR_OUTPUT_FORMAT";
	case 51: return "ERR_OUTPUT_INIT";
	case 52: return "ERR_OUTPUT_NODRIVERS";
	case 53: return "ERR_PLUGIN";
	case 54: return "ERR_PLUGIN_MISSING";
	case 55: return "ERR_PLUGIN_RESOURCE";
	case 56: return "ERR_PLUGIN_VERSION";
	case 57: return "ERR_RECORD";
	case 58: return "ERR_REVERB_CHANNELGROUP";
	case 59: return "ERR_REVERB_INSTANCE";
	case 60: return "ERR_SUBSOUNDS";
	case 61: return "ERR_SUBSOUND_ALLOCATED";
	case 62: return "ERR_SUBSOUND_CANTMOVE";
	case 63: return "ERR_TAGNOTFOUND";
	case 64: return "ERR_TOOMANYCHANNELS";
	case 65: return "ERR_TRUNCATED";
	case 66: return "ERR_UNIMPLEMENTED";
	case 67: return "ERR_UNINITIALIZED";
	case 68: return "ERR_UNSUPPORTED";
	case 69: return "ERR_VERSION";
	case 70: return "ERR_EVENT_ALREADY_LOADED";
	case 71: return "ERR_EVENT_LIVEUPDATE_BUSY";
	case 72: return "ERR_EVENT_LIVEUPDATE_MISMATCH";
	case 73: return "ERR_EVENT_LIVEUPDATE_TIMEOUT";
	case 74: return "ERR_EVENT_NOTFOUND";
	case 75: return "ERR_STUDIO_UNINITIALIZED";
	case 76: return "ERR_STUDIO_NOT_LOADED";
	case 77: return "ERR_INVALID_STRING";
	case 78: return "ERR_ALREADY_LOCKED";
	case 79: return "ERR_NOT_LOCKED";
	case 80: return "ERR_RECORD_DISCONNECTED";
	case 81: return "ERR_TOOMANYSAMPLES";
	default: return "ERR_?";
	}
}

/* Local shorthand: every existing call site in this file predates the rename. */
#define result_name vita_fmod_result_name

static const char *
state_name (FMOD_STUDIO_LOADING_STATE s)
{
	switch (s) {
	case 0:  return "UNLOADING";
	case 1:  return "UNLOADED";
	case 2:  return "LOADING";
	case 3:  return "LOADED";
	case 4:  return "ERROR";
	default: return "?";
	}
}

/* Rate limit per call site. A failing per-frame call would otherwise fill the log
 * faster than it can be read and cost real frame time -- the log already costs
 * ~26-56ms per line on this device. */
#define REPORT(tag, r)                                                          \
	do {                                                                        \
		static unsigned int seen;                                               \
		if ((r) != FMOD_OK && seen < 6) {                                       \
			seen += 1;                                                          \
			monovita_logf ("fmod-trace: %s -> %d %s%s", (tag), (int) (r),        \
			               result_name (r),                                     \
			               seen == 6 ? " (further reports suppressed)" : "");    \
		}                                                                       \
	} while (0)

/* Bank states, every few seconds. This is the direct test of the most likely cause of
 * "one sound then silence": Studio bank loads succeed while their SAMPLE data does
 * not, which is silent by design -- an event whose samples never arrived simply plays
 * nothing, and returns FMOD_OK doing it. */
static void
dump_bank_states (void)
{
	static SceUInt64 next;
	SceUInt64 now = sceKernelGetProcessTimeWide ();
	void *banks[16];
	int count = 0, i;
	unsigned int cur = 0, max = 0, pool = 0;

	if (g_system == NULL || now < next)
		return;
	next = now + 5000000ull;   /* 5s */

	if (fmodreal_FMOD_Studio_System_GetBankList == NULL
	    || fmodreal_FMOD_Studio_System_GetBankList (g_system, banks,
	                                                (int) (sizeof (banks) / sizeof (banks[0])),
	                                                &count) != FMOD_OK) {
		monovita_logf ("fmod-trace: could not list banks");
		return;
	}
	if (vita_fmod_official_mem (&cur, &max, &pool))
		monovita_logf ("fmod-trace: %d bank(s); pool %uK used of %uK, peak %uK",
		               count, cur, pool, max);
	else
		monovita_logf ("fmod-trace: %d bank(s)", count);

	for (i = 0; i < count; i += 1) {
		FMOD_STUDIO_LOADING_STATE ls = -1, ss = -1;

		if (fmodreal_FMOD_Studio_Bank_GetLoadingState != NULL)
			fmodreal_FMOD_Studio_Bank_GetLoadingState (banks[i], &ls);
		if (fmodreal_FMOD_Studio_Bank_GetSampleLoadingState != NULL)
			fmodreal_FMOD_Studio_Bank_GetSampleLoadingState (banks[i], &ss);
		monovita_logf ("fmod-trace:   bank %d: metadata %s, samples %s", i,
		               state_name (ls), state_name (ss));
	}
}

static void report_music (void);   /* defined below, next to the music watcher state */
static void report_cpu (void);     /* FMOD's own CPU accounting; see below */

/* Called from the POLICY wrapper in vita_fmod_dispatch.c, not from a trace wrapper of
 * its own: the policy owns FMOD_Studio_System_Update now (it drives sample residency,
 * which must run whether or not tracing is on), and two wrappers cannot both claim the
 * same entry point -- the policy is consulted first, so a trace wrapper here would
 * never run and the bank dump would quietly stop. */
void
vita_fmod_trace_update (void *system)
{
	if (!vita_fmod_trace_enabled ())
		return;
	g_system = system;
	report_dialogue();
	report_cpu ();
	report_music ();
	dump_bank_states ();
}

static const char *
playback_name (int st)
{
	switch (st) {
	case 0:  return "PLAYING";
	case 1:  return "SUSTAINING";
	case 2:  return "STOPPED";
	case 3:  return "STARTING";
	case 4:  return "STOPPING";
	default: return "?";
	}
}

/* PLAYING can still be silent: City has three layers and an independent fade.
 * Sample their actual values during audio diagnostics, without changing them. */
static void report_city_music(void)
{
    static SceUInt64 next;
    static const char *names[] = { "layer1", "layer2", "layer3", "fade", "end" };
    SceUInt64 now = sceKernelGetProcessTimeWide();
    int position = -1, virtualstate = -1;
    float volume = -1.0f, finalvolume = -1.0f;
    int values[5], results[5];
    void *group = NULL, *dsp = NULL;
    int meter_result = -1;
    TraceMeteringInfo meter = {0};

    if (strcmp(g_music_path, "event:/music/lvl1/main") != 0 || now < next)
        return;
    next = now + 5000000ull;

    if (fmodreal_FMOD_Studio_EventInstance_GetTimelinePosition)
        fmodreal_FMOD_Studio_EventInstance_GetTimelinePosition(g_music_inst, &position);
    if (fmodreal_FMOD_Studio_EventInstance_GetVolume)
        fmodreal_FMOD_Studio_EventInstance_GetVolume(g_music_inst, &volume, &finalvolume);
    if (fmodreal_FMOD_Studio_EventInstance_IsVirtual)
        fmodreal_FMOD_Studio_EventInstance_IsVirtual(g_music_inst, &virtualstate);

    // Meter only this event, so ambience cannot masquerade as working music.
    // Resolve its DSP each time: Studio may replace it when the event restarts.
    if (fmodreal_FMOD_Studio_EventInstance_GetChannelGroup &&
        fmodreal_FMOD_ChannelGroup_GetDSP &&
        fmodreal_FMOD_DSP_SetMeteringEnabled &&
        fmodreal_FMOD_DSP_GetMeteringInfo &&
        fmodreal_FMOD_Studio_EventInstance_GetChannelGroup(g_music_inst, &group) == FMOD_OK &&
        group && fmodreal_FMOD_ChannelGroup_GetDSP(group, -1, &dsp) == FMOD_OK && dsp) {
        meter_result = fmodreal_FMOD_DSP_SetMeteringEnabled(dsp, 0, 1);
        if (meter_result == FMOD_OK)
            meter_result = fmodreal_FMOD_DSP_GetMeteringInfo(dsp, NULL, &meter);
    }

    for (int i = 0; i < 5; i++) {
        float value = -1.0f, finalvalue = -1.0f;
        results[i] = fmodreal_FMOD_Studio_EventInstance_GetParameterValue
            ? fmodreal_FMOD_Studio_EventInstance_GetParameterValue(
                g_music_inst, names[i], &value, &finalvalue)
            : -1;
        values[i] = (int) (value * 1000.0f);
    }
    monovita_logf("fmod-trace: city position=%dms virtual=%d volume=%d final=%d "
                  "layers=%d,%d,%d fade=%d end=%d parameter-results=%d,%d,%d,%d,%d",
                  position, virtualstate, (int) (volume * 1000.0f),
                  (int) (finalvolume * 1000.0f), values[0], values[1], values[2],
                  values[3], values[4], results[0], results[1], results[2],
                  results[3], results[4]);
    monovita_logf("fmod-trace: city output result=%d channels=%d samples=%d "
                  "peak=%d rms=%d (millionths)", meter_result, meter.numchannels,
                  meter.numsamples, (int) (meter.peaklevel[0] * 1000000.0f),
                  (int) (meter.rmslevel[0] * 1000000.0f));
}

/* Once a second: what is the music instance actually doing, and is anything turning it
 * down? finalvolume folds in every VCA and bus above it, so a nonzero volume with a zero
 * finalvolume points at routing rather than at the event. */
static void
report_music (void)
{
	static SceUInt64 next;
	static int last_state = -99;
	SceUInt64 now = sceKernelGetProcessTimeWide ();
	int st = -1;
	float vol = -1.0f, fin = -1.0f;

	if (g_music_inst == NULL || now < next)
		return;
	next = now + 1000000ull;
	if (fmodreal_FMOD_Studio_EventInstance_GetPlaybackState == NULL
	    || fmodreal_FMOD_Studio_EventInstance_GetPlaybackState (g_music_inst, &st)
	       != FMOD_OK)
		return;
	if (g_system != NULL && fmodreal_FMOD_Studio_System_GetVCA != NULL
	    && fmodreal_FMOD_Studio_VCA_GetVolume != NULL) {
		void *vca = NULL;

		if (fmodreal_FMOD_Studio_System_GetVCA (g_system, "vca:/music", &vca)
		        == FMOD_OK && vca != NULL)
			fmodreal_FMOD_Studio_VCA_GetVolume (vca, &vol, &fin);
	}
	/* Only on change, plus the volumes: a per-second line would bury the log. */
	if (st != last_state) {
		last_state = st;
		monovita_logf ("fmod-trace: music '%s' is %s; vca:/music volume %d/1000, "
		               "final %d/1000", g_music_path, playback_name (st),
		               (int) (vol * 1000.0f), (int) (fin * 1000.0f));
	}
    report_city_music();
}

/* Snapshot the mixer tree only during tracing. Bound both walks so a large event
 * graph cannot turn a diagnostic into an unbounded frame stall. */
static void report_audio_groups(void *core)
{
    struct {
        void *handle;
        int music;
    } groups[256];
    void *master = NULL, *music = NULL;
    int count = 1, channels_seen = 0, truncated = 0;

    if (!fmodreal_FMOD_System_GetMasterChannelGroup ||
        !fmodreal_FMOD_ChannelGroup_GetNumGroups || !fmodreal_FMOD_ChannelGroup_GetGroup ||
        !fmodreal_FMOD_ChannelGroup_GetNumChannels || !fmodreal_FMOD_ChannelGroup_GetChannel ||
        fmodreal_FMOD_System_GetMasterChannelGroup(core, &master) != FMOD_OK || !master)
        return;

    if (g_music_inst && fmodreal_FMOD_Studio_EventInstance_GetChannelGroup)
        fmodreal_FMOD_Studio_EventInstance_GetChannelGroup(g_music_inst, &music);
    if (music && fmodreal_FMOD_ChannelGroup_GetDSP &&
        fmodreal_FMOD_DSP_SetMeteringEnabled && fmodreal_FMOD_DSP_GetMeteringInfo) {
        void *dsp = NULL;
        TraceMeteringInfo meter = {0};
        int position = -1;
        if (fmodreal_FMOD_Studio_EventInstance_GetTimelinePosition)
            fmodreal_FMOD_Studio_EventInstance_GetTimelinePosition(g_music_inst, &position);
        if (fmodreal_FMOD_ChannelGroup_GetDSP(music, -1, &dsp) == FMOD_OK && dsp &&
            fmodreal_FMOD_DSP_SetMeteringEnabled(dsp, 0, 1) == FMOD_OK &&
            fmodreal_FMOD_DSP_GetMeteringInfo(dsp, NULL, &meter) == FMOD_OK) {
            monovita_logf("fmod-trace: music output position=%dms channels=%d samples=%d "
                         "peak=%d,%d rms=%d,%d (millionths)", position,
                         meter.numchannels, meter.numsamples,
                         (int) (meter.peaklevel[0] * 1000000.0f),
                         (int) (meter.peaklevel[1] * 1000000.0f),
                         (int) (meter.rmslevel[0] * 1000000.0f),
                         (int) (meter.rmslevel[1] * 1000000.0f));
        }
    }
    groups[0].handle = master;
    groups[0].music = master == music;

    for (int i = 0; i < count; i++) {
        void *group = groups[i].handle;
        int children = 0, channels = 0;

        if (fmodreal_FMOD_ChannelGroup_GetNumGroups(group, &children) == FMOD_OK) {
            for (int j = 0; j < children; j++) {
                void *child = NULL;
                if (count == (int) (sizeof(groups) / sizeof(groups[0]))) {
                    truncated = 1;
                    break;
                }
                if (fmodreal_FMOD_ChannelGroup_GetGroup(group, j, &child) == FMOD_OK && child) {
                    groups[count].handle = child;
                    groups[count].music = groups[i].music || child == music;
                    count++;
                }
            }
        }

        if (fmodreal_FMOD_ChannelGroup_GetNumChannels(group, &channels) != FMOD_OK || channels <= 0)
            continue;
        char name[96] = {0};
        float volume = -1.0f, audibility = -1.0f;
        if (fmodreal_FMOD_ChannelGroup_GetName)
            fmodreal_FMOD_ChannelGroup_GetName(group, name, sizeof(name));
        if (fmodreal_FMOD_ChannelGroup_GetVolume)
            fmodreal_FMOD_ChannelGroup_GetVolume(group, &volume);
        if (fmodreal_FMOD_ChannelGroup_GetAudibility)
            fmodreal_FMOD_ChannelGroup_GetAudibility(group, &audibility);
        name[sizeof(name) - 1] = 0;
        monovita_logf("fmod-trace: group %d '%s' music=%d channels=%d volume=%d audibility=%d (millionths)",
                     i, name, groups[i].music, channels,
                     (int) (volume * 1000000.0f), (int) (audibility * 1000000.0f));

        for (int j = 0; j < channels; j++) {
            void *channel = NULL, *sound = NULL;
            int is_virtual = -1;
            unsigned int mode = 0;
            float channel_volume = -1.0f, channel_audibility = -1.0f;
            char sound_name[96] = {0};
            if (channels_seen >= 64) {
                truncated = 1;
                break;
            }
            channels_seen++;
            if (fmodreal_FMOD_ChannelGroup_GetChannel(group, j, &channel) != FMOD_OK || !channel)
                continue;
            if (fmodreal_FMOD_Channel_IsVirtual)
                fmodreal_FMOD_Channel_IsVirtual(channel, &is_virtual);
            if (fmodreal_FMOD_Channel_GetMode)
                fmodreal_FMOD_Channel_GetMode(channel, &mode);
            if (fmodreal_FMOD_Channel_GetVolume)
                fmodreal_FMOD_Channel_GetVolume(channel, &channel_volume);
            if (fmodreal_FMOD_Channel_GetAudibility)
                fmodreal_FMOD_Channel_GetAudibility(channel, &channel_audibility);
            if (fmodreal_FMOD_Channel_GetCurrentSound && fmodreal_FMOD_Sound_GetName &&
                fmodreal_FMOD_Channel_GetCurrentSound(channel, &sound) == FMOD_OK && sound)
                fmodreal_FMOD_Sound_GetName(sound, sound_name, sizeof(sound_name));
            sound_name[sizeof(sound_name) - 1] = 0;
            monovita_logf("fmod-trace: voice group=%d sound='%s' virtual=%d mode=0x%x "
                         "volume=%d audibility=%d (millionths)",
                         i, sound_name, is_virtual, mode,
                         (int) (channel_volume * 1000000.0f),
                         (int) (channel_audibility * 1000000.0f));
        }
    }
    monovita_logf("fmod-trace: mixer snapshot groups=%d channels=%d truncated=%d",
                 count, channels_seen, truncated);
}

/* WHAT FMOD THINKS IT IS COSTING, rather than what a core graph implies.
 *
 * The player watched PSVshell and saw one core jump to >80% the moment Badeline spawned
 * and sounds started firing -- not when entities spawned. That points at audio, but a
 * core graph cannot say which audio: FMOD runs EIGHT threads in this process (mixer,
 * stream, Studio update, file, sample load, bank load, nonblocking, AudioOut feeder --
 * all named in a coredump's thread list), and the port's own per-event sample loading
 * puts the file and sample-load threads to work during gameplay by design.
 *
 * FMOD_System_GetCPUUsage splits its own cost into dsp / stream / update, which maps
 * directly onto the candidates:
 *
 *   dsp high     -> mixing and Vorbis decode of many simultaneous voices
 *   stream high  -> streamed music being fed from the card
 *   update high  -> Studio's own bookkeeping, i.e. event and parameter churn
 *
 * Channel counts alongside it, because "dsp is high" means something different at 8
 * voices than at 60. realchannels is what is actually being mixed; channels includes
 * the virtual ones FMOD is tracking but not rendering. */
static void
report_cpu (void)
{
	static SceUInt64 next;
	static void *core;
	SceUInt64 now = sceKernelGetProcessTimeWide ();
	float dsp = 0, stream = 0, geom = 0, upd = 0, total = 0;
	int chans = 0, real = 0;

	if (g_system == NULL || now < next)
		return;
	next = now + 5000000ull;

	if (core == NULL) {
		if (fmodreal_FMOD_Studio_System_GetLowLevelSystem == NULL
		    || fmodreal_FMOD_Studio_System_GetLowLevelSystem (g_system, &core)
		       != FMOD_OK || core == NULL)
			return;
	}
	if (fmodreal_FMOD_System_GetCPUUsage == NULL
	    || fmodreal_FMOD_System_GetCPUUsage (core, &dsp, &stream, &geom, &upd, &total)
	       != FMOD_OK)
		return;
	if (fmodreal_FMOD_System_GetChannelsPlaying != NULL)
		fmodreal_FMOD_System_GetChannelsPlaying (core, &chans, &real);

	/* Tenths of a percent as integers: this file must not pull in float formatting. */
	monovita_logf ("fmod-trace: FMOD cpu total %d.%d%% (dsp %d.%d, stream %d.%d, "
	               "update %d.%d) | %d channel(s), %d real",
	               (int) total, ((int) (total * 10)) % 10,
	               (int) dsp, ((int) (dsp * 10)) % 10,
	               (int) stream, ((int) (stream * 10)) % 10,
	               (int) upd, ((int) (upd * 10)) % 10,
	               chans, real);
    report_audio_groups(core);
}

static int is_music_path(const char *path)
{
    // Farewell's events live outside the base game's music namespace.
    return path &&
        (strncmp(path, "event:/music/", sizeof("event:/music/") - 1) == 0 ||
         strncmp(path, "event:/new_content/music/", sizeof("event:/new_content/music/") - 1) == 0);
}

static FMOD_RESULT
tr_System_GetEvent (void *system, const char *path, void **description)
{
	FMOD_RESULT r = fmodreal_FMOD_Studio_System_GetEvent (system, path, description);

    if (r == FMOD_OK && path && description &&
        strncmp(path, "event:/char/dialogue/", sizeof("event:/char/dialogue/") - 1) == 0) {
        for (unsigned i = 0; i < 16; i++) {
            if (!g_dialogue[i].description || g_dialogue[i].description == *description) {
                g_dialogue[i].description = *description;
                strncpy(g_dialogue[i].path, path, sizeof(g_dialogue[i].path) - 1);
                break;
            }
        }
    }

	if (r == FMOD_OK && path != NULL && description != NULL
	    && is_music_path(path)) {
		unsigned int n = 0;

		g_music_desc = *description;
		while (n + 1 < sizeof (g_music_path) && path[n] != 0) {
			g_music_path[n] = path[n];
			n += 1;
		}
		g_music_path[n] = 0;
		monovita_logf ("fmod-trace: music event resolved: '%s'", g_music_path);
	}

	if (r != FMOD_OK) {
		static unsigned int seen;

		if (seen < 8) {
			seen += 1;
			monovita_logf ("fmod-trace: GetEvent('%s') -> %d %s",
			               path ? path : "(null)", (int) r, result_name (r));
		}
	}
	return r;
}

static FMOD_RESULT
tr_EventDescription_CreateInstance (void *ed, void **inst)
{
	FMOD_RESULT r = fmodreal_FMOD_Studio_EventDescription_CreateInstance (ed, inst);

	REPORT ("EventDescription_CreateInstance", r);
    if (r == FMOD_OK && ed && inst && *inst && fmodreal_FMOD_Studio_EventDescription_GetPath) {
        // Celeste caches descriptions, so returning to a chapter can create a
        // new music instance without another System_GetEvent call to trace.
        char path[sizeof(g_music_path)] = {0};
        int retrieved = 0;
        if (fmodreal_FMOD_Studio_EventDescription_GetPath(ed, path, sizeof(path), &retrieved) == FMOD_OK &&
            retrieved > 0 && retrieved <= (int) sizeof(path) &&
            is_music_path(path)) {
            g_music_desc = ed;
            memcpy(g_music_path, path, sizeof(path));
        }
    }
    if (r == FMOD_OK && inst) {
        for (unsigned i = 0; i < 16; i++) {
            DialogueTrace *voice = &g_dialogue[i];
            if (voice->description == ed) {
                voice->instance = *inst;
                voice->portrait = 0;
                voice->line = 0;
                monovita_logf("fmod-dialogue: created %s", voice->path);
                break;
            }
        }
    }
	if (r == FMOD_OK && ed != NULL && ed == g_music_desc && inst != NULL) {
		g_music_inst = *inst;
		monovita_logf ("fmod-trace: music instance created for '%s'", g_music_path);
	}
	return r;
}

static FMOD_RESULT
tr_EventInstance_Start (void *inst)
{
	FMOD_RESULT r = fmodreal_FMOD_Studio_EventInstance_Start (inst);

	REPORT ("EventInstance_Start", r);
	if (inst != NULL && inst == g_music_inst)
		monovita_logf ("fmod-trace: music start('%s') -> %d %s", g_music_path,
		               (int) r, result_name (r));
	return r;
}

static FMOD_RESULT
tr_EventInstance_SetParameterValue (void *inst, const char *name, float value)
{
	FMOD_RESULT r =
		fmodreal_FMOD_Studio_EventInstance_SetParameterValue (inst, name, value);

	REPORT ("EventInstance_SetParameterValue", r);
    if (r == FMOD_OK && name && strcmp(name, "dialogue_portrait") == 0) {
        for (unsigned i = 0; i < 16; i++) {
            DialogueTrace *voice = &g_dialogue[i];
            if (voice->instance != inst)
                continue;
            if (value <= 0)
                dialogue_end(voice);
            else if (voice->portrait <= 0) {
                int state = -1;
                voice->line++;
                voice->began = sceKernelGetProcessTimeWide();
                voice->first_audio = voice->next = 0;
                voice->measured = voice->audible = 0;
                voice->peak = 0;
                fmodreal_FMOD_Studio_EventDescription_GetSampleLoadingState(voice->description, &state);
                monovita_logf("fmod-dialogue: begin %s line=%u samples=%d",
                    voice->path, voice->line, state);
            }
            voice->portrait = value;
            break;
        }
    }
	return r;
}

static FMOD_RESULT tr_EventInstance_Release(void *inst)
{
    for (unsigned i = 0; i < 16; i++) {
        if (g_dialogue[i].instance == inst) {
            dialogue_end(&g_dialogue[i]);
            g_dialogue[i].instance = NULL;
        }
    }
    return fmodreal_FMOD_Studio_EventInstance_Release(inst);
}

static FMOD_RESULT
tr_EventInstance_SetVolume (void *inst, float volume)
{
	FMOD_RESULT r = fmodreal_FMOD_Studio_EventInstance_SetVolume (inst, volume);

	REPORT ("EventInstance_SetVolume", r);
	return r;
}

/* The per-event load is now the only thing that makes a sound audible -- the bank-wide
 * call is intercepted by the policy in vita_fmod_dispatch.c -- so this is the call to
 * watch. A failure here means a specific sound will be silent. */
static FMOD_RESULT
tr_EventDescription_LoadSampleData (void *ed)
{
	FMOD_RESULT r = fmodreal_FMOD_Studio_EventDescription_LoadSampleData (ed);

	REPORT ("EventDescription_LoadSampleData", r);
	return r;
}

static const struct { const char *name; void *fn; } g_trace[] = {
	{ "FMOD_Studio_System_GetEvent",                (void *) tr_System_GetEvent },
	{ "FMOD_Studio_EventDescription_CreateInstance",
	                              (void *) tr_EventDescription_CreateInstance },
	{ "FMOD_Studio_EventInstance_Start",            (void *) tr_EventInstance_Start },
    { "FMOD_Studio_EventInstance_Release",          (void *) tr_EventInstance_Release },
	{ "FMOD_Studio_EventInstance_SetParameterValue",
	                              (void *) tr_EventInstance_SetParameterValue },
	{ "FMOD_Studio_EventInstance_SetVolume",        (void *) tr_EventInstance_SetVolume },
	{ "FMOD_Studio_EventDescription_LoadSampleData",
	                              (void *) tr_EventDescription_LoadSampleData },
};

void *
vita_fmod_trace_lookup (const char *name)
{
	unsigned int i;

	if (name == NULL || !vita_fmod_trace_enabled ())
		return NULL;
	for (i = 0; i < sizeof (g_trace) / sizeof (g_trace[0]); i += 1) {
		if (strcmp (g_trace[i].name, name) == 0)
			return g_trace[i].fn;
	}
	return NULL;
}
