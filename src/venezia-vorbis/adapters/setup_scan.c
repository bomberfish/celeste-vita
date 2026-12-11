#include "vnz_vorbis_setup.h"
#include <string.h>

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static const unsigned char *resolve(const vv_setup_region *regions, size_t count,
                                    uint32_t address, uint32_t bytes)
{
    for (size_t i = 0; i < count; ++i) {
        const vv_setup_region *region = &regions[i];
        if (address < region->address)
            continue;
        size_t offset = address - region->address;
        if (offset <= region->bytes && bytes <= region->bytes - offset)
            return region->data + offset;
    }
    return NULL;
}

int vv_fsb_setup_find32(const vv_setup_region *regions, size_t count, uint32_t crc,
                         const unsigned char **packet, size_t *bytes)
{
    if (!packet || !bytes)
        return -1;
    *packet = NULL;
    *bytes = 0;
    if (!regions || !count || !crc)
        return -1;
    for (size_t i = 0; i < count; ++i) {
        if (!regions[i].data || regions[i].bytes > UINT64_C(0x100000000) - regions[i].address)
            return -1;
    }

    const unsigned char *found = NULL;
    size_t found_bytes = 0;
    for (size_t i = 0; i < count; ++i) {
        const vv_setup_region *region = &regions[i];
        if (region->bytes < 12)
            continue;
        size_t first = (4u - (region->address & 3u)) & 3u;
        for (size_t offset = first; offset <= region->bytes - 12; offset += 4) {
            const unsigned char *record = region->data + offset;
            if (read32(record + 8) != crc)
                continue;
            uint32_t length = read32(record + 4);
            if (length < 16 || length > 256 * 1024)
                continue;
            const unsigned char *candidate = resolve(regions, count, read32(record), length);
            if (!candidate || memcmp(candidate, "\x05vorbis", 7))
                continue;
            /* Reject conflicting records instead of guessing a codebook. */
            if (found && (found_bytes != length || memcmp(found, candidate, length)))
                return -1;
            found = candidate;
            found_bytes = length;
        }
    }
    if (!found)
        return -1;
    *packet = found;
    *bytes = found_bytes;
    return 0;
}
