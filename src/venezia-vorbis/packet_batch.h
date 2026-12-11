/* Internal synchronous packet batching. Containers and firmware stay outside
 * the decoder. Only the owner commits overlap and advances packet sequence. */
#ifndef VV_PACKET_BATCH_H
#define VV_PACKET_BATCH_H

#include "vnz_vorbis.h"
#include "ivorbiscodec.h"

#define VV_BATCH_TASKS 6u
#define VV_BATCH_SCRATCH_BYTES 65536u

typedef struct {
    const uint8_t *data;
    uint32_t bytes;
    int64_t granule;
    int eos;
} vv_encoded_packet;

/* Backend blocks remain valid until the next batch. All workers have joined
 * before return, including when an individual packet fails to synthesize. */
unsigned vv_batch_limit(const vorbis_dsp_state *dsp);
int vv_batch_synthesize(vorbis_dsp_state *dsp, ogg_packet *packets, unsigned count,
                        vorbis_block **blocks, int *statuses);

int vv_decoder_decode_many(vv_decoder *decoder, const vv_encoded_packet *packets,
                           unsigned count, int16_t *pcm, unsigned frames,
                           unsigned *written, unsigned *consumed);

#endif
