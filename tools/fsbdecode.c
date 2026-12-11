/* Decode an FSB5 with FMOD's own decoder on the HOST and write raw PCM16.
 *
 *   fsbdecode <in.fsb> <subsound-index> <out.raw>
 *
 * WHY THIS MATTERS MORE THAN IT LOOKS. Every codec question in this port was previously
 * answered by pushing a bank to the Vita, booting, and either listening or reading a
 * return code -- a loop of several minutes that still could not tell whether the decoded
 * SAMPLES were right. That is how a hand-rolled IMA encoder reached the device twice with
 * the wrong block format, and how its poor SNR on quiet content went unnoticed until a
 * human heard garbling.
 *
 * libfmod.dylib decodes the same FSB5 on the host, so codec correctness and quality become
 * a numeric comparison against the original WAV, measurable in seconds and with no device
 * involved. Use FMOD_CREATESAMPLE: it decompresses to PCM in memory, which Sound::lock
 * then exposes. (Sound::readData returns ERR_UNSUPPORTED for CREATESAMPLE sounds -- it is
 * for FMOD_OPENONLY.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fmod.h"

static int
fail (const char *what, FMOD_RESULT r)
{
	fprintf (stderr, "%s -> %d\n", what, r);
	return 1;
}

int
main (int argc, char **argv)
{
	FMOD_SYSTEM *sys = NULL;
	FMOD_SOUND *snd = NULL, *sub = NULL;
	FMOD_RESULT r;
	void *p1 = NULL, *p2 = NULL;
	unsigned int l1 = 0, l2 = 0, len = 0;
	int index, nsub = 0;
	FILE *out;

	if (argc < 4) {
		fprintf (stderr, "usage: fsbdecode <in.fsb> <subsound> <out.raw>\n");
		return 2;
	}
	index = atoi (argv[2]);

	if ((r = FMOD_System_Create (&sys, FMOD_VERSION)) != FMOD_OK)
		return fail ("System_Create", r);
	/* NOSOUND: nothing needs to reach speakers, and it avoids depending on an output
	 * device being present. Decoding still happens. */
	if ((r = FMOD_System_SetOutput (sys, FMOD_OUTPUTTYPE_NOSOUND)) != FMOD_OK)
		return fail ("SetOutput", r);
	if ((r = FMOD_System_Init (sys, 32, FMOD_INIT_NORMAL, NULL)) != FMOD_OK)
		return fail ("System_Init", r);

	r = FMOD_System_CreateSound (sys, argv[1],
	                             FMOD_CREATESAMPLE | FMOD_LOOP_OFF | FMOD_2D, NULL, &snd);
	if (r != FMOD_OK)
		return fail ("CreateSound", r);

	FMOD_Sound_GetNumSubSounds (snd, &nsub);
	if (nsub > 0) {
		if ((r = FMOD_Sound_GetSubSound (snd, index, &sub)) != FMOD_OK)
			return fail ("GetSubSound", r);
	} else {
		sub = snd;
	}

	FMOD_Sound_GetLength (sub, &len, FMOD_TIMEUNIT_PCMBYTES);
	if ((r = FMOD_Sound_Lock (sub, 0, len, &p1, &p2, &l1, &l2)) != FMOD_OK)
		return fail ("Sound_Lock", r);

	if ((out = fopen (argv[3], "wb")) == NULL) { perror (argv[3]); return 1; }
	fwrite (p1, 1, l1, out);
	if (p2 != NULL && l2 > 0)
		fwrite (p2, 1, l2, out);       /* the sample wrapped; lock returns two spans */
	fclose (out);
	FMOD_Sound_Unlock (sub, p1, p2, l1, l2);

	printf ("subsound %d of %d: %u pcm bytes written\n", index, nsub ? nsub : 1, l1 + l2);
	FMOD_Sound_Release (snd);
	FMOD_System_Release (sys);
	return 0;
}
