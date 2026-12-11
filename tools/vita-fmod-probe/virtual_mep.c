/* One-shot test transport for the native FMOD adapter. This reuses the isolated
 * bridge's temporary firmware patch; it is not a production audio service. */
#include <vitasdk.h>
#include <taihen.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../venezia-vorbis/studio_virtual_probe.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"

static FILE *probe_log;
static SceUID decode_lock = -1;

static void retain_until_reboot(const char *operation, int result)
{
    fprintf(probe_log, "RECOVERY REQUIRED: %s=%08x; retaining allocation\n", operation, result);
    fflush(probe_log);
    fsync(fileno(probe_log));
    for (;;)
        sceKernelDelayThread(1000000);
}

static int decode_fixture(const unsigned char *fixture, size_t bytes,
                           int16_t *pcm, unsigned frames, unsigned channels)
{
    if (!fixture || bytes < 8 || bytes > 0x100000 || !pcm ||
        channels < 1 || channels > 2 || !frames || frames > 0x100000 / (channels * 2))
        return -1;
    if (sceKernelWaitSema(decode_lock, 1, NULL) < 0)
        return -1;

    int result = -1;
    struct {
        void *image;
        unsigned size, entry, decoder, fixture_bytes, repeats;
    } args = {NULL, 0x400000, 0, 1, (unsigned) bytes, 1};
    SceUID block = sceKernelAllocMemBlock("VnzFmodFixture", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                         args.size, NULL);
    if (block < 0 || sceKernelGetMemBlockBase(block, &args.image) < 0)
        goto finished;
    memset(args.image, 0, args.size);
    FILE *file = fopen(ROOT "decoder.elf", "rb");
    if (!file)
        goto finished;
    unsigned length = fread(args.image, 1, 0x30000, file);
    int extra = fgetc(file);
    fclose(file);
    if (length < 52 || extra != EOF || memcmp(args.image, "\177ELF", 4))
        goto finished;
    args.entry = ((uint32_t *) args.image)[6] - 0x20000000;
    if (args.entry >= 0x30000)
        goto finished;
    memcpy((unsigned char *) args.image + 0x200000, fixture, bytes);
    fprintf(probe_log, "MeP decode begin bytes=%u frames=%u channels=%u\n",
            (unsigned) bytes, frames, channels);
    fflush(probe_log);
    fsync(fileno(probe_log));

    /* A blocked module start keeps both the caller and its allocation alive.
     * The runner must require a reboot, never destroy this pending app. */
    SceUID module = taiLoadStartKernelModule(ROOT "smoke.skprx", sizeof(args), &args, 0);
    fprintf(probe_log, "MeP bridge=%08x\n", module);
    if (module < 0)
        goto finished;
    int status = 0;
    int unloaded = taiStopUnloadKernelModule(module, 0, NULL, 0, NULL, &status);
    fprintf(probe_log, "MeP unload=%08x stop=%08x\n", unloaded, status);
    if (unloaded < 0 || status < 0)
        retain_until_reboot("bridge unload", unloaded < 0 ? unloaded : status);

    uint32_t *response = (void *) ((unsigned char *) args.image + 256 + 12);
    if (response[0] != 0x56565031 || response[1] != 0 ||
        response[3] != frames || response[4] != channels || response[7] != 1 ||
        !response[8] || response[9] < 16 || response[9] >= 0x10000)
        goto finished;
    const unsigned char *decoded = (unsigned char *) args.image + 0x300000;
    unsigned pcm_bytes = frames * channels * 2;
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < pcm_bytes; ++i)
        hash = (hash ^ decoded[i]) * 16777619u;
    if (hash != response[6])
        goto finished;
    memcpy(pcm, decoded, pcm_bytes);
    fprintf(probe_log, "MeP decode passed pcm_bytes=%u pcm_fnv=%08x\n", pcm_bytes, hash);
    result = 0;
finished:
    if (block >= 0)
        sceKernelFreeMemBlock(block);
    sceKernelSignalSema(decode_lock, 1);
    return result;
}

int vv_probe_mep_enable(FILE *log)
{
    probe_log = log;
    decode_lock = sceKernelCreateSema("VnzFmodDecode", 0, 1, 1, NULL);
    if (decode_lock < 0)
        return -1;
    vv_studio_virtual_probe_decoder(decode_fixture);
    return 0;
}

void vv_probe_mep_disable(void)
{
    vv_studio_virtual_probe_decoder(NULL);
    if (decode_lock >= 0)
        sceKernelDeleteSema(decode_lock);
    decode_lock = -1;
}
