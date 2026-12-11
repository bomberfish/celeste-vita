#include "setups.h"
#include <psp2/kernel/modulemgr.h>
#include <string.h>

int vv_vita_setups_init(vv_vita_setups *source, SceUID module)
{
    if (!source)
        return -1;
    memset(source, 0, sizeof(*source));
    SceKernelModuleInfo info = {.size = sizeof(info)};
    if (sceKernelGetModuleInfo(module, &info) < 0)
        return -1;
    for (unsigned i = 0; i < 4; ++i) {
        const SceKernelSegmentInfo *segment = &info.segments[i];
        if (!segment->vaddr || !(segment->perms & 4) || !segment->filesz)
            continue;
        if (segment->filesz > segment->memsz) {
            memset(source, 0, sizeof(*source));
            return -1;
        }
        source->regions[source->region_count++] = (vv_setup_region) {
            segment->vaddr, segment->filesz, (uint32_t) (uintptr_t) segment->vaddr
        };
    }
    return source->region_count ? 0 : -1;
}

int vv_vita_setups_lookup(void *context, uint32_t crc,
                          const unsigned char **packet, size_t *bytes)
{
    vv_vita_setups *source = context;
    if (!source || !packet || !bytes)
        return -1;
    for (unsigned i = 0; i < source->packet_count; ++i) {
        if (source->packets[i].crc == crc) {
            *packet = source->packets[i].packet;
            *bytes = source->packets[i].bytes;
            return 0;
        }
    }
    unsigned next = source->packet_count;
    if (next == sizeof(source->packets) / sizeof(source->packets[0]) ||
        vv_fsb_setup_find32(source->regions, source->region_count, crc, packet, bytes))
        return -1;
    source->packets[next].crc = crc;
    source->packets[next].packet = *packet;
    source->packets[next].bytes = *bytes;
    ++source->packet_count;
    return 0;
}
