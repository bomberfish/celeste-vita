/* One-shot ATRAC9 container probe.
 *
 * WHY THIS EXISTS. Rebuilt ATRAC9 banks loaded without complaint and played nothing:
 * FMOD reported the bank loaded, reported events as PLAYING, and returned FMOD_OK from
 * every call, while the output was silent. With no way to ask FMOD a direct question,
 * the only available method was to guess at FSB5 metadata and listen -- which produced
 * a run of wrong theories (a zero codec-instance ceiling, the chunk type, the sample
 * padding) at roughly one device reboot each. Two of those were ruled out only after
 * being asserted.
 *
 * A silent success is the worst possible diagnostic. This probe converts it into a
 * return code by loading the FSB5 through the CORE api, outside Studio's event
 * machinery: FMOD_System_CreateSound on a bare .fsb either succeeds or names its
 * complaint (ERR_FORMAT, ERR_FILE_BAD, ERR_UNSUPPORTED...), and the sound it hands
 * back can be interrogated for what FMOD thinks the sample IS.
 *
 * Reading from a FILE rather than memory is deliberate: it keeps FMOD_CREATESOUNDEXINFO
 * out of the picture entirely, so the probe cannot fail for a reason of its own making.
 *
 * Gated on the probe file existing, so it costs nothing on a normal boot.
 */
#include <stdio.h>
#include <string.h>
#include <psp2/kernel/threadmgr.h>

#include "vita_fmod_dispatch.h"

/* Local types and constants, matching vita_fmod_trace.c: this file does not include
 * src/fmodvita/include/fmod.h, because that header belongs to the port's own
 * reimplementation and pulling it in here would tie the diagnostic to the fallback.
 *
 * Every value below was READ from that header rather than recalled -- SOUND_TYPE_AT9
 * is 19, which I would have written as 18 from memory, and an off-by-one in a
 * hand-written FMOD table has already cost this port a wrong diagnosis once. */
typedef int FMOD_RESULT;
#define FMOD_OK 0

#define SOUND_TYPE_UNKNOWN   0
#define SOUND_TYPE_FSB       5
#define SOUND_TYPE_AT9      19
#define SOUND_TYPE_VORBIS   20

#define SOUND_FORMAT_NONE       0
#define SOUND_FORMAT_PCM16      2
#define SOUND_FORMAT_BITSTREAM  6

#define MODE_LOOP_OFF                 1u
#define MODE_2D                       8u
#define MODE_CREATESAMPLE           256u
#define MODE_CREATECOMPRESSEDSAMPLE 512u

#define TIMEUNIT_MS   1u
#define TIMEUNIT_PCM  2u

#define DEBUG_MODE_CALLBACK 2

extern void monovita_logf (const char *fmt, ...);
extern void monovita_host_log_flush (void);

/* All resolved by NID from the official module; see tools/build-fmod-stub.sh. Each was
 * confirmed present in the module's own export table by hashing its name against the
 * 956 NIDs read by tools/read-vita-prx.py --nids. */
extern FMOD_RESULT fmodreal_FMOD_Debug_Initialize (unsigned flags,
                                                   int mode,
                                                   void *cb,
                                                   const char *fname) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_System_CreateSound (void *sys, const char *name,
                                                     unsigned mode, void *exinfo,
                                                     void **snd) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_GetNumSubSounds (void *s, int *n)
                                                     __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_GetSubSound (void *s, int i, void **sub)
                                                     __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_GetFormat (void *s, int *type,
                                                  int *fmt, int *ch,
                                                  int *bits) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_GetLength (void *s, unsigned int *len,
                                                  unsigned unit) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_Release (void *s) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_System_PlaySound (void *sys, void *snd,
                                                   void *grp, int paused,
                                                   void **chan) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Channel_IsPlaying (void *c, int *playing)
                                                   __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Channel_GetPosition (void *c, unsigned int *pos,
                                                      unsigned unit)
                                                   __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_System_GetCPUUsage (void *sys, float *dsp, float *stream,
                                                     float *geometry, float *update,
                                                     float *total) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_System_GetChannelsPlaying (void *sys, int *channels,
                                                            int *real)
                                                   __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Channel_Stop (void *c) __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Channel_SetLoopCount (void *c, int n)
                                                   __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_ReadData (void *snd, void *buf, unsigned int len,
                                                 unsigned int *read)
                                                   __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_Lock (void *snd, unsigned int offset,
                                             unsigned int length, void **p1, void **p2,
                                             unsigned int *l1, unsigned int *l2)
                                                   __attribute__((weak));
