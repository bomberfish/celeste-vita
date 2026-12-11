/* fsb5.c -- see fsb5.h */

#include <psp2/kernel/processmgr.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vorbis/codec.h>

#include "fsb5.h"
#include "fmodvita_internal.h"

/* ------------------------------------------------------------------------- */
/* little-endian readers                                                     */

static unsigned int rd32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static unsigned long long rd64(const unsigned char *p)
{
    return (unsigned long long)rd32(p) | ((unsigned long long)rd32(p + 4) << 32);
}

/* Time spent in stream reads, and the worst single one. Read and cleared by the
 * mixer's reporting window; see the comment at the read sites. */
static uint64_t g_fsb5ReadUs;
static uint64_t g_fsb5WorstUs;
static unsigned int g_fsb5Reads;

static void fsb5_note_read_us (uint64_t us)
{
    g_fsb5ReadUs += us;
    g_fsb5Reads += 1;
    if (us > g_fsb5WorstUs) g_fsb5WorstUs = us;
}

void fsb5_take_read_stats (uint64_t *total, uint64_t *worst, unsigned int *count)
{
    if (total) *total = g_fsb5ReadUs;
    if (worst) *worst = g_fsb5WorstUs;
    if (count) *count = g_fsb5Reads;
    g_fsb5ReadUs = 0; g_fsb5WorstUs = 0; g_fsb5Reads = 0;
}

static int read_at(int fd, unsigned int off, void *buf, unsigned int len)
{
    unsigned char *p = (unsigned char *)buf;
    if (fv_pread(fd, p, len, off) != (int)len) return 0;
    return 1;
}

/* FSB5 frequency index -> Hz.  Index 0 and anything unknown is rejected. */
static unsigned int freq_of(unsigned int idx)
{
    static const unsigned int t[] = { 0, 8000, 11000, 11025, 16000, 22050,
                                      24000, 32000, 44100, 48000, 96000 };
    return (idx < sizeof(t) / sizeof(t[0])) ? t[idx] : 0;
}

/* ------------------------------------------------------------------------- */
/* container                                                                 */

#define FSB5_HDR_V1 60

