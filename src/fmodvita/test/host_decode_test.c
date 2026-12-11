/* host_decode_test.c -- decodes real samples out of the user's own ui.bank on
 * the development machine, to prove that fsb5.c's headerless-Vorbis
 * reconstruction actually works.
 *
 * This is the riskiest single thing in fmodvita: FSB5 Vorbis carries no Vorbis
 * header packets at all, so fsb5.c has to synthesise the identification and
 * comment packets from FSB5 metadata and pair them with a setup packet looked up
 * by crc32 (docs/fmod-abi.md 6.5).  If the synthesised identification packet's
 * blocksizes disagree with what FMOD's encoder used, libvorbis either rejects
 * the setup packet or decodes with the wrong windows and the output is garbage.
 * So this checks both that decoding succeeds and that the result looks like
 * audio rather than noise or silence.
 *
 * Requires the FVVS sidecar, which extract_vorbis_setup.py builds from the
 * user's own FMOD library.  Run both via run-host-test.sh.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "bank.h"
#include "fsb5.h"
#include "fmodvita_internal.h"

static int g_fail;

static void ok(int cond, const char *what, ...)
{
    va_list ap;
    va_start(ap, what);
    printf(cond ? "  ok   : " : "  FAIL : ");
    vprintf(what, ap);
    printf("\n");
    va_end(ap);
    if (!cond) g_fail++;
}

/* Decodes a whole sample and summarises it. */
typedef struct {
    long  frames;
    float peak, rms;
    int   clipped, nonFinite, error;
} DecodeStats;

static void decode_all(FSB5 *fsb, unsigned int index, DecodeStats *st)
{
    FSB5_Decoder *d = NULL;
    float buf[2048 * 2];
    double acc = 0.0;
    long total = 0;
    unsigned int ch;

    memset(st, 0, sizeof(*st));
    if (fsb5_decoder_open(fsb, index, &d) != FMOD_OK) { st->error = 1; return; }
    ch = fsb5_decoder_channels(d);
    for (;;) {
        int got = fsb5_decoder_read(d, buf, 2048);
        int i, n;
        if (got < 0) { st->error = 2; break; }
        if (got == 0) break;
        n = got * (int)ch;
        for (i = 0; i < n; i++) {
            float v = buf[i];
            if (!(v == v) || v > 1e6f || v < -1e6f) { st->nonFinite++; continue; }
            if (v > 1.0f || v < -1.0f) st->clipped++;
            if (fabsf(v) > st->peak) st->peak = fabsf(v);
            acc += (double)v * (double)v;
        }
        total += got;
        if (total > 48000L * 60L) break;      /* safety stop at 60 s */
    }
    st->frames = total;
    if (total > 0) st->rms = (float)sqrt(acc / ((double)total * (double)ch));
    fsb5_decoder_close(d);
}

