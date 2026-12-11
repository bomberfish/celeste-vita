#ifndef VNZ_TRACE_PACK_H
#define VNZ_TRACE_PACK_H

#include <stddef.h>

/* Lossless storage for diagnostic lines. Records end with zero; unpack adds
 * the original newline. Zero return means malformed input or insufficient space. */
size_t vnz_trace_pack(const char *line, unsigned char *output, size_t capacity);
size_t vnz_trace_unpack(const unsigned char *record, size_t bytes,
                        char *output, size_t capacity);

#endif