extern FMOD_RESULT fmodreal_FMOD_Sound_Unlock (void *snd, void *p1, void *p2,
                                               unsigned int l1, unsigned int l2)
                                                   __attribute__((weak));

/* The port's fmod.h carries int but not the flag bits. These are the
 * documented 1.10 values; they only select verbosity, so an error here changes how
 * much FMOD says, never whether the probe is correct. */
#define DBG_LEVEL_ERROR    0x00000001u
#define DBG_LEVEL_WARNING  0x00000002u
#define DBG_LEVEL_LOG      0x00000004u
#define DBG_TYPE_FILE      0x00000200u
#define DBG_TYPE_CODEC     0x00000400u

/* THE PROBE IS A MATRIX, NOT A SINGLE TEST.
 *
 * The first version loaded only the ATRAC9 FSB and reported ERR_UNSUPPORTED (68). That
 * number on its own is ambiguous: it could mean this FMOD build cannot decode ATRAC9, or
 * that the FSB5 is malformed, or simply that CreateSound was asked for something it does
 * not do for ANY codec -- and picking the flattering interpretation is how the earlier
 * wrong theories happened.
 *
 * So the same call is made against a KNOWN-GOOD control: the original Vorbis FSB, which
 * the game demonstrably plays. Vorbis failing identically would indict the probe rather
 * than the bank. Three modes are tried per file because CREATECOMPRESSEDSAMPLE keeps the
 * codec native (the case that matters) while CREATESAMPLE decodes to PCM -- if ATRAC9
 * passes the second and fails the first, the codec exists but native playback does not,
 * which is a completely different conclusion from "unsupported". */
/* THE FILE LIST IS DATA, NOT CODE.
 *
 * Each codec question used to cost a rebuild, a deploy and a boot. The list now comes
 * from a manifest on the device, one "path|label" per line, so a new experiment is a
 * file push:
 *
 *   ux0:data/celeste/probe-manifest.txt
 *     ux0:data/celeste/probe/mode13.fsb|AT9 mode on known-good Vorbis payload
 *     ux0:data/celeste/probe/mode16.fsb|FADPCM mode on known-good Vorbis payload
 *
 * Blank lines and lines starting '#' are ignored. */
#define PROBE_MANIFEST_A "ux0:data/celeste/probe-manifest.txt"
#define PROBE_MANIFEST_B "ux0:data/Celeste/probe-manifest.txt"

#define PROBE_MAX_FILES 24
#define PROBE_LINE_MAX  256

struct probe_file {
	char path[PROBE_LINE_MAX];
	char what[PROBE_LINE_MAX];
};

static struct probe_file g_probe_files[PROBE_MAX_FILES];
static int g_probe_nfiles;

/* Returns the number of entries read. Splits on the first '|'; a line with no '|' is
 * taken as a bare path and labelled with itself. */
static int
load_manifest (void)
{
	const char *paths[2] = { PROBE_MANIFEST_A, PROBE_MANIFEST_B };
	char line[PROBE_LINE_MAX];
	FILE *f = NULL;
	int i;

	for (i = 0; i < 2 && f == NULL; i++)
		f = fopen (paths[i], "r");
	if (f == NULL)
		return 0;

	while (g_probe_nfiles < PROBE_MAX_FILES && fgets (line, sizeof (line), f) != NULL) {
		char *bar, *nl;

		nl = strpbrk (line, "\r\n");
		if (nl != NULL)
			*nl = 0;
		if (line[0] == 0 || line[0] == '#')
			continue;
		bar = strchr (line, '|');
		if (bar != NULL)
			*bar = 0;
		strncpy (g_probe_files[g_probe_nfiles].path, line, PROBE_LINE_MAX - 1);
		strncpy (g_probe_files[g_probe_nfiles].what,
		         bar != NULL ? bar + 1 : line, PROBE_LINE_MAX - 1);
		g_probe_nfiles++;
	}
	fclose (f);
	return g_probe_nfiles;
}

