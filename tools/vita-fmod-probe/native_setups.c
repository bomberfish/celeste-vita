/* Borrow setup packets from the owner's loaded FMOD image. Discover the bank's
 * few unique checksums before playback, so callbacks only search this cache. */
#include <psp2/kernel/modulemgr.h>
#include <stdio.h>
#include <string.h>
#include "vnz_vorbis_setup.h"
#include "vnz_vorbis_index.h"

static struct {
    uint32_t crc;
    const unsigned char *packet;
    size_t bytes;
} setups[64];
static unsigned setup_count;

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

int vv_native_setup_lookup(uint32_t crc, const unsigned char **packet, size_t *bytes)
{
    for (unsigned i = 0; i < setup_count; ++i) {
        if (setups[i].crc == crc) {
            *packet = setups[i].packet;
            *bytes = setups[i].bytes;
            return 0;
        }
    }
    return -1;
}

int vv_native_setups_prepare(SceUID module, const char *sources,
                              const vv_fsb_index *index, FILE *log)
{
    SceKernelModuleInfo info = { .size = sizeof(info) };
    if (sceKernelGetModuleInfo(module, &info) < 0)
        return -1;
    vv_setup_region regions[4];
    unsigned count = 0;
    for (unsigned i = 0; i < 4; ++i) {
        const SceKernelSegmentInfo *segment = &info.segments[i];
        if (!segment->vaddr || !(segment->perms & 4) || !segment->filesz)
            continue;
        if (segment->filesz > segment->memsz)
            return -1;
        regions[count++] = (vv_setup_region) {
            segment->vaddr, segment->filesz, (uint32_t) (uintptr_t) segment->vaddr
        };
    }
    setup_count = 0;
    FILE *file = index ? NULL : fopen(sources, "rb");
    if (!index && !file)
        return -1;
    int result = -1;
    unsigned char header[8], record[32];
    if (!index && (fread(header, 1, sizeof(header), file) != sizeof(header) || memcmp(header, "VVS1", 4)))
        goto finished;
    unsigned samples = index ? vv_fsb_index_count(index) : read32(header + 4);
    if (!samples || samples > 65536)
        goto finished;
    for (unsigned sample = 0; sample < samples; ++sample) {
        if (!index && fread(record, 1, sizeof(record), file) != sizeof(record))
            goto finished;
        uint32_t crc = index ? vv_fsb_index_sample(index, sample)->setup_crc : read32(record + 24);
        const unsigned char *packet;
        size_t bytes;
        if (!vv_native_setup_lookup(crc, &packet, &bytes))
            continue;
        if (setup_count == sizeof(setups) / sizeof(setups[0]) ||
            vv_fsb_setup_find32(regions, count, crc, &packet, &bytes))
            goto finished;
        setups[setup_count].crc = crc;
        setups[setup_count].packet = packet;
        setups[setup_count++].bytes = bytes;
        fprintf(log, "native setup crc=%08x bytes=%u\n", crc, (unsigned) bytes);
    }
    if (file && (fgetc(file) != EOF || ferror(file)))
        goto finished;
    fprintf(log, "native setups ready=%u; no setup sidecar reads\n", setup_count);
    result = 0;
finished:
    if (file)
        fclose(file);
    if (result)
        setup_count = 0;
    return result;
}