FMOD_RESULT fsb5_open(FSB5 *f, int fd, const char *path,
                      unsigned int base, unsigned int size)
{
    unsigned char hdr[FSB5_HDR_V1];
    unsigned int version, numSamples, sampleHdrSize, nameTableSize, dataSize;
    unsigned char *tbl = NULL;
    unsigned int i, o;

    memset(f, 0, sizeof(*f));
    if (size < FSB5_HDR_V1) return FMOD_ERR_FILE_BAD;
    if (!read_at(fd, base, hdr, FSB5_HDR_V1)) return FMOD_ERR_FILE_BAD;
    if (memcmp(hdr, "FSB5", 4) != 0) return FMOD_ERR_FORMAT;

    version       = rd32(hdr + 4);
    numSamples    = rd32(hdr + 8);
    sampleHdrSize = rd32(hdr + 12);
    nameTableSize = rd32(hdr + 16);
    dataSize      = rd32(hdr + 20);
    f->codec      = rd32(hdr + 24);

    /* Only version 1 is produced by the FMOD Studio 1.10 tools that built
     * Celeste's banks; version 0 has an extra u32 and a different header size,
     * and guessing at it would be worse than refusing. */
    if (version != 1) return FMOD_ERR_VERSION;
    if (numSamples == 0 || numSamples > (1u << 20)) return FMOD_ERR_FILE_BAD;
    if ((unsigned long long)FSB5_HDR_V1 + sampleHdrSize + nameTableSize + dataSize
        > (unsigned long long)size)
        return FMOD_ERR_FILE_BAD;

    f->fd         = fd;
    f->path       = path;
    f->base       = base;
    f->dataBase   = base + FSB5_HDR_V1 + sampleHdrSize + nameTableSize;
    f->dataSize   = dataSize;
    f->numSamples = numSamples;

    f->samples = (FSB5_Sample *)calloc(numSamples, sizeof(FSB5_Sample));
    if (!f->samples) return FMOD_ERR_MEMORY;

    tbl = (unsigned char *)malloc(sampleHdrSize ? sampleHdrSize : 1);
    if (!tbl) { fsb5_close(f); return FMOD_ERR_MEMORY; }
    if (!read_at(fd, base + FSB5_HDR_V1, tbl, sampleHdrSize)) {
        free(tbl); fsb5_close(f); return FMOD_ERR_FILE_BAD;
    }

    o = 0;
    for (i = 0; i < numSamples; i++) {
        unsigned long long v;
        unsigned int more;
        FSB5_Sample *s = &f->samples[i];

        if (o + 8 > sampleHdrSize) { free(tbl); fsb5_close(f); return FMOD_ERR_FILE_BAD; }
        v = rd64(tbl + o); o += 8;

        /* Field widths sum to exactly 64: 1 + 4 + 2 + 27 + 30.  The offset is a
         * 27-bit count of 32-byte units, NOT 28 bits of 16-byte units -- the
         * latter steals bit 34 (the low bit of the frame count) and produces a
         * wild offset for every sample with an odd frame count.  Verified over
         * all 4969 samples in the user's six banks: with 27 bits x 32 every
         * sample's u16-prefixed packet run ends inside its slot with 0..31
         * bytes of alignment padding; with 28 bits x 16, 4909 of 4969 overrun. */
        more            = (unsigned int)(v & 1u);
        s->rate         = freq_of((unsigned int)((v >> 1) & 0xf));
        s->channels     = (unsigned char)(((v >> 5) & 3u) + 1u);
        s->dataOffset   = (unsigned int)(((v >> 7) & 0x07ffffffu) * 32u);
        s->frames       = (unsigned int)((v >> 34) & 0x3fffffffu);
        if (s->rate == 0) { free(tbl); fsb5_close(f); return FMOD_ERR_FORMAT; }

        while (more) {
            unsigned int c, csize, ctype;
            if (o + 4 > sampleHdrSize) { free(tbl); fsb5_close(f); return FMOD_ERR_FILE_BAD; }
            c = rd32(tbl + o); o += 4;
            more  = c & 1u;
            csize = (c >> 1) & 0xffffffu;
            ctype = (c >> 25) & 0x7fu;
            if (o + csize > sampleHdrSize) { free(tbl); fsb5_close(f); return FMOD_ERR_FILE_BAD; }
            switch (ctype) {
            case 1: /* CHANNELS  */
                if (csize >= 1) s->channels = tbl[o];
                break;
            case 2: /* FREQUENCY */
                if (csize >= 4) s->rate = rd32(tbl + o);
                break;
            case 4:  /* free comment: a 260-byte source-instrument name
                      * ("Pluck3_02").  Present on 518 samples, playback-
                      * irrelevant, deliberately ignored. */
                break;
            case 11: /* VORBISDATA: u32 crc32, then a granule/byte seek table
                      * we deliberately ignore -- we only ever play forward from
                      * the start, and rewinding restarts the packet stream. */
                if (csize >= 4) { s->vorbisCrc = rd32(tbl + o); s->hasVorbisCrc = 1; }
                break;
            default:
                break;
            }
            o += csize;
        }
    }
    free(tbl);

    /* dataLength: distance to the next sample's offset, last one runs to the end */
    for (i = 0; i < numSamples; i++) {
        unsigned int end = (i + 1 < numSamples) ? f->samples[i + 1].dataOffset : dataSize;
        if (end < f->samples[i].dataOffset) { fsb5_close(f); return FMOD_ERR_FILE_BAD; }
        f->samples[i].dataLength = end - f->samples[i].dataOffset;
    }

    /* name table: u32 offsets[numSamples] then NUL-terminated names, offsets
     * relative to the start of the name table. */
    if (nameTableSize > 4u * numSamples) {
        f->nameBlob = (char *)malloc(nameTableSize + 1);
        if (!f->nameBlob) { fsb5_close(f); return FMOD_ERR_MEMORY; }
        if (!read_at(fd, base + FSB5_HDR_V1 + sampleHdrSize, f->nameBlob, nameTableSize)) {
            fsb5_close(f); return FMOD_ERR_FILE_BAD;
        }
        f->nameBlob[nameTableSize] = 0;
        for (i = 0; i < numSamples; i++) {
            unsigned int no = rd32((unsigned char *)f->nameBlob + 4u * i);
            f->samples[i].name = (no < nameTableSize) ? (f->nameBlob + no) : NULL;
        }
    }
    return FMOD_OK;
}

void fsb5_close(FSB5 *f)
{
    if (!f) return;
    free(f->samples);
    free(f->nameBlob);
    f->samples = NULL;
    f->nameBlob = NULL;
    f->numSamples = 0;
}