struct probe_mode {
	unsigned int mode;
	const char *what;
};

/* CREATESTREAM IS THE ONE THAT MATTERS FOR AT9.
 *
 * FMOD's own answer (qa.fmod.com/t/at9-on-psvita/12419): "AT9 hardware only allows a
 * couple of decoders at once, so is relegated to streams only. Compressed sample playback
 * is not available." The error for the sample path is literally "Cannot open AT9 as a
 * compressed sample on this platform" -- which is the ERR_UNSUPPORTED this probe was
 * getting, and which I wrongly read as the codec being absent from the build. The absent
 * fmod_codec_at9.cpp fits too: the decode is sceAudiodec hardware, not a software codec.
 *
 * So AT9 must be tried as a STREAM. Ordered first because it is the case under test. */
#define MODE_CREATESTREAM 128u

static const struct probe_mode g_probe_modes[] = {
	{ MODE_CREATESTREAM | MODE_LOOP_OFF | MODE_2D,
	  "CREATESTREAM (AT9's only supported path on Vita)" },
	{ MODE_CREATECOMPRESSEDSAMPLE | MODE_LOOP_OFF | MODE_2D,
	  "CREATECOMPRESSEDSAMPLE (native codec -- the case that matters)" },
	{ MODE_CREATESAMPLE | MODE_LOOP_OFF | MODE_2D,
	  "CREATESAMPLE (decode to PCM -- proves the codec exists at all)" },
	{ MODE_LOOP_OFF | MODE_2D,
	  "DEFAULT (let FMOD choose)" },
};


/* Values verified against src/fmodvita/include/fmod.h, not recalled: AT9 is 19, and
 * would have been guessed as 18. */
static const char *
sound_type_name (int t)
{
	switch (t) {
	case SOUND_TYPE_UNKNOWN: return "UNKNOWN";
	case SOUND_TYPE_FSB:     return "FSB";
	case SOUND_TYPE_AT9:     return "AT9";
	case SOUND_TYPE_VORBIS:  return "VORBIS";
	default:                      return "other";
	}
}

static const char *
sound_format_name (int f)
{
	switch (f) {
	case SOUND_FORMAT_NONE:      return "NONE";
	case SOUND_FORMAT_PCM16:     return "PCM16";
	case SOUND_FORMAT_BITSTREAM: return "BITSTREAM";
	default:                          return "other";
	}
}

static FMOD_RESULT 
probe_debug_cb (unsigned flags, const char *file, int line,
                const char *func, const char *message)
{
	(void) flags; (void) line;
	monovita_logf ("fmod-debug: %s %s: %s", file ? file : "?", func ? func : "?",
	               message ? message : "");
	return FMOD_OK;
}

/* Ask FMOD to explain itself. On a release build this returns ERR_UNSUPPORTED, which is
 * itself worth knowing -- it says the library will never volunteer a reason and every
 * question has to be asked through return codes like the ones below. */
void
vita_fmod_at9_debug_init (void)
{
	FMOD_RESULT r;

	if (fmodreal_FMOD_Debug_Initialize == NULL) {
		monovita_logf ("fmod-probe: Debug_Initialize unresolved; official module absent");
		return;
	}
	r = fmodreal_FMOD_Debug_Initialize (DBG_LEVEL_ERROR | DBG_LEVEL_WARNING
	                                        | DBG_LEVEL_LOG | DBG_TYPE_CODEC
	                                        | DBG_TYPE_FILE,
	                                    DEBUG_MODE_CALLBACK, probe_debug_cb, NULL);
	monovita_logf ("fmod-probe: Debug_Initialize -> %d %s%s", (int) r,
	               vita_fmod_result_name ((int) r),
	               r == FMOD_OK ? "  (logging build: FMOD will now say why a codec fails)"
	                            : "  (release build: no internal logging available)");
}

