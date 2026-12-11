/* Decode samples out of an FSB5 to 16-bit WAV, on the host.
 *
 * WHY THIS AND NOT A GENERIC TOOL. Celeste's FSB5 Vorbis is headerless: the setup
 * packets live in a sidecar (Content/FMOD/Desktop/fmod_vorbis_setup.bin) and each
 * sample references one by CRC. ffmpeg's FSB demuxer rejects these outright, and no
 * generic decoder reconstructs the headers. src/fmodvita already does -- it drives
 * libvorbis's low-level vorbis_synthesis with a rebuilt identification header -- so
 * this reuses that path rather than reimplementing it.
 *
 * It is also not throwaway: the on-device ADPCM tier needs exactly this decode step,
 * from the same source files, so anything proven here is proven there.
 *
 *   fsbextract <file.fsb> <setup.bin> <outdir> [index ...]
 *
 * With no indices it lists the samples instead of decoding, which is how you pick
 * representative sounds without writing 3464 files.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fsb5.h"
#include "fmodvita_internal.h"

static void wr16(FILE *f, unsigned v) { fputc(v & 0xff, f); fputc((v >> 8) & 0xff, f); }
static void wr32(FILE *f, unsigned v) { wr16(f, v & 0xffff); wr16(f, (v >> 16) & 0xffff); }

static void wav_header(FILE *f, unsigned rate, unsigned ch, unsigned frames)
{
	unsigned bytes = frames * ch * 2;
	fwrite("RIFF", 1, 4, f); wr32(f, 36 + bytes); fwrite("WAVE", 1, 4, f);
	fwrite("fmt ", 1, 4, f); wr32(f, 16); wr16(f, 1); wr16(f, ch);
	wr32(f, rate); wr32(f, rate * ch * 2); wr16(f, (unsigned) (ch * 2)); wr16(f, 16);
	fwrite("data", 1, 4, f); wr32(f, bytes);
}

static void logline(const char *s) { fprintf(stderr, "  [fsb5] %s\n", s); }

int main(int argc, char **argv)
{
	FSB5 fsb; int fd; long size; unsigned i;
	if (argc < 4) { fprintf(stderr, "usage: %s <file.fsb> <setup.bin> <outdir> [index ...]\n", argv[0]); return 2; }
	fv_set_log(logline);
	/* The port already has this loader (vorbis_setup.c) and it knows the sidecar's
	 * real layout, including the per-entry block sizes that a hand-rolled reader here
	 * got wrong. Reusing it beats re-deriving the format. */
	if (fv_load_vorbis_setup_file(argv[2]) != FMOD_OK) {
		fprintf(stderr, "could not load the Vorbis setup sidecar %s\n", argv[2]);
		return 1;
	}
	fd = fv_open_ro(argv[1]);
	if (fd < 0) { fprintf(stderr, "cannot open %s\n", argv[1]); return 1; }
	size = fv_size(fd);
	if (fsb5_open(&fsb, fd, argv[1], 0, (unsigned) size) != FMOD_OK) {
		fprintf(stderr, "not an FSB5 this parser accepts\n"); return 1;
	}
	if (argc == 4) {
		printf("%u sample(s)\n", fsb.numSamples);
		for (i = 0; i < fsb.numSamples; i++) {
			const FSB5_Sample *s = &fsb.samples[i];
			printf("  %4u  %5uHz %uch %8u frames  %6.2fs\n", i, s->rate, s->channels,
			       s->frames, s->rate ? (double) s->frames / s->rate : 0.0);
		}
		return 0;
	}
	for (i = 4; i < (unsigned) argc; i++) {
		unsigned idx = (unsigned) atoi(argv[i]);
		FSB5_Decoder *d = NULL;
		char out[1024];
		FILE *w;
		float buf[4096 * 2];
		unsigned ch, rate, written = 0;
		int got;

		if (idx >= fsb.numSamples) { fprintf(stderr, "index %u out of range\n", idx); continue; }
		if (fsb5_decoder_open(&fsb, idx, &d) != FMOD_OK) { fprintf(stderr, "sample %u: decoder refused\n", idx); continue; }
		ch = fsb5_decoder_channels(d); rate = fsb5_decoder_rate(d);
		snprintf(out, sizeof(out), "%s/%04u.wav", argv[3], idx);
		w = fopen(out, "wb");
		if (!w) { fsb5_decoder_close(d); continue; }
		wav_header(w, rate, ch, fsb.samples[idx].frames);
		while ((got = fsb5_decoder_read(d, buf, 4096)) > 0) {
			int k;
			for (k = 0; k < got * (int) ch; k++) {
				float v = buf[k];
				int s;
				if (v > 1.0f) v = 1.0f;
				if (v < -1.0f) v = -1.0f;
				s = (int) (v * 32767.0f);
				fputc(s & 0xff, w); fputc((s >> 8) & 0xff, w);
			}
			written += (unsigned) got;
		}
		/* Rewrite the sizes: frames from the table is the declared length, and what
		 * actually decoded is the truth. A WAV whose header lies is a WAV that other
		 * tools truncate or pad silently. */
		fseek(w, 0, SEEK_SET);
		wav_header(w, rate, ch, written);
		fclose(w);
		fsb5_decoder_close(d);
		printf("  %s  %uHz %uch %u frames (%.2fs)\n", out, rate, ch, written,
		       rate ? (double) written / rate : 0.0);
	}
	fsb5_close(&fsb);
	return 0;
}
