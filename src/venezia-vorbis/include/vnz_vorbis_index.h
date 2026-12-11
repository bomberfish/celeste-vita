#ifndef VNZ_VORBIS_INDEX_H
#define VNZ_VORBIS_INDEX_H

#include "vnz_vorbis_fsb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    vv_fsb_source source;
    uint32_t setup_crc;
} vv_fsb_sample;

typedef struct vv_fsb_index vv_fsb_index;

/* Locate one FSB5 in a standalone file or a RIFF/FEV bank's top-level SND
 * chunk. Unknown layouts and multiple sample banks are rejected. */
int vv_fsb_locate(vv_fsb_read_fn read_at, void *context, uint64_t file_bytes,
                   uint64_t *offset, uint64_t *bytes);

/* Read only sample headers and seek metadata, never compressed payloads.
 * FSB does not contain a Vorbis identification header: the caller supplies
 * the block sizes for its encoder profile (0xb8 for the tested FMOD banks).
 * The callback/context must outlive both the index and its opened streams. */
vv_fsb_index *vv_fsb_index_open(vv_fsb_read_fn read_at, void *context,
                               uint64_t offset, uint64_t bytes, uint8_t block_sizes);
unsigned vv_fsb_index_count(const vv_fsb_index *index);
const vv_fsb_sample *vv_fsb_index_sample(const vv_fsb_index *index, unsigned sample);

/* Seekpoint pointers belong to the index; close dependent streams first. */
void vv_fsb_index_close(vv_fsb_index *index);

#ifdef __cplusplus
}
#endif

#endif