/* ONE FILE FULLY HANDLED AT A TIME.
 *
 * CREATECOMPRESSEDSAMPLE loads the whole file into the 48 MB FMOD pool. Two earlier
 * shapes of this code both failed on the same rock: the first held every accepted sound
 * open for later interrogation, and the second released them only AFTER the create loop
 * had already opened them all. Either way a 5.3 MB bank followed by a 3.5 MB one failed
 * -- reported as ERR_FILE_BAD rather than ERR_MEMORY, which reads exactly like a
 * malformed container and cost two boots chasing a file defect that did not exist. The
 * identical bytes passed when preceded only by a 320 KB control.
 *
 * So create, interrogate, measure and RELEASE each file before touching the next. Results
 * no longer depend on manifest order or on the size of what came before. */
/* One file's accepted sound plus the labels used in its log lines. */
struct accepted {
	void *snd;
	const char *path;
	const char *what;
};

struct verdict {
	char what[PROBE_LINE_MAX];
	int accepted;
};

static struct verdict g_verdicts[PROBE_MAX_FILES];
static int g_nverdicts;

/* Reports what FMOD thinks each subsound IS. Note that a compressed sample reports the
 * PARENT type (5 = FSB) and PCM16 rather than the codec, so this cannot confirm which
 * codec decoded -- it confirms GEOMETRY: channel count and length per subsound, which is
 * how a frame-count bug shows up. (One did: every sample briefly declared 48000 frames
 * because ffprobe's duration_ts is the sample rate, not a frame count.) Codec identity
 * comes from the mode-swap map; decode cost from GetCPUUsage. */
static void
interrogate (const struct accepted *acc)
{
	int nsub = 0, i;

	if (fmodreal_FMOD_Sound_GetNumSubSounds == NULL
	    || fmodreal_FMOD_Sound_GetNumSubSounds (acc->snd, &nsub) != FMOD_OK)
		return;
	monovita_logf ("fmod-probe: [%s] %d subsound(s)", acc->what, nsub);
	for (i = 0; i < nsub; i++) {
		void *sub = NULL;
		int type = 0, fmt = 0, ch = 0, bits = 0;
		unsigned int pcm = 0, ms = 0;

		if (i >= 3 && i != nsub - 1)
			continue;
		if (fmodreal_FMOD_Sound_GetSubSound == NULL
		    || fmodreal_FMOD_Sound_GetSubSound (acc->snd, i, &sub) != FMOD_OK
		    || sub == NULL)
			continue;
		if (fmodreal_FMOD_Sound_GetFormat != NULL)
			fmodreal_FMOD_Sound_GetFormat (sub, &type, &fmt, &ch, &bits);
		if (fmodreal_FMOD_Sound_GetLength != NULL) {
			fmodreal_FMOD_Sound_GetLength (sub, &pcm, TIMEUNIT_PCM);
			fmodreal_FMOD_Sound_GetLength (sub, &ms, TIMEUNIT_MS);
		}
		monovita_logf ("fmod-probe:     sub %d: type=%d %s format=%d %s ch=%d bits=%d "
		               "len=%u pcm (%u ms)", i, type, sound_type_name (type),
		               fmt, sound_format_name (fmt), ch, bits, pcm, ms);
	}
}


/* DECODE VERIFICATION: is the codec producing the right SAMPLES, not merely playing?
 *
 * Everything else this file does can be satisfied by a decoder emitting noise. FMOD
 * accepts the container, the channel plays, the position advances, dsp goes down -- all
 * true of a wrong nibble order or a wrong block length. The one assumption left in the
 * IMA path is its block layout, taken from documentation rather than from an
 * FMOD-authored IMA bank, and this port has been burned before by trusting a published
 * layout over a measurement.
 *
 * FMOD_Sound_ReadData hands back the PCM that FMOD itself decoded. Logging a checksum and
 * the first samples of it makes the question arithmetic: the host encodes a known signal,
 * decodes it with tools/ima_encode.py, and the two must agree. If they differ by a
 * one-sample shift per 64, the standard IMA-WAV reading (header predictor IS the first
 * output sample, 65 per block) is the right one instead.
 *
 * CREATESAMPLE is required here, not CREATECOMPRESSEDSAMPLE: the point is FMOD's decode. */