int fsb5_find(const FSB5 *f, const char *name)
{
    unsigned int i;
    if (!name) return -1;
    for (i = 0; i < f->numSamples; i++)
        if (f->samples[i].name && strcmp(f->samples[i].name, name) == 0)
            return (int)i;
    return -1;
}

/* ------------------------------------------------------------------------- */
/* Vorbis setup-packet registry                                              */
/*                                                                           */
/* FSB5 Vorbis streams carry no header packets at all.  The identification and
 * comment packets are fully determined by the FSB5 metadata and are synthesised
 * below.  The setup (codebook) packet is not in the bank: FMOD keys it by a
 * crc32 stored in the VORBISDATA chunk and holds the packet itself inside its
 * own binary.  It therefore has to be supplied from outside -- see
 * docs/fmod-abi.md 6.5.  If it is missing we fail loudly rather than emit
 * silence.                                                                  */

typedef struct SetupEntry {
    unsigned int   crc;
    unsigned char *packet;
    unsigned int   len;
    int            bsShort, bsLong;
    struct SetupEntry *next;
} SetupEntry;

static SetupEntry *g_setup;

FMOD_RESULT fsb5_register_vorbis_setup(unsigned int crc, const void *setup,
                                       unsigned int setupLen,
                                       int bsShort, int bsLong)
{
    SetupEntry *e;
    if (!setup || setupLen < 7) return FMOD_ERR_INVALID_PARAM;
    /* blocksizes must be powers of two in [64, 8192] and short <= long */
    if (bsShort < 64 || bsLong > 8192 || bsShort > bsLong) return FMOD_ERR_INVALID_PARAM;
    if ((bsShort & (bsShort - 1)) || (bsLong & (bsLong - 1))) return FMOD_ERR_INVALID_PARAM;

    for (e = g_setup; e; e = e->next)
        if (e->crc == crc) return FMOD_OK;   /* first registration wins */

    e = (SetupEntry *)calloc(1, sizeof(*e));
    if (!e) return FMOD_ERR_MEMORY;
    e->packet = (unsigned char *)malloc(setupLen);
    if (!e->packet) { free(e); return FMOD_ERR_MEMORY; }
    memcpy(e->packet, setup, setupLen);
    e->crc = crc; e->len = setupLen; e->bsShort = bsShort; e->bsLong = bsLong;
    e->next = g_setup;
    g_setup = e;
    return FMOD_OK;
}

static SetupEntry *setup_find(unsigned int crc)
{
    SetupEntry *e;
    for (e = g_setup; e; e = e->next) if (e->crc == crc) return e;
    return NULL;
}

int fsb5_have_vorbis_setup(unsigned int crc) { return setup_find(crc) != NULL; }

unsigned int fsb5_vorbis_setup_count(void)
{
    unsigned int n = 0;
    SetupEntry *e;
    for (e = g_setup; e; e = e->next) n++;
    return n;
}

void fsb5_registry_free(void)
{
    while (g_setup) {
        SetupEntry *n = g_setup->next;
        free(g_setup->packet);
        free(g_setup);
        g_setup = n;
    }
}

/* ------------------------------------------------------------------------- */
/* streaming decoder                                                         */

#define FSB5_IO_BUF 8192

struct FSB5_Decoder {
    FSB5        *fsb;
    int          fd;            /* private fd: the mixer thread must not share
                                 * the bank's load-time descriptor's seek pos  */
    unsigned int index;
    unsigned int channels;
    unsigned int rate;

    /* packet stream: sample data is a run of raw Vorbis audio packets, each
     * prefixed by a little-endian u16 byte count. */
    unsigned int streamBase;    /* absolute file offset of the first prefix */
    unsigned int streamLen;
    unsigned int streamPos;     /* bytes consumed from the sample's data     */
    /* Sequential read cache over the sample's data.
     *
     * MEASURED REASON. Packet fetch did TWO card reads per Vorbis packet -- one of
     * them 2 bytes for the length field -- on the mixer thread inside a 21.3 ms
     * output deadline. On hardware that was **88-96 reads and 45-64 ms of card I/O
     * per second**, with a worst single read of 8 ms, against missed deadlines of
     * 36-39 ms. Reads here are strictly sequential (streamPos only advances, and
     * rewind resets it), so one buffer holding an absolute-offset window collapses
     * those into a handful of refills.
     *
     * 8 KiB per decoder, allocated on first use. That is memory this port does not
     * have much of (runs reach a level with ~4 MiB free in USER_RW), which is why it
     * is 8 KiB and not 64. */
    unsigned char *rbuf;
    unsigned int   rbufCap;     /* bytes allocated                           */
    unsigned int   rbufOff;     /* absolute file offset of rbuf[0]           */
    unsigned int   rbufLen;     /* valid bytes in rbuf, 0 = empty            */

