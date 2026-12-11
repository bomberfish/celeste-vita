/* vorbis_setup.c -- loads the Vorbis setup-packet sidecar.
 *
 * Why this file exists (docs/fmod-abi.md 6.5): FSB5 Vorbis streams contain no
 * Vorbis header packets at all.  The identification and comment packets are
 * fully determined by FSB5 metadata and fsb5.c synthesises them.  The setup
 * (codebook) packet is not in the bank -- FMOD stores only a crc32 that
 * identifies which of its built-in setup packets the encoder used, and keeps the
 * packet itself inside its own binary.  There is no way to derive the packet
 * from the crc32.
 *
 * So the packets must be extracted from the *user's own* FMOD library at
 * packaging time and staged beside the banks.  Nothing is redistributed: the
 * sidecar is generated on the user's machine from the user's own files.
 *
 * Measured over all 4969 samples in the user's six banks, Celeste needs exactly
 * two setup packets:
 *     0xC55EFA16  mono   48 kHz   (3983 samples)
 *     0xA4F666FC  stereo 48 kHz   ( 986 samples)
 * The channel count and the crc correlate perfectly, with no exceptions.
 *
 * Sidecar format ("FVVS", little-endian throughout):
 *     0  char     magic[4] = "FVVS"
 *     4  u32      version  = 1
 *     8  u32      count
 *    12  entry[count]:
 *              u32 crc32
 *              u32 blocksizeShort      (power of two, 64..8192)
 *              u32 blocksizeLong       (power of two, >= short)
 *              u32 packetLen
 *              u8  packet[packetLen]   -- the raw Vorbis setup packet,
 *                                         starting with 0x05 'v' 'o' 'r' ...
 *              (no padding; the next entry follows immediately)
 *
 * If the file is missing or malformed we do NOT fall back to silence: fsb5.c
 * returns FMOD_ERR_FORMAT for every sample whose crc32 is unregistered, and the
 * failure is logged once here with the path we looked for.
 */

#include <stdlib.h>
#include <string.h>

#include "fsb5.h"
#include "fmodvita_internal.h"

#define FVVS_MAX_ENTRIES 64u
#define FVVS_MAX_PACKET  (256u * 1024u)

/* Memo of the last FAILED attempt, so a missing sidecar is reported once rather
 * than once per bank.  Deliberately NOT a "have we ever tried" flag: see the
 * comment in fv_load_vorbis_setup_sidecar(). */
static int  g_failed;
static char g_failedPath[1024];

