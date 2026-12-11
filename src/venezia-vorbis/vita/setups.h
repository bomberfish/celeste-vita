#ifndef VV_VITA_SETUPS_H
#define VV_VITA_SETUPS_H

#include "vnz_vorbis_setup.h"
#include <psp2/types.h>

typedef struct {
    vv_setup_region regions[4];
    size_t region_count;
    struct {
        uint32_t crc;
        const unsigned char *packet;
        size_t bytes;
    } packets[64];
    unsigned packet_count;
} vv_vita_setups;

/* Borrow readable segments from the caller's loaded module. Lookup is for
 * serial bank preparation, not concurrent playback. Keep the module loaded
 * until every bank/decoder borrowing its setup packets has closed. */
int vv_vita_setups_init(vv_vita_setups *source, SceUID module);
int vv_vita_setups_lookup(void *context, uint32_t crc,
                          const unsigned char **packet, size_t *bytes);

#endif