    unsigned char *io;          /* read buffer for one packet                */
    unsigned int   ioCap;

    vorbis_info      vi;
    vorbis_comment   vc;
    vorbis_dsp_state vd;
    vorbis_block     vb;
    int              haveDsp;
    long             packetno;

    /* pcm carried over from the last vorbis_synthesis_blockin */
    int eof;
};

static void build_ident(unsigned char *p, unsigned int channels,
                        unsigned int rate, int bsShort, int bsLong)
{
    int l0 = 0, l1 = 0, v;
    for (v = bsShort; v > 1; v >>= 1) l0++;
    for (v = bsLong;  v > 1; v >>= 1) l1++;
    p[0] = 0x01; memcpy(p + 1, "vorbis", 6);
    p[7] = p[8] = p[9] = p[10] = 0;                 /* vorbis_version = 0     */
    p[11] = (unsigned char)channels;
    p[12] = (unsigned char)(rate & 0xff);
    p[13] = (unsigned char)((rate >> 8) & 0xff);
    p[14] = (unsigned char)((rate >> 16) & 0xff);
    p[15] = (unsigned char)((rate >> 24) & 0xff);
    memset(p + 16, 0, 4);                            /* bitrate_maximum = 0   */
    memset(p + 20, 0, 4);                            /* bitrate_nominal = 0   */
    memset(p + 24, 0, 4);                            /* bitrate_minimum = 0   */
    p[28] = (unsigned char)((l0 & 0x0f) | ((l1 & 0x0f) << 4));
    p[29] = 0x01;                                    /* framing flag          */
}

static int headerin(FSB5_Decoder *d, unsigned char *buf, long bytes, int bos, long no)
{
    ogg_packet op;
    memset(&op, 0, sizeof(op));
    op.packet = buf;
    op.bytes = bytes;
    op.b_o_s = bos;
    op.e_o_s = 0;
    op.granulepos = 0;
    op.packetno = no;
    return vorbis_synthesis_headerin(&d->vi, &d->vc, &op);
}

FMOD_RESULT fsb5_decoder_open(FSB5 *f, unsigned int index, FSB5_Decoder **out)
{
    FSB5_Decoder *d;
    FSB5_Sample *s;
    SetupEntry *se;
    unsigned char ident[30];
    static const unsigned char comment[] = {
        0x03, 'v','o','r','b','i','s', 0,0,0,0, /* vendor length 0 */
        0,0,0,0,                                /* comment count 0 */
        0x01                                    /* framing flag    */
    };

    *out = NULL;
    if (!f || index >= f->numSamples) return FMOD_ERR_INVALID_PARAM;
    if (f->codec != FSB5_CODEC_VORBIS) return FMOD_ERR_FORMAT;

    s = &f->samples[index];
    if (!s->hasVorbisCrc) return FMOD_ERR_FORMAT;
    se = setup_find(s->vorbisCrc);
    if (!se) {
        /* Honest failure: without the setup packet there is no way to decode
         * this sample.  Do not pretend it played. */
        FV_LOG("fsb5: no Vorbis setup packet registered for crc 0x%08x "
               "(sample %u '%s') -- see docs/fmod-abi.md 6.5",
               s->vorbisCrc, index, s->name ? s->name : "?");
        return FMOD_ERR_FORMAT;
    }

    d = (FSB5_Decoder *)calloc(1, sizeof(*d));
    if (!d) return FMOD_ERR_MEMORY;
    d->fd = fv_open_ro(f->path);
    if (d->fd < 0) { free(d); return FMOD_ERR_FILE_NOTFOUND; }
    d->fsb = f;
    d->index = index;
    d->channels = s->channels;
    d->rate = s->rate;
    d->streamBase = f->dataBase + s->dataOffset;
    d->streamLen = s->dataLength;
    d->ioCap = FSB5_IO_BUF;
    d->io = (unsigned char *)malloc(d->ioCap);
    if (!d->io) { fv_close(d->fd); free(d); return FMOD_ERR_MEMORY; }

    vorbis_info_init(&d->vi);
    vorbis_comment_init(&d->vc);

    build_ident(ident, s->channels, s->rate, se->bsShort, se->bsLong);
    if (headerin(d, ident, sizeof(ident), 1, 0) < 0 ||
        headerin(d, (unsigned char *)comment, sizeof(comment), 0, 1) < 0 ||
        headerin(d, se->packet, (long)se->len, 0, 2) < 0) {
        FV_LOG("fsb5: Vorbis header reconstruction rejected for crc 0x%08x", s->vorbisCrc);
        vorbis_comment_clear(&d->vc);
        vorbis_info_clear(&d->vi);
        fv_close(d->fd); free(d->io); free(d);
        return FMOD_ERR_FORMAT;
    }
    if (vorbis_synthesis_init(&d->vd, &d->vi) != 0) {
        vorbis_comment_clear(&d->vc);
        vorbis_info_clear(&d->vi);
        fv_close(d->fd); free(d->io); free(d);
        return FMOD_ERR_FORMAT;
    }
    vorbis_block_init(&d->vd, &d->vb);
    d->haveDsp = 1;
    d->packetno = 3;
    /* vi.channels is authoritative once the real headers are in. */
    if (d->vi.channels > 0) d->channels = (unsigned int)d->vi.channels;
    if (d->vi.rate > 0) d->rate = (unsigned int)d->vi.rate;

    *out = d;
    return FMOD_OK;
}

