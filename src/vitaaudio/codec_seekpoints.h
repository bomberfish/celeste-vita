/* Private adapter helper: copy an owned Vorbis seek chunk into portable points. */
#ifndef CODEC_SEEKPOINTS_H
#define CODEC_SEEKPOINTS_H

#include "vnz_vorbis_fsb.h"

#define CODEC_SEEKPOINT_BYTES 32768u

int codec_seekpoints_copy(const unsigned char *chunk, size_t bytes, uint32_t crc,
                          const vv_fsb_source *source, vv_fsb_seekpoint **points,
                          unsigned *count);

#endif
