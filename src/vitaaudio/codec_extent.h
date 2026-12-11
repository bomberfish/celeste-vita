/* Determine the untrimmed Vorbis packet extent from a validated FSB source. */
#ifndef CODEC_EXTENT_H
#define CODEC_EXTENT_H
#include "vnz_vorbis_fsb.h"

int codec_encoded_extent(const vv_fsb_source *source, uint32_t *frames);
int codec_encoded_extent_tail(const vv_fsb_source *source, uint32_t *frames,
                               uint32_t *trailing_bytes);
#endif