void fsb5_decoder_close(FSB5_Decoder *d)
{
    if (!d) return;
    if (d->haveDsp) {
        vorbis_block_clear(&d->vb);
        vorbis_dsp_clear(&d->vd);
    }
    vorbis_comment_clear(&d->vc);
    vorbis_info_clear(&d->vi);
    fv_close(d->fd);
    free(d->io);
    free(d->rbuf);      /* the sequential read cache, 8 KiB when it was used */
    free(d);
}

unsigned int fsb5_decoder_channels(const FSB5_Decoder *d) { return d ? d->channels : 0; }
unsigned int fsb5_decoder_rate(const FSB5_Decoder *d) { return d ? d->rate : 0; }

/* Pull the next audio packet into d->io.  Returns its length, 0 at end. */
#define FSB5_RBUF_BYTES 8192u

/* Read `len` bytes at absolute offset `off` through the decoder's sequential cache.
 * Falls back to a direct read for anything larger than the cache. Returns 1 on
 * success. */
static int stream_read (FSB5_Decoder *d, unsigned int off, void *dst,
                        unsigned int len)
{
    unsigned int end = off + len;

    if (len == 0) return 1;

    if (d->rbufLen != 0 && off >= d->rbufOff &&
        end <= d->rbufOff + d->rbufLen) {
        memcpy (dst, d->rbuf + (off - d->rbufOff), len);
        return 1;
    }

    if (len > FSB5_RBUF_BYTES) {
        /* Bigger than the cache: read it straight through rather than thrashing. */
        uint64_t t0 = (uint64_t) sceKernelGetSystemTimeWide ();
        int ok = read_at (d->fd, off, dst, len);
        fsb5_note_read_us ((uint64_t) sceKernelGetSystemTimeWide () - t0);
        return ok;
    }

    if (d->rbuf == NULL) {
        d->rbuf = (unsigned char *) malloc (FSB5_RBUF_BYTES);
        if (d->rbuf == NULL) {
            uint64_t t0 = (uint64_t) sceKernelGetSystemTimeWide ();
            int ok = read_at (d->fd, off, dst, len);
            fsb5_note_read_us ((uint64_t) sceKernelGetSystemTimeWide () - t0);
            return ok;                       /* no cache: correct, just slower */
        }
        d->rbufCap = FSB5_RBUF_BYTES;
    }

    /* Refill from `off`. Never read past the end of this sample's data, so the
     * cache cannot serve bytes belonging to another sample in the same bank. */
    {
        unsigned int want = d->rbufCap;
        unsigned int limit = d->streamBase + d->streamLen;
        uint64_t t0;
        int ok;

        if (off >= limit) return 0;
        if (off + want > limit) want = limit - off;
        if (want < len) return 0;            /* the request runs past the sample */

        t0 = (uint64_t) sceKernelGetSystemTimeWide ();
        ok = read_at (d->fd, off, d->rbuf, want);
        fsb5_note_read_us ((uint64_t) sceKernelGetSystemTimeWide () - t0);
        if (!ok) { d->rbufLen = 0; return 0; }
        d->rbufOff = off;
        d->rbufLen = want;
        memcpy (dst, d->rbuf, len);
        return 1;
    }
}

