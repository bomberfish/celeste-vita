/* Private first-failure records; callbacks never write files. */
#ifndef CODEC_DIAGNOSTICS_H
#define CODEC_DIAGNOSTICS_H

#include <stdint.h>

enum {
    CODEC_DIAG_OPEN,
    CODEC_DIAG_INDEX,
    CODEC_DIAG_EXTENT,
    CODEC_DIAG_QUEUE,
    CODEC_DIAG_REPOSITION,
    CODEC_DIAG_READ,
    CODEC_DIAG_SOURCE,
    CODEC_DIAG_PRODUCER_OPEN,
    CODEC_DIAG_PRODUCER_WINDOW,
    CODEC_DIAG_SEEK,
    CODEC_DIAG_CLOSE
};

void codec_diagnostic_record(void *state, unsigned stage, int result,
                              uint32_t position, uint32_t requested, uint32_t received);

#endif
