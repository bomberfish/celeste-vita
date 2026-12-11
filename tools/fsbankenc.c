/* Build an FSB5 with FMOD's own encoder (libfsbank), one subsound per input WAV.
 *
 *   fsbankenc <format> <quality> <out.fsb> <in1.wav> [in2.wav ...]
 *     format: fadpcm | pcm | vorbis
 *
 * WHY USE FMOD'S ENCODER. The hand-rolled IMA encoder in this tree reconstructs Celeste's
 * sfx at only 19.7 dB SNR -- audibly garbled, because the content sits at -25 dBFS and
 * IMA's minimum step size sets a noise floor that does not scale down with the signal.
 * FMOD's recommendation for Vita sfx is FADPCM, and rather than reverse-engineer another
 * codec from documentation (which is how the IMA block format cost two wrong versions and
 * a subtle 750 Hz buzz), this links the encoder FMOD ships.
 *
 * WHAT IS DONE WITH THE RESULT. Only the per-sample codec BYTES are taken from this FSB;
 * they are then placed into the original bank's own FSB structure by tools/fsb5-build-*.py
 * so the sample order, names, frame counts and the bank's four length fields stay exactly
 * as Celeste authored them. Letting fsbank's FSB replace the bank's wholesale would also
 * replace its GUID and name table, which Studio metadata may depend on.
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/stat.h>

#include "fsbank.h"
#include "fsbank_errors.h"

int
main (int argc, char **argv)
{
	FSBANK_SUBSOUND *subs;
	FSBANK_RESULT r;
	FSBANK_FORMAT fmt;
	unsigned int quality, n, i;
	const char *fmtname;

	if (argc < 5) {
		fprintf (stderr, "usage: fsbankenc <fadpcm|pcm|vorbis> <quality> <out.fsb> "
		                 "<in.wav>...\n");
		return 2;
	}
	mkdir ("work", 0755);
	mkdir ("work/fsbank", 0755);
	mkdir ("work/fsbank/cache", 0755);
	fmtname = argv[1];
	if (!strcmp (fmtname, "fadpcm"))      fmt = FSBANK_FORMAT_FADPCM;
	else if (!strcmp (fmtname, "pcm"))    fmt = FSBANK_FORMAT_PCM;
	else if (!strcmp (fmtname, "vorbis")) fmt = FSBANK_FORMAT_VORBIS;
	else { fprintf (stderr, "unknown format '%s'\n", fmtname); return 2; }

	quality = (unsigned int) atoi (argv[2]);
	n = (unsigned int) (argc - 4);

	/* numSimultaneousJobs must be >= 1 and a cache directory is required; passing 0/NULL
	 * returns FSBANK_ERR_INVALID_PARAM (12). */
	{
		const char *cache = getenv ("FSBANK_CACHE");

		if (cache == NULL)
			cache = "work/fsbank/cache";
		r = FSBank_Init (FSBANK_FSBVERSION_FSB5, FSBANK_INIT_NORMAL, 1, cache);
	}
	if (r != FSBANK_OK) {
		fprintf (stderr, "FSBank_Init -> %d %s\n", r, FSBank_ErrorString (r));
		return 1;
	}

	subs = calloc (n, sizeof (*subs));
	if (subs == NULL) { fprintf (stderr, "out of memory\n"); return 1; }
	for (i = 0; i < n; i++) {
		const char **names = calloc (1, sizeof (*names));

		names[0] = argv[4 + i];
		subs[i].fileNames = names;
		subs[i].numFiles = 1;
		/* DONTLOOP matters: without it fsbank may add loop metadata that the original
		 * sample never had, and the bank's own metadata is what should decide looping. */
		subs[i].overrideFlags = FSBANK_BUILD_DONTLOOP;
	}

	r = FSBank_Build (subs, n, fmt, FSBANK_BUILD_DONTLOOP, quality, NULL, argv[3]);
	if (r != FSBANK_OK) {
		fprintf (stderr, "FSBank_Build -> %d %s\n", r, FSBank_ErrorString (r));
		FSBank_Release ();
		return 1;
	}
	printf ("built %s: %u subsound(s) as %s\n", argv[3], n, fmtname);
	FSBank_Release ();
	return 0;
}