static void
verify_decode (const struct accepted *acc)
{
	void *p1 = NULL, *p2 = NULL;
	unsigned int l1 = 0, l2 = 0;
	const short *pcm;
	unsigned int sum = 0, n, i;
	FMOD_RESULT r;

	/* LOCK, NOT READDATA. FMOD_Sound_ReadData returns ERR_UNSUPPORTED (68) for a sound
	 * created with CREATESAMPLE -- it is for FMOD_OPENONLY sounds that decode on demand.
	 * A fully decompressed sample is already PCM in memory, and lock hands back a
	 * pointer to it. */
	if (fmodreal_FMOD_Sound_Lock == NULL) {
		monovita_logf ("fmod-verify: Sound_Lock unresolved");
		return;
	}
	r = fmodreal_FMOD_Sound_Lock (acc->snd, 0, 512, &p1, &p2, &l1, &l2);
	if (r != FMOD_OK || p1 == NULL) {
		monovita_logf ("fmod-verify: [%s] Lock -> %d %s", acc->what, (int) r,
		               vita_fmod_result_name ((int) r));
		return;
	}
	pcm = (const short *) p1;
	n = l1 / (unsigned int) sizeof (short);
	if (n > 128)
		n = 128;                       /* the host computed its expectation over 128 */
	for (i = 0; i < n; i++)
		sum = sum * 31u + (unsigned int) (unsigned short) pcm[i];
	monovita_logf ("fmod-verify: [%s] locked %u bytes, %u samples, fnv=%08x", acc->what,
	               l1, n, sum);
	monovita_logf ("fmod-verify:   first 8: %d %d %d %d %d %d %d %d",
	               pcm[0], pcm[1], pcm[2], pcm[3], pcm[4], pcm[5], pcm[6], pcm[7]);
	/* A WINDOW ON THE BLOCK BOUNDARY. The first 8 samples already matched the host's
	 * decode while the 128-sample checksum did not, so the two agree on nibble order,
	 * step table and delta arithmetic and disagree somewhere later. The first boundary is
	 * at sample 65 (header + 64 nibbles), which is the obvious suspect: whether the next
	 * block re-seeds from its own header, and whether its header sample is emitted. */
	if (n > 72)
		monovita_logf ("fmod-verify:   [60..71]: %d %d %d %d %d | %d %d %d %d %d %d %d",
		               pcm[60], pcm[61], pcm[62], pcm[63], pcm[64],
		               pcm[65], pcm[66], pcm[67], pcm[68], pcm[69], pcm[70], pcm[71]);
	/* Expectation recomputed after the encoder was corrected to 65 samples/block; the
	 * host prints this value when it builds the test bank. */
	monovita_logf ("fmod-verify:   expect fnv=3ebceecc (64/block: header + 63 nibbles) and first sample -4000");
	if (fmodreal_FMOD_Sound_Unlock != NULL)
		fmodreal_FMOD_Sound_Unlock (acc->snd, p1, p2, l1, l2);
}

/* CODEC DECODE COST, measured rather than reasoned about.
 *
 * The entire reason for transcoding is CPU: the port is CPU-bound, and in the Badeline
 * chase FMOD alone reports total 167.2% (dsp 102.2, stream 60.9). A codec that shrinks
 * the files but decodes no cheaper is worthless here, and whether this build routes MPEG
 * to the Vita's hardware decoder (it does import SceAudiodecUser) or to its own software
 * decoder is not documented anywhere I can read.
 *
 * So: play the SAME subsound COST_VOICES times from each candidate bank, let the mixer
 * settle, and read FMOD's own accounting. Same content, same voice count, same mixer --
 * the codec is the only variable. This beats a gameplay A/B, which would confound decode
 * cost with scene complexity, and it needs no bulk conversion.
 *
 * Interpretation: dsp scaling far below the Vorbis baseline means hardware decode;
 * comparable or worse means software, and MP3 then buys only disk space. */
#define COST_VOICES 12