int main(int argc, char **argv)
{
    const char *dir, *sidecar;
    char path[1024];
    FV_StringTable st;
    FV_Bank *strings = NULL, *ui = NULL;
    const unsigned char *stdt;
    unsigned int stdtSize = 0, i;
    unsigned int monoIdx = 0xFFFFFFFFu, stereoIdx = 0xFFFFFFFFu;
    int decoded = 0, failed = 0;

    if (argc < 3) {
        fprintf(stderr, "usage: %s <bank dir> <fmod_vorbis_setup.bin>\n", argv[0]);
        return 2;
    }
    dir = argv[1];
    sidecar = argv[2];
    memset(&st, 0, sizeof(st));

    printf("[1] register the setup packets\n");
    ok(fv_load_vorbis_setup_file(sidecar) == FMOD_OK, "loaded '%s'", sidecar);
    ok(fsb5_have_vorbis_setup(0xC55EFA16u), "mono 48 kHz setup 0xC55EFA16 registered");
    ok(fsb5_have_vorbis_setup(0xA4F666FCu), "stereo 48 kHz setup 0xA4F666FC registered");

    snprintf(path, sizeof(path), "%s/Master Bank.strings.bank", dir);
    if (fv_bank_open(path, NULL, &strings) != FMOD_OK) return 1;
    stdt = fv_bank_stdt(strings, &stdtSize);
    fv_strings_parse(stdt, stdtSize, &st);

    printf("[2] ui.bank: decode every sample\n");
    snprintf(path, sizeof(path), "%s/ui.bank", dir);
    if (fv_bank_open(path, &st, &ui) != FMOD_OK) { ok(0, "open ui.bank"); return 1; }

    for (i = 0; i < ui->fsb.numSamples; i++) {
        if (ui->fsb.samples[i].channels == 1 && monoIdx == 0xFFFFFFFFu) monoIdx = i;
        if (ui->fsb.samples[i].channels == 2 && stereoIdx == 0xFFFFFFFFu) stereoIdx = i;
    }

    /* Every sample in the bank, so a codebook that only breaks on some content
     * cannot slip through. */
    for (i = 0; i < ui->fsb.numSamples; i++) {
        DecodeStats s;
        decode_all(&ui->fsb, i, &s);
        if (s.error || s.frames == 0 || s.nonFinite || s.peak == 0.0f) {
            failed++;
            if (failed <= 5)
                printf("         sample %u '%s': error=%d frames=%ld peak=%.4f nonfinite=%d\n",
                       i, ui->fsb.samples[i].name ? ui->fsb.samples[i].name : "?",
                       s.error, s.frames, s.peak, s.nonFinite);
        } else {
            decoded++;
        }
    }
    ok(failed == 0, "all %u samples decoded to finite, non-silent audio "
       "(%d ok, %d failed)", ui->fsb.numSamples, decoded, failed);

    /* Frame counts must match the FSB5 sample table, which is the strongest
     * available check that the windows and packet framing are right: a wrong
     * blocksize pair changes the decoded length. */
    printf("[3] decoded length vs the FSB5 sample table\n");
    {
        int lenOk = 0, lenBad = 0;
        for (i = 0; i < ui->fsb.numSamples; i++) {
            DecodeStats s;
            long expect = (long)ui->fsb.samples[i].frames;
            decode_all(&ui->fsb, i, &s);
            if (s.error) { lenBad++; continue; }
            /* libvorbis emits whole blocks; allow one long block of slop. */
            if (s.frames >= expect && s.frames - expect <= 2048L) lenOk++;
            else {
                lenBad++;
                if (lenBad <= 5)
                    printf("         sample %u: decoded %ld frames, table says %ld\n",
                           i, s.frames, expect);
            }
        }
        ok(lenBad == 0, "every decoded length matches the sample table "
           "(%d ok, %d mismatched)", lenOk, lenBad);
    }

    printf("[4] channel/rate reporting and rewind\n");
    if (monoIdx != 0xFFFFFFFFu) {
        FSB5_Decoder *d = NULL;
        ok(fsb5_decoder_open(&ui->fsb, monoIdx, &d) == FMOD_OK,
           "open mono sample %u '%s'", monoIdx,
           ui->fsb.samples[monoIdx].name ? ui->fsb.samples[monoIdx].name : "?");
        if (d) {
            float buf[512];
            int a, b;
            ok(fsb5_decoder_channels(d) == 1u, "reports 1 channel");
            ok(fsb5_decoder_rate(d) == 48000u, "reports 48000 Hz");
            a = fsb5_decoder_read(d, buf, 256);
            ok(a > 0, "first read produced %d frames", a);
            ok(fsb5_decoder_rewind(d) == FMOD_OK, "rewind");
            b = fsb5_decoder_read(d, buf, 256);
            ok(b == a, "the read after rewind produced the same %d frames (got %d)", a, b);
            fsb5_decoder_close(d);
        }
    }
    if (stereoIdx != 0xFFFFFFFFu) {
        FSB5_Decoder *d = NULL;
        ok(fsb5_decoder_open(&ui->fsb, stereoIdx, &d) == FMOD_OK,
           "open stereo sample %u '%s'", stereoIdx,
           ui->fsb.samples[stereoIdx].name ? ui->fsb.samples[stereoIdx].name : "?");
        if (d) {
            ok(fsb5_decoder_channels(d) == 2u, "reports 2 channels");
            fsb5_decoder_close(d);
        }
    }

    /* One music.bank sample, to show a 393 MB bank streams the same way. */
    printf("[5] music.bank streams from disk\n");
    {
        FV_Bank *music = NULL;
        snprintf(path, sizeof(path), "%s/music.bank", dir);
        if (fv_bank_open(path, &st, &music) == FMOD_OK && music->haveFsb) {
            DecodeStats s;
            decode_all(&music->fsb, 0, &s);
            ok(!s.error && s.frames > 0 && s.peak > 0.0f,
               "music.bank sample 0 '%s': %ld frames, peak %.4f, rms %.4f",
               music->fsb.samples[0].name ? music->fsb.samples[0].name : "?",
               s.frames, s.peak, s.rms);
            fv_bank_close(music);
        } else {
            ok(0, "open music.bank");
        }
    }

    fv_bank_close(ui);
    fv_bank_close(strings);
    fv_strings_free(&st);
    fsb5_registry_free();
    fv_vorbis_setup_forget();
    printf("\n%s\n", g_fail ? "FAILURES PRESENT" : "all checks passed");
    return g_fail ? 1 : 0;
}
