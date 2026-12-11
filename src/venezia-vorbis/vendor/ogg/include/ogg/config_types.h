#ifndef VNZ_OGG_CONFIG_TYPES_H
#define VNZ_OGG_CONFIG_TYPES_H
#include <stdint.h>
typedef int16_t ogg_int16_t;
typedef uint16_t ogg_uint16_t;
#ifdef __MEP__
/* Tremor also passes int pointers to its 32-bit math helpers. */
typedef int ogg_int32_t;
typedef unsigned int ogg_uint32_t;
#else
typedef int32_t ogg_int32_t;
typedef uint32_t ogg_uint32_t;
#endif
typedef int64_t ogg_int64_t;
typedef uint64_t ogg_uint64_t;
#endif
