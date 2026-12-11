#ifndef VNZ_VORBIS_SETUP_H
#define VNZ_VORBIS_SETUP_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const unsigned char *data;
    size_t bytes;
    uint32_t address;
} vv_setup_region;

/* Find a setup packet in an owned 32-bit FMOD image, loaded or file-backed.
 * Records contain a little-endian pointer, byte length and FSB setup checksum.
 * Every pointer/range is checked against the caller's readable regions.
 * Success returns a borrowed packet; its region must remain alive until the
 * decoder consumes it. Cache lookups outside the audio callback when possible.
 * No codebook data or platform addresses are built into this adapter. */
int vv_fsb_setup_find32(const vv_setup_region *regions, size_t count, uint32_t crc,
                         const unsigned char **packet, size_t *bytes);

#ifdef __cplusplus
}
#endif

#endif