static void
measure_cost (void *sys, const struct accepted *acc)
{
	void *sub = NULL;
	void *chans[COST_VOICES];
	float dsp = 0.f, stream = 0.f, geom = 0.f, upd = 0.f, total = 0.f;
	int playing = 0, real = 0;
	int i, started = 0;

	if (fmodreal_FMOD_System_GetCPUUsage == NULL
	    || fmodreal_FMOD_Sound_GetSubSound == NULL
	    || fmodreal_FMOD_System_PlaySound == NULL)
		return;
	if (fmodreal_FMOD_Sound_GetSubSound (acc->snd, 0, &sub) != FMOD_OK || sub == NULL)
		return;

	for (i = 0; i < COST_VOICES; i++) {
		chans[i] = NULL;
		if (fmodreal_FMOD_System_PlaySound (sys, sub, NULL, 0, &chans[i]) == FMOD_OK
		    && chans[i] != NULL) {
			started++;
			/* Loop so the voices are still decoding when the meter is read; a
			 * one-shot would have finished and the reading would be of silence. */
			if (fmodreal_FMOD_Channel_SetLoopCount != NULL)
				fmodreal_FMOD_Channel_SetLoopCount (chans[i], -1);
		}
	}
	sceKernelDelayThread (700 * 1000);
	fmodreal_FMOD_System_GetCPUUsage (sys, &dsp, &stream, &geom, &upd, &total);
	if (fmodreal_FMOD_System_GetChannelsPlaying != NULL)
		fmodreal_FMOD_System_GetChannelsPlaying (sys, &playing, &real);
	monovita_logf ("fmod-cost: [%s] %d/%d voices, %d playing (%d real): dsp %d.%02d%% "
	               "stream %d.%02d%% update %d.%02d%% total %d.%02d%%", acc->what,
	               started, COST_VOICES, playing, real,
	               (int) dsp, (int) ((dsp - (int) dsp) * 100),
	               (int) stream, (int) ((stream - (int) stream) * 100),
	               (int) upd, (int) ((upd - (int) upd) * 100),
	               (int) total, (int) ((total - (int) total) * 100));
	for (i = 0; i < COST_VOICES; i++)
		if (chans[i] != NULL && fmodreal_FMOD_Channel_Stop != NULL)
			fmodreal_FMOD_Channel_Stop (chans[i]);
	sceKernelDelayThread (200 * 1000);
}