static unsigned int rd32(const unsigned char *p)
{
    return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
           ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

/* Loads one explicit FVVS file.  No once-only guard: registering the same crc
 * twice is harmless (fsb5.c keeps the first) and the caller may have several. */
FMOD_RESULT fv_load_vorbis_setup_file(const char *path)
{
    unsigned char hdr[12];
    unsigned char *blob = NULL;
    unsigned int count, i, off;
    long fsize;
    int fd, loaded = 0;

    if (!path) return FMOD_ERR_INVALID_PARAM;

    fd = fv_open_ro(path);
    if (fd < 0) {
        FV_LOG("vorbis-setup: '%s' not found. FSB5 Vorbis is headerless, so NO "
               "sample can be decoded without it; every playback attempt will "
               "return FMOD_ERR_FORMAT. Generate it from the user's own FMOD "
               "library (see docs/fmod-abi.md 6.5).", path);
        return FMOD_ERR_FILE_NOTFOUND;
    }
    fsize = fv_size(fd);
    if (fsize < 12 || fv_pread(fd, hdr, 12, 0) != 12 ||
        memcmp(hdr, "FVVS", 4) != 0) {
        FV_LOG("vorbis-setup: '%s' is not an FVVS file", path);
        fv_close(fd);
        return FMOD_ERR_FORMAT;
    }
    if (rd32(hdr + 4) != 1u) {
        FV_LOG("vorbis-setup: '%s' version %u unsupported (expected 1)",
               path, rd32(hdr + 4));
        fv_close(fd);
        return FMOD_ERR_VERSION;
    }
    count = rd32(hdr + 8);
    if (count == 0u || count > FVVS_MAX_ENTRIES) {
        FV_LOG("vorbis-setup: '%s' claims %u entries, refusing", path, count);
        fv_close(fd);
        return FMOD_ERR_FILE_BAD;
    }

    if (fsize <= 12) { fv_close(fd); return FMOD_ERR_FILE_BAD; }
    blob = (unsigned char *)malloc((size_t)fsize - 12u);
    if (!blob) { fv_close(fd); return FMOD_ERR_MEMORY; }
    if (fv_pread(fd, blob, (unsigned int)fsize - 12u, 12u) != (int)(fsize - 12)) {
        free(blob); fv_close(fd);
        return FMOD_ERR_FILE_BAD;
    }
    fv_close(fd);

    off = 0u;
    for (i = 0; i < count; i++) {
        unsigned int crc, bsS, bsL, len;
        FMOD_RESULT r;
        if (off + 16u > (unsigned int)fsize - 12u) {
            FV_LOG("vorbis-setup: truncated entry table at entry %u", i);
            break;
        }
        crc = rd32(blob + off + 0);
        bsS = rd32(blob + off + 4);
        bsL = rd32(blob + off + 8);
        len = rd32(blob + off + 12);
        off += 16u;
        if (len == 0u || len > FVVS_MAX_PACKET ||
            off + len > (unsigned int)fsize - 12u) {
            FV_LOG("vorbis-setup: entry %u has a bad packet length %u", i, len);
            break;
        }
        /* A real Vorbis setup packet begins 0x05 "vorbis". Reject anything else
         * rather than feed libvorbis garbage. */
        if (len < 7u || blob[off] != 0x05 || memcmp(blob + off + 1, "vorbis", 6) != 0) {
            FV_LOG("vorbis-setup: entry %u (crc 0x%08x) is not a Vorbis setup "
                   "packet (first byte 0x%02x)", i, crc, blob[off]);
            off += len;
            continue;
        }
        r = fsb5_register_vorbis_setup(crc, blob + off, len, (int)bsS, (int)bsL);
        if (r != FMOD_OK)
            FV_LOG("vorbis-setup: entry %u (crc 0x%08x) rejected: %d", i, crc, r);
        else
            loaded++;
        off += len;
    }
    free(blob);

    FV_LOG("vorbis-setup: registered %d of %u setup packets from '%s'",
           loaded, count, path);
    return loaded > 0 ? FMOD_OK : FMOD_ERR_FILE_BAD;
}

/* Forget the failed-attempt memo.  Called beside fsb5_registry_free() so that a
 * re-initialised system tries the sidecar again instead of inheriting a stale
 * "already failed" verdict. */
void fv_vorbis_setup_forget(void)
{
    g_failed = 0;
    g_failedPath[0] = '\0';
}

/* Derives the sidecar's directory from whichever bank path the game handed us:
 * the sidecar is staged next to the banks so it travels with them.
 *
 * The guard here is the registry's ACTUAL CONTENTS, not a once-per-process flag.
 * That matters: FMOD_Studio_System_Release calls fsb5_registry_free(), which
 * drops every registered setup packet, and Celeste's Audio.Unload/Audio.Init
 * cycle (Everest reload, language change) then re-creates the system and
 * re-loads the banks.  A once-only flag would skip the reload and leave
 * fsb5_decoder_open() returning FMOD_ERR_FORMAT for every sample for the rest of
 * the process's life -- permanently mute, with no error the game can see.  So:
 * populated registry -> nothing to do; empty registry -> load it again. */
FMOD_RESULT fv_load_vorbis_setup_sidecar(const char *bankPath)
{
    char path[1024];
    const char *slash;
    size_t dirLen;
    FMOD_RESULT r;

    if (fsb5_vorbis_setup_count() > 0u) return FMOD_OK;

    if (!bankPath) return FMOD_ERR_INVALID_PARAM;
    slash = strrchr(bankPath, '/');
    dirLen = slash ? (size_t)(slash - bankPath) + 1u : 0u;
    if (dirLen + sizeof("fmod_vorbis_setup.bin") > sizeof(path))
        return FMOD_ERR_INVALID_PARAM;
    memcpy(path, bankPath, dirLen);
    strcpy(path + dirLen, "fmod_vorbis_setup.bin");

    /* Loading six banks from a directory with no sidecar should log once, not
     * six times, and should not re-open a file we know is absent. */
    if (g_failed && strcmp(path, g_failedPath) == 0) return FMOD_ERR_FILE_NOTFOUND;

    r = fv_load_vorbis_setup_file(path);
    if (r == FMOD_OK) {
        fv_vorbis_setup_forget();
    } else {
        g_failed = 1;
        /* strlen(path) < sizeof(g_failedPath) is guaranteed by the check above. */
        strcpy(g_failedPath, path);
    }
    return r;
}
