#ifndef VV_GAME_STREAM_TRACE_H
#define VV_GAME_STREAM_TRACE_H

#include <stdio.h>

enum {
    VV_GAME_TRACE_OPEN = 1,
    VV_GAME_TRACE_CLOSE,
    VV_GAME_TRACE_READ,
    VV_GAME_TRACE_SEEK,
    VV_GAME_TRACE_START
};

unsigned vnz_game_trace_begin(unsigned operation, void *handle, unsigned value);
void vnz_game_trace_end(unsigned index, int result, unsigned received, void *handle);
void vnz_game_trace_close(FILE *log);

#endif
