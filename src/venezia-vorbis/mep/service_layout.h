/* Shared physical offsets for the ARM provider and retained MeP service. */
#ifndef VV_SERVICE_LAYOUT_H
#define VV_SERVICE_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#define VV_LAYOUT_DESCRIPTOR_OFFSET 0x800u
#define VV_LAYOUT_MAGIC 0x314c5656u
#ifdef VV_ENABLE_PACKET_BATCH
#define VV_LAYOUT_VERSION 2u
#else
#define VV_LAYOUT_VERSION 1u
#endif
#define VV_LAYOUT_IMAGE_BYTES 0x30000u
#define VV_LAYOUT_STACK_OFFSET 0x30000u
#define VV_LAYOUT_STACK_BYTES 0x10000u
#define VV_LAYOUT_WORKSPACE_OFFSET 0x40000u
#define VV_LAYOUT_HEAP_OFFSET 0x41000u
#define VV_LAYOUT_REQUEST_BYTES 0x10000u
#define VV_LAYOUT_PCM_BYTES 0x10000u

#ifdef VV_COMPACT_SERVICE
#define VV_LAYOUT_ARENA_BYTES 0x200000u
#define VV_LAYOUT_REQUEST_OFFSET 0x1e0000u
#define VV_LAYOUT_PCM_OFFSET 0x1f0000u
#else
#define VV_LAYOUT_ARENA_BYTES 0x400000u
#define VV_LAYOUT_REQUEST_OFFSET 0x200000u
#define VV_LAYOUT_PCM_OFFSET 0x300000u
#endif

#define VV_LAYOUT_HEAP_BYTES (VV_LAYOUT_REQUEST_OFFSET - VV_LAYOUT_HEAP_OFFSET)
#ifdef VV_ENABLE_PACKET_BATCH
#ifdef VV_COMPACT_SERVICE
#error "The packet batch experiment requires the 4 MiB layout."
#endif
#define VV_LAYOUT_WORKSPACE_BYTES (VV_LAYOUT_REQUEST_OFFSET + VV_LAYOUT_REQUEST_BYTES - VV_LAYOUT_WORKSPACE_OFFSET)
#define VV_LAYOUT_TASK_OFFSET 0x210000u
#define VV_LAYOUT_TASK_STRIDE 0x24000u
#define VV_LAYOUT_TASK_SCRATCH 0x1000u
#define VV_LAYOUT_TASK_STACK 0x11000u
#else
#define VV_LAYOUT_WORKSPACE_BYTES (VV_LAYOUT_ARENA_BYTES - VV_LAYOUT_WORKSPACE_OFFSET)
#endif
#define VV_LAYOUT_WORDS 13u
#define VV_LAYOUT_VALUES { \
    VV_LAYOUT_MAGIC, VV_LAYOUT_VERSION, VV_LAYOUT_ARENA_BYTES, \
    VV_LAYOUT_IMAGE_BYTES, VV_LAYOUT_STACK_OFFSET, VV_LAYOUT_STACK_BYTES, \
    VV_LAYOUT_WORKSPACE_OFFSET, VV_LAYOUT_HEAP_OFFSET, VV_LAYOUT_HEAP_BYTES, \
    VV_LAYOUT_REQUEST_OFFSET, VV_LAYOUT_REQUEST_BYTES, \
    VV_LAYOUT_PCM_OFFSET, VV_LAYOUT_PCM_BYTES \
}

/* Read bytewise: the embedded image need not have ARM word alignment. */
static inline uint32_t vv_layout_read32(const unsigned char *bytes)
{
    return (uint32_t) bytes[0] | (uint32_t) bytes[1] << 8 |
           (uint32_t) bytes[2] << 16 | (uint32_t) bytes[3] << 24;
}

static inline int vv_service_layout_matches(const void *image, size_t bytes)
{
    if (!image || bytes < VV_LAYOUT_DESCRIPTOR_OFFSET + VV_LAYOUT_WORDS * 4)
        return 0;
    const unsigned char *descriptor = (const unsigned char *) image + VV_LAYOUT_DESCRIPTOR_OFFSET;
    const uint32_t expected[VV_LAYOUT_WORDS] = VV_LAYOUT_VALUES;
#ifndef VV_COMPACT_SERVICE
    /* Retain compatibility with validated 4 MiB images made before the descriptor. */
    if (vv_layout_read32(descriptor) == 0) {
        for (unsigned i = 0; i < VV_LAYOUT_WORDS * 4; ++i) {
            if (descriptor[i])
                return 0;
        }
        return 1;
    }
#endif
    for (unsigned i = 0; i < VV_LAYOUT_WORDS; ++i) {
        if (vv_layout_read32(descriptor + i * 4) != expected[i])
            return 0;
    }
    return 1;
}

#endif
