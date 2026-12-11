/* How hot is Celeste's audio authored? A peak survey over real banks.
 *
 * NOT a test -- it asserts nothing and cannot fail. It is a measurement tool, kept
 * because it answers a question that was blocking a decision.
 *
 * THE QUESTION. The port's mixer clips: a Prologue run clipped in 48 of 81 active
 * seconds, running 1% to 50% over full scale with only three to six voices. The
 * obvious response is a master gain, and it was deliberately not applied, because
 * the cause was not established -- and one measurement already cut against the
 * assumption that the mix "should not" clip: a music stem decodes to peak 1.0080,
 * i.e. above full scale on its own, before any summing.
 *
 * One sample is not a distribution though. If most samples sit well below unity,
 * three voices summing to 1.5 needs explaining and something upstream is probably
 * wrong. If a large share sit at or above unity, then clamping is inherent to the
 * material and any player that clamps at unity will do it -- which makes the
 * port's behaviour unremarkable rather than a defect, and makes a master gain a
 * loudness decision rather than a fix.
 *
 * WHAT IT PRINTS. A histogram of per-sample peak amplitude, the share at or above
 * full scale, and the loudest few samples by name. Statistics only: no audio is
 * written, nothing is copied out of the banks, and it reads the player's own files
 * in place.
 *
 * Build and run: src/fmodvita/test/run-host-test.sh (it is built alongside the
 * tests and run only when banks are supplied).
 */

#include "bank.h"
#include "fsb5.h"
#include "fmodvita_internal.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Peak of one decoded sample, or -1 if it could not be decoded. Capped at ten
 * seconds: this walks thousands of samples and the peak of a long music loop is
 * established well before its end. */
static float sample_peak(FSB5 *fsb, unsigned int index, long *framesOut)
{
    FSB5_Decoder *d = NULL;
    float buf[2048 * 2];
    float peak = 0.0f;
    long total = 0;
    unsigned int ch;

    *framesOut = 0;
    if (fsb5_decoder_open(fsb, index, &d) != FMOD_OK)
        return -1.0f;
    ch = fsb5_decoder_channels(d);
    for (;;) {
        int got = fsb5_decoder_read(d, buf, 2048);
        int i, n;
        if (got <= 0)
            break;
        n = got * (int)ch;
        for (i = 0; i < n; i++) {
            float v = buf[i] < 0.0f ? -buf[i] : buf[i];
            if (!(v == v) || v > 1e6f)
                continue;               /* a non-finite sample is a decode fault,
                                         * reported by host_decode_test, not here */
            if (v > peak)
                peak = v;
        }
        total += got;
        if (total > 48000L * 10L)
            break;
    }
    *framesOut = total;
    fsb5_decoder_close(d);
    return peak;
}

#define NBUCKET 8
static const char *BUCKET_LABEL[NBUCKET] = {
    "      < 0.25", "0.25 - 0.50", "0.50 - 0.75", "0.75 - 0.90",
    "0.90 - 0.99", "0.99 - 1.00", "1.00 - 1.10", "     >= 1.10"
};

static int bucket_of(float p)
{
    if (p < 0.25f)  return 0;
    if (p < 0.50f)  return 1;
    if (p < 0.75f)  return 2;
    if (p < 0.90f)  return 3;
    if (p < 0.99f)  return 4;
    if (p < 1.00f)  return 5;
    if (p < 1.10f)  return 6;
    return 7;
}

#define TOPN 6

int main(int argc, char **argv)
{
    const char *dir, *sidecar;
    char path[1024];
    FV_StringTable st;
    FV_Bank *strings = NULL;
    const unsigned char *stdt;
    unsigned int stdtSize = 0;
    int argi;
    long buckets[NBUCKET];
    long decoded = 0, failed = 0, atOrOver = 0;
    float topPeak[TOPN];
    char topName[TOPN][96];
    int i;

    if (argc < 4) {
        fprintf(stderr, "usage: %s <bank dir> <fmod_vorbis_setup.bin> <bank>...\n",
                argv[0]);
        return 2;
    }
    dir = argv[1];
    sidecar = argv[2];

    memset(&st, 0, sizeof(st));
    memset(buckets, 0, sizeof(buckets));
    memset(topPeak, 0, sizeof(topPeak));
    for (i = 0; i < TOPN; i++)
        topName[i][0] = '\0';

    if (fv_load_vorbis_setup_file(sidecar) != FMOD_OK) {
        fprintf(stderr, "could not load the Vorbis setup sidecar '%s'; without it "
                        "no FSB5 sample can be decoded (see docs/fmod-abi.md 6.5)\n",
                sidecar);
        return 1;
    }

    snprintf(path, sizeof(path), "%s/Master Bank.strings.bank", dir);
    if (fv_bank_open(path, NULL, &strings) != FMOD_OK) {
        fprintf(stderr, "could not open the strings bank\n");
        return 1;
    }
    stdt = fv_bank_stdt(strings, &stdtSize);
    fv_strings_parse(stdt, stdtSize, &st);

    for (argi = 3; argi < argc; argi++) {
        FV_Bank *b = NULL;
        unsigned int s;

        snprintf(path, sizeof(path), "%s/%s", dir, argv[argi]);
        if (fv_bank_open(path, &st, &b) != FMOD_OK) {
            printf("  (skipped %s: will not open)\n", argv[argi]);
            continue;
        }
        printf("  %-22s %u samples\n", argv[argi], b->fsb.numSamples);

        for (s = 0; s < b->fsb.numSamples; s++) {
            long frames = 0;
            float p = sample_peak(&b->fsb, s, &frames);
            if (p < 0.0f || frames == 0) {
                failed++;
                continue;
            }
            decoded++;
            buckets[bucket_of(p)]++;
            if (p >= 1.0f)
                atOrOver++;

            if (p > topPeak[TOPN - 1]) {
                int j = TOPN - 1;
                while (j > 0 && topPeak[j - 1] < p) {
                    topPeak[j] = topPeak[j - 1];
                    memcpy(topName[j], topName[j - 1], sizeof(topName[0]));
                    j--;
                }
                topPeak[j] = p;
                snprintf(topName[j], sizeof(topName[0]), "%s #%u",
                         argv[argi], s);
            }
        }
        fv_bank_close(b);
    }

    printf("\n  decoded %ld sample(s), %ld could not be decoded\n", decoded, failed);
    if (decoded == 0)
        return 1;

    printf("\n  peak amplitude distribution\n");
    for (i = 0; i < NBUCKET; i++) {
        long n = buckets[i];
        int bar = (int)((n * 40) / (decoded > 0 ? decoded : 1));
        int k;
        printf("    %s  %6ld  %5.1f%%  ", BUCKET_LABEL[i], n,
               100.0 * (double)n / (double)decoded);
        for (k = 0; k < bar; k++)
            putchar('#');
        putchar('\n');
    }

    printf("\n  at or above full scale: %ld of %ld (%.1f%%)\n",
           atOrOver, decoded, 100.0 * (double)atOrOver / (double)decoded);
    printf("  loudest samples:\n");
    for (i = 0; i < TOPN; i++) {
        if (topName[i][0] != '\0')
            printf("    %.4f  %s\n", topPeak[i], topName[i]);
    }

    fv_bank_close(strings);
    return 0;
}