static int next_packet(FSB5_Decoder *d)
{
    unsigned char lenb[2];
    unsigned int len;

    if (d->streamPos + 2 > d->streamLen) return 0;
    /* HOW LONG DO THESE TWO CARD READS TAKE?
     *
     * This function runs on the mixer thread, inside a 21.3 ms output deadline, and
     * it performs TWO reads per Vorbis packet -- one of **2 bytes** for the length
     * field, then the payload. The mixer reports missed deadlines of up to 37 ms in a
     * clean run, which is exactly the shape of synchronous card I/O.
     *
     * That is a hypothesis, and buffering was already tried elsewhere in this port
     * today (three attempts under mono_w32file_read) for no measurable gain. So the
     * cost is measured here first rather than assumed: if these reads are cheap, the
     * deadline misses are scheduling and buffering would be wasted work. */
    if (!stream_read (d, d->streamBase + d->streamPos, lenb, 2)) return -1;
    len = (unsigned int)lenb[0] | ((unsigned int)lenb[1] << 8);
    d->streamPos += 2;
    if (len == 0) return 0;
    if (d->streamPos + len > d->streamLen) return -1;
    if (len > d->ioCap) {
        unsigned char *n = (unsigned char *)realloc(d->io, len);
        if (!n) return -1;
        d->io = n; d->ioCap = len;
    }
    if (!stream_read (d, d->streamBase + d->streamPos, d->io, len)) return -1;
    d->streamPos += len;
    return (int)len;
}

int fsb5_decoder_read(FSB5_Decoder *d, float *dst, int frames)
{
    int produced = 0;
    unsigned int ch;

    if (!d || !dst || frames <= 0) return 0;
    ch = d->channels;

    while (produced < frames) {
        float **pcm;
        int avail = vorbis_synthesis_pcmout(&d->vd, &pcm);
        if (avail > 0) {
            int want = frames - produced;
            int n = (avail < want) ? avail : want;
            unsigned int c;
            int i;
            for (c = 0; c < ch; c++) {
                const float *src = pcm[c];
                float *o = dst + (unsigned int)produced * ch + c;
                for (i = 0; i < n; i++) o[(unsigned int)i * ch] = src[i];
            }
            vorbis_synthesis_read(&d->vd, n);
            produced += n;
            continue;
        }
        if (d->eof) break;
        {
            int len = next_packet(d);
            ogg_packet op;
            if (len < 0) return -1;
            if (len == 0) { d->eof = 1; break; }
            memset(&op, 0, sizeof(op));
            op.packet = d->io;
            op.bytes = len;
            op.granulepos = -1;
            op.packetno = d->packetno++;
            if (vorbis_synthesis(&d->vb, &op) == 0)
                vorbis_synthesis_blockin(&d->vd, &d->vb);
            /* A packet libvorbis rejects is skipped: FSB5 streams occasionally
             * begin with a partial first block.  Persistent failure ends as EOF
             * via the streamPos bound rather than looping. */
        }
    }
    return produced;
}

FMOD_RESULT fsb5_decoder_rewind(FSB5_Decoder *d)
{
    if (!d) return FMOD_ERR_INVALID_PARAM;
    /* Restart the packet stream.  A full synthesis reset is the only correct way
     * to do this without the seek table; the first block after a restart is
     * discarded by libvorbis on its own. */
    if (d->haveDsp) {
        vorbis_block_clear(&d->vb);
        vorbis_dsp_clear(&d->vd);
        if (vorbis_synthesis_init(&d->vd, &d->vi) != 0) { d->haveDsp = 0; return FMOD_ERR_INTERNAL; }
        vorbis_block_init(&d->vd, &d->vb);
    }
    d->streamPos = 0;
    d->rbufLen = 0;      /* the window no longer matches where we are reading */
    d->packetno = 3;
    d->eof = 0;
    return FMOD_OK;
}
