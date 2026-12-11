#ifndef VNZ_VORBIS_H
#define VNZ_VORBIS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vv_decoder vv_decoder;
typedef struct vv_setup vv_setup;

/* Small, immutable packet-header description for container-side seek scans. */
typedef struct {
    uint8_t block_sizes, mode_count, mode_bits;
    uint8_t block_flags[64];
} vv_packet_modes;

enum {
    VV_OK = 0,
    VV_NEED_OUTPUT = 1,
    VV_INVALID = -1,
    VV_NOMEM = -2,
    VV_BAD_PACKET = -3
};

/* Container-independent Vorbis packets. Headers are identification, comment,
 * and setup, in that order. No FMOD, filesystem, or Vita types cross this API. */
int vv_decoder_create(const uint8_t *headers[3], const uint32_t lengths[3],
                      vv_decoder **out);
/* A prepared setup owns immutable codebooks shared by independent decoders.
 * References are worker-local, not atomic. A decoder retains its own reference. */
int vv_setup_create(const uint8_t *headers[3], const uint32_t lengths[3], vv_setup **out);
void vv_setup_release(vv_setup *setup);
int vv_setup_get_packet_modes(const vv_setup *setup, vv_packet_modes *modes);
int vv_decoder_create_with_setup(vv_setup *setup, vv_decoder **out);
void vv_decoder_destroy(vv_decoder *decoder);
unsigned vv_decoder_channels(const vv_decoder *decoder);
unsigned vv_decoder_rate(const vv_decoder *decoder);

/* Drain pending PCM before submitting another packet. granule_position is -1
 * when unknown. At EOS it permits exact trimming to the container's length. */
int vv_decoder_submit(vv_decoder *decoder, const uint8_t *packet, uint32_t bytes,
                      int64_t granule_position, int end_of_stream);
int vv_decoder_read(vv_decoder *decoder, int16_t *interleaved, unsigned frames);

/* Resets overlap state for a new packet sequence. A seeking adapter must feed
 * the preceding packet for preroll, then discard PCM before its target. */
int vv_decoder_restart(vv_decoder *decoder);

#ifdef __cplusplus
}
#endif
#endif
