/* WAV (PCM16) -> IMA ADPCM in FMOD FSB's block layout. See tools/ima_encode.py for the
 * layout notes and the caveat that it is not yet confirmed against an FMOD-authored bank.
 *
 * This exists because the Python reference encodes ~200k samples/s, and the banks hold
 * on the order of a billion samples; in C it is memory-bandwidth bound instead.
 *
 *   cc -O2 -o work/ima/imaenc tools/imaenc.c
 *   work/ima/imaenc in.wav out.ima
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const int STEP[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
	50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230,
	253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
	1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327,
	3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
	11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
	32767
};
static const int IDX[16] = { -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8 };

#define BLOCK_BYTES   36
#define BLOCK_NIBBLES      64   /* 32 payload bytes hold 64 nibbles... */
#define BLOCK_USED_NIBBLES 63   /* ...FMOD reads 63; the last 4 bits are dead space */
#define BLOCK_SAMPLES      64   /* 1 header sample + 63 nibble samples. Both halves of
                                 * this were measured by reading FMOD's own decode back
                                 * through FMOD_Sound_Lock; see tools/ima_encode.py. */

static int clampi (int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

/* Mirrors ima_encode.py exactly; the Python version is the reference and was checked by
 * round-trip (31.5 dB SNR on a two-tone signal). Any change here must change both. */
static void
encode_block (const short *src, int n, int stride, int *idx_io, unsigned char *out)
{
	int index = *idx_io, i;
	int pred = src[0];              /* header carries the block's FIRST sample verbatim */
	unsigned char nib[BLOCK_NIBBLES];

	out[0] = (unsigned char) (pred & 0xFF);
	out[1] = (unsigned char) ((pred >> 8) & 0xFF);
	out[2] = (unsigned char) index;
	out[3] = 0;

	for (i = 0; i < BLOCK_USED_NIBBLES; i++) {
		int target = (i + 1 < n) ? src[(size_t) (i + 1) * stride] : pred;
		int step = STEP[index];
		int diff = target - pred;
		int code = 0, delta;

		if (diff < 0) { code = 8; diff = -diff; }
		delta = step >> 3;
		if (diff >= step)        { code |= 4; diff -= step;      delta += step; }
		if (diff >= (step >> 1)) { code |= 2; diff -= step >> 1; delta += step >> 1; }
		if (diff >= (step >> 2)) { code |= 1;                    delta += step >> 2; }

		pred  = clampi ((code & 8) ? pred - delta : pred + delta, -32768, 32767);
		index = clampi (index + IDX[code], 0, 88);
		nib[i] = (unsigned char) code;
	}
	nib[BLOCK_USED_NIBBLES] = 0;    /* written, never read */
	for (i = 0; i < BLOCK_NIBBLES; i += 2)
		out[4 + i / 2] = (unsigned char) ((nib[i] & 0x0F) | ((nib[i + 1] & 0x0F) << 4));
	*idx_io = index;
}

int
main (int argc, char **argv)
{
	FILE *f, *o;
	unsigned char hdr[12], ch[8];
	int channels = 0, bits = 0;
	long data_len = 0;
	short *pcm = NULL;
	size_t frames, pos;
	int pred[8], idx[8], c;

	if (argc < 3) { fprintf (stderr, "usage: imaenc in.wav out.ima\n"); return 2; }
	if ((f = fopen (argv[1], "rb")) == NULL) { perror (argv[1]); return 1; }
	if (fread (hdr, 1, 12, f) != 12 || memcmp (hdr, "RIFF", 4) || memcmp (hdr + 8, "WAVE", 4)) {
		fprintf (stderr, "%s: not RIFF/WAVE\n", argv[1]); fclose (f); return 1;
	}
	while (fread (ch, 1, 8, f) == 8) {
		unsigned int sz = (unsigned) ch[4] | ((unsigned) ch[5] << 8)
		                | ((unsigned) ch[6] << 16) | ((unsigned) ch[7] << 24);

		if (!memcmp (ch, "fmt ", 4)) {
			unsigned char fmt[40];
			unsigned int want = sz < sizeof (fmt) ? sz : sizeof (fmt);

			if (fread (fmt, 1, want, f) != want) break;
			channels = fmt[2] | (fmt[3] << 8);
			bits = fmt[14] | (fmt[15] << 8);
			if (sz > want) fseek (f, (long) (sz - want), SEEK_CUR);
		} else if (!memcmp (ch, "data", 4)) {
			data_len = (long) sz;
			break;
		} else {
			fseek (f, (long) sz + (sz & 1), SEEK_CUR);
		}
	}
	if (channels < 1 || channels > 8 || bits != 16 || data_len <= 0) {
		fprintf (stderr, "%s: need 16-bit PCM, 1-8 channels (got %dch %dbit, %ld bytes)\n",
		         argv[1], channels, bits, data_len);
		fclose (f); return 1;
	}
	frames = (size_t) data_len / (size_t) (2 * channels);
	pcm = malloc ((size_t) data_len);
	if (pcm == NULL || fread (pcm, 1, (size_t) data_len, f) != (size_t) data_len) {
		fprintf (stderr, "%s: short read\n", argv[1]); free (pcm); fclose (f); return 1;
	}
	fclose (f);

	if ((o = fopen (argv[2], "wb")) == NULL) { perror (argv[2]); free (pcm); return 1; }
	for (c = 0; c < channels; c++) { pred[c] = 0; idx[c] = 0; }
	(void) pred;                    /* no carried predictor: each block re-seeds itself */
	for (pos = 0; pos < frames; pos += BLOCK_SAMPLES) {
		int n = (int) (frames - pos);

		if (n > BLOCK_SAMPLES) n = BLOCK_SAMPLES;
		for (c = 0; c < channels; c++) {
			unsigned char blk[BLOCK_BYTES];

			encode_block (pcm + pos * channels + c, n, channels, &idx[c], blk);
			if (fwrite (blk, 1, BLOCK_BYTES, o) != BLOCK_BYTES) {
				perror ("write"); fclose (o); free (pcm); return 1;
			}
		}
	}
	fclose (o);
	free (pcm);
	printf ("%zu frames, %dch -> %zu blocks\n", frames, channels,
	        (frames + BLOCK_SAMPLES - 1) / BLOCK_SAMPLES * (size_t) channels);
	return 0;
}