void
vita_fmod_at9_probe (void *core)
{
	static int done = 0;
	void *sys = core;
	void *keep = NULL;
	const char *keep_what = NULL;
	int i;
	unsigned int j;

	if (done || sys == NULL || fmodreal_FMOD_System_CreateSound == NULL)
		return;
	done = 1;

	if (load_manifest () == 0)
		return;                        /* no manifest staged: not probing this boot */

	monovita_logf ("fmod-probe: === codec matrix (one file resident at a time) ===");

	for (i = 0; i < g_probe_nfiles; i++) {
		struct accepted acc;
		void *snd = NULL;
		FILE *fp = fopen (g_probe_files[i].path, "rb");

		if (fp == NULL)
			continue;
		fclose (fp);
		monovita_logf ("fmod-probe: --- %s", g_probe_files[i].what);

		for (j = 0; j < sizeof (g_probe_modes) / sizeof (g_probe_modes[0]); j++) {
			FMOD_RESULT r = fmodreal_FMOD_System_CreateSound (sys,
			                    g_probe_files[i].path, g_probe_modes[j].mode, NULL, &snd);

			monovita_logf ("fmod-probe:     %-58s -> %d %s", g_probe_modes[j].what,
			               (int) r, vita_fmod_result_name ((int) r));
			if (r == FMOD_OK && snd != NULL)
				break;
			snd = NULL;
		}
		if (g_nverdicts < PROBE_MAX_FILES) {
			strncpy (g_verdicts[g_nverdicts].what, g_probe_files[i].what,
			         PROBE_LINE_MAX - 1);
			g_verdicts[g_nverdicts].accepted = (snd != NULL);
			g_nverdicts++;
		}
		if (snd == NULL)
			continue;

		acc.snd = snd;
		acc.path = g_probe_files[i].path;
		acc.what = g_probe_files[i].what;
		interrogate (&acc);
		if (strstr (g_probe_files[i].what, "COST") != NULL)
			measure_cost (sys, &acc);
		if (strstr (g_probe_files[i].what, "VERIFY") != NULL) {
			void *dec = NULL;

			/* A separate handle: the matrix may well have settled this file on
			 * CREATECOMPRESSEDSAMPLE, which keeps the codec native and would give
			 * ReadData nothing decoded to hand back. */
			if (fmodreal_FMOD_System_CreateSound (sys, g_probe_files[i].path,
			        MODE_CREATESAMPLE | MODE_LOOP_OFF | MODE_2D, NULL, &dec) == FMOD_OK
			    && dec != NULL) {
				struct accepted d2;
				void *sub = NULL;

				d2.snd = dec; d2.path = acc.path; d2.what = acc.what;
				if (fmodreal_FMOD_Sound_GetSubSound (dec, 0, &sub) == FMOD_OK
				    && sub != NULL) {
					d2.snd = sub;
					verify_decode (&d2);
				}
				if (fmodreal_FMOD_Sound_Release != NULL)
					fmodreal_FMOD_Sound_Release (dec);
			} else {
				monovita_logf ("fmod-verify: [%s] CREATESAMPLE refused; cannot read "
				               "decoded pcm", acc.what);
			}
		}

		/* Hold at most ONE sound past its turn: the file marked PLAY, whose channel the
		 * position watcher reads after this function returns. */
		if (keep == NULL && strstr (g_probe_files[i].what, "PLAY") != NULL) {
			keep = snd;
			keep_what = g_probe_files[i].what;
		} else if (fmodreal_FMOD_Sound_Release != NULL) {
			fmodreal_FMOD_Sound_Release (snd);
		}
	}

	monovita_logf ("fmod-probe: --- summary");
	for (i = 0; i < g_nverdicts; i++)
		monovita_logf ("fmod-probe:     %-8s %s",
		               g_verdicts[i].accepted ? "ACCEPT" : "REJECT",
		               g_verdicts[i].what);

	if (keep != NULL && fmodreal_FMOD_System_PlaySound != NULL
	    && fmodreal_FMOD_Sound_GetSubSound != NULL) {
		void *sub = NULL;

		if (fmodreal_FMOD_Sound_GetSubSound (keep, 0, &sub) == FMOD_OK && sub != NULL) {
			void *chan = NULL;
			FMOD_RESULT r;

			monovita_logf ("fmod-probe: PLAYING sub 0 of [%s]", keep_what);
			r = fmodreal_FMOD_System_PlaySound (sys, sub, NULL, 0, &chan);
			monovita_logf ("fmod-probe: PlaySound -> %d %s", (int) r,
			               vita_fmod_result_name ((int) r));
			vita_fmod_at9_probe_watch (r == FMOD_OK ? chan : NULL);
		}
	}
	monovita_host_log_flush ();
}

/* Sampled from the update path so positions come from real mixer progress rather than a
 * busy-wait that would starve the very mixer being measured. */
static void *g_watch;
static int g_watch_ticks;

void
vita_fmod_at9_probe_watch (void *chan)
{
	g_watch = (void *) chan;
	g_watch_ticks = 0;
}

void
vita_fmod_at9_probe_tick (void)
{
	unsigned int pos = 0;
	int playing = 0;

	if (g_watch == NULL || g_watch_ticks > 60)
		return;
	g_watch_ticks++;
	if (g_watch_ticks % 20 != 0)
		return;
	if (fmodreal_FMOD_Channel_IsPlaying != NULL)
		fmodreal_FMOD_Channel_IsPlaying (g_watch, &playing);
	if (fmodreal_FMOD_Channel_GetPosition != NULL)
		fmodreal_FMOD_Channel_GetPosition (g_watch, &pos, TIMEUNIT_PCM);
	monovita_logf ("fmod-probe: tick %d: playing=%d position=%u pcm%s", g_watch_ticks,
	               (int) playing, pos,
	               (playing && pos == 0)
	                   ? "   <-- playing but not advancing: decoder produced nothing"
	                   : "");
	if (g_watch_ticks > 60) {
		g_watch = NULL;
		monovita_host_log_flush ();
	}
}
