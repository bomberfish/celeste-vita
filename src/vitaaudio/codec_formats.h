/* Setup identifiers used by vanilla Celeste. Packets come from the user's FMOD. */
#ifndef CV_CODEC_FORMATS_H
#define CV_CODEC_FORMATS_H

#include <stdint.h>

typedef struct {
    uint32_t crc, channels;
} CodecFormat;

static const CodecFormat codec_formats[] = {
    {0xa4f666fc, 2},
    {0xc55efa16, 1}
};

#define CODEC_FORMAT_COUNT (sizeof(codec_formats) / sizeof(codec_formats[0]))

#endif
