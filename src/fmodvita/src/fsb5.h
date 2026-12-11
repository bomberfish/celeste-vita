/* fsb5.h -- FSB5 sample container reader + headerless-Vorbis decoder.
 *
 * Celeste's six FMOD banks all embed exactly one FSB5 (version 1, mode 15 =
 * Vorbis, 48 kHz, mono or stereo).  See docs/fmod-abi.md section 6.3/6.5 for the
 * on-disk layout and for why the Vorbis setup packet has to come from outside
 * the bank.
 *
 * Nothing here loads sample data eagerly: music.bank alone is 393 MB against
 * ~340 MB of usable RAM, so every decoder streams from the file descriptor.
 */
#ifndef FMODVITA_FSB5_H
#define FMODVITA_FSB5_H

#include "fmod.h"

#define FSB5_CODEC_VORBIS 15

typedef struct FSB5_Sample {
    unsigned int  dataOffset;   /* byte offset within the FSB5 sample-data area */
    unsigned int  dataLength;   /* derived from the next sample's offset        */
    unsigned int  frames;       /* sample (frame) count                        */
    unsigned int  rate;         /* Hz                                          */
    unsigned int  vorbisCrc;    /* VORBISDATA crc32 -> setup-packet registry    */
    unsigned char channels;
    unsigned char hasVorbisCrc;
    const char   *name;         /* points into FSB5.nameBlob, may be NULL      */
} FSB5_Sample;

typedef struct FSB5 {
    int           fd;           /* borrowed load-time fd; the owning bank closes it */
    const char   *path;         /* borrowed; decoders open their own fd on it       */
    unsigned int  base;         /* absolute file offset of "FSB5"      */
    unsigned int  dataBase;     /* absolute file offset of sample data  */
    unsigned int  dataSize;
    unsigned int  numSamples;
    unsigned int  codec;
    FSB5_Sample  *samples;
    char         *nameBlob;
} FSB5;

/* Parses the header, sample table and name table.  Does not read sample data. */
FMOD_RESULT fsb5_open(FSB5 *f, int fd, const char *path,
                      unsigned int base, unsigned int size);
void        fsb5_close(FSB5 *f);
int         fsb5_find(const FSB5 *f, const char *name); /* -1 if absent */

/* ---- Vorbis setup-packet registry (see docs/fmod-abi.md 6.5) ------------ */
FMOD_RESULT fsb5_register_vorbis_setup(unsigned int crc32,
                                       const void *setup, unsigned int setupLen,
                                       int blocksizeShort, int blocksizeLong);
int         fsb5_have_vorbis_setup(unsigned int crc32);
/* How many setup packets are currently registered.  vorbis_setup.c guards the
 * sidecar load on this rather than on a once-only flag, because the registry is
 * dropped by fsb5_registry_free() on System_Release and has to be repopulated
 * if the game re-initialises (Celeste's Audio.Unload/Audio.Init cycle). */
unsigned int fsb5_vorbis_setup_count(void);
void        fsb5_registry_free(void);

/* ---- streaming decoder ------------------------------------------------- */
typedef struct FSB5_Decoder FSB5_Decoder;

/* FMOD_ERR_FORMAT if the sample's setup packet has not been registered. */
FMOD_RESULT fsb5_decoder_open(FSB5 *f, unsigned int index, FSB5_Decoder **out);
void        fsb5_decoder_close(FSB5_Decoder *d);
/* Interleaved float output.  Returns frames produced, 0 at end of sample,
 * negative on a decode error. */
int         fsb5_decoder_read(FSB5_Decoder *d, float *dst, int frames);
FMOD_RESULT fsb5_decoder_rewind(FSB5_Decoder *d);
unsigned int fsb5_decoder_channels(const FSB5_Decoder *d);
unsigned int fsb5_decoder_rate(const FSB5_Decoder *d);

#endif /* FMODVITA_FSB5_H */
