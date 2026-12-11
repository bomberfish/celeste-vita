/* First full-decoder hardware test: one trusted VVP1 fixture per invocation.
 * Image layout: code [0,256 KiB), arena [256 KiB,2 MiB), fixture at 2 MiB,
 * PCM at 3 MiB. This test transport is not the eventual streaming API. */
#include "vnz_vorbis.h"
#include "vv_trace.h"
#include "service_layout.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#ifdef VV_ENABLE_IVC2_PCM
#include "pcm_ivc2.h"
#endif

#ifdef VV_ENABLE_PACKET_BATCH
#include "packet_batch_mep.h"
#include "../packet_batch.h"
typedef vv_mep_memory Memory;
#else
typedef struct { void *physical; unsigned size; void *mapped; } Memory;
#endif
void vv_arena_init(void *, size_t);
size_t vv_arena_peak(void);

#if !defined(VV_ENABLE_JOB_FIXTURE) && !defined(VV_ENABLE_JOB_SERVICE)
static unsigned read32(const unsigned char *p)
{
    return p[0] | (unsigned) p[1] << 8 | (unsigned) p[2] << 16 | (unsigned) p[3] << 24;
}

static const unsigned char *take(const unsigned char **cursor,
                                 const unsigned char *end, unsigned *size)
{
    if ((size_t) (end - *cursor) < 4)
        return NULL;
    *size = read32(*cursor);
    *cursor += 4;
    if (*size > (size_t) (end - *cursor))
        return NULL;
    const unsigned char *data = *cursor;
    *cursor += *size;
    return data;
}

/* No firmware mapping helpers may run on the decoder stack: opening or
 * closing its own range could invalidate live frames and return addresses. */
void vv_fixture_decode(uint32_t *result, unsigned char *workspace_memory)
{
    unsigned fixture_bytes = result[2];
    unsigned repeats = result[7];
    vv_decoder *decoder = NULL;
    result[0] = 0;
    result[1] = (unsigned) -1;
    if (fixture_bytes < 8 || fixture_bytes > 1024 * 1024 || repeats < 1 || repeats > 8)
        goto done;
#ifdef VV_ENABLE_IVC2_PCM
    if (vv_pcm16_selftest() != 0)
        goto done;
#endif
    const unsigned char *cursor = workspace_memory + 0x1c0000;
    const unsigned char *end = cursor + fixture_bytes;
    if (read32(cursor) != 0x31505656)
        goto done;
    unsigned frames = read32(cursor + 4);
    cursor += 8;
    const unsigned char *headers[3];
    uint32_t lengths[3];
    for (unsigned i = 0; i < 3; ++i) {
        unsigned length = 0;
        headers[i] = take(&cursor, end, &length);
        lengths[i] = length;
        if (!headers[i])
            goto done;
    }
    vv_arena_init(workspace_memory, 0x1c0000);
    int status = vv_decoder_create(headers, lengths, &decoder);
    VV_TRACE(3, status);
    result[1] = status;
    if (status != VV_OK)
        goto done;
    unsigned channels = vv_decoder_channels(decoder);
    if (!frames || frames > 0x100000 / (channels * 2) || end - cursor < 4)
        goto done;
    unsigned packets = read32(cursor);
    cursor += 4;
    const unsigned char *audio_start = cursor;
    unsigned total = 0;
    int16_t *pcm = (void *) (workspace_memory + 0x2c0000);
    /* Reuse setup and arena state to distinguish steady decoding from the
     * one-time codebook cost. Only the final pass is copied back to ARM. */
    for (unsigned repeat = 0; repeat < repeats; ++repeat) {
        if (repeat && vv_decoder_restart(decoder) != VV_OK)
            goto done;
        cursor = audio_start;
        total = 0;
        for (unsigned i = 0; i < packets; ++i) {
            unsigned length;
            const unsigned char *packet = take(&cursor, end, &length);
            if (!packet)
                goto done;
            int last = i + 1 == packets;
            status = vv_decoder_submit(decoder, packet, length,
                                        last ? (int64_t) frames : -1, last);
            result[1] = status;
            if (status != VV_OK)
                goto done;
            int got = vv_decoder_read(decoder, pcm + total * channels, frames - total);
            if (got < 0)
                goto done;
            total += got;
        }
        if (total != frames || cursor != end)
            goto done;
    }
    result[3] = total;
    result[4] = channels;
    result[5] = vv_arena_peak();
    if (total != frames || cursor != end)
        goto done;
    unsigned hash = 2166136261u;
    for (unsigned i = 0; i < frames * channels * 2; ++i)
        hash = (hash ^ ((unsigned char *) pcm)[i]) * 16777619u;
    result[6] = hash;
    result[7] = repeats;
    result[0] = 0x56565031;
done:
    VV_TRACE(4, result[0]);
    vv_decoder_destroy(decoder);
}
#else
void vv_fixture_decode(uint32_t *, unsigned char *);
#endif

int vnz_start(void *resource, void *argument, unsigned bytes, void *comm)
{
    VV_TRACE(1, 0);
    (void) resource;
    (void) argument;
    (void) comm;
    void (*create)(Memory *, void *, unsigned) = (void *) 0x4085fc14;
    void *(*open)(Memory *) = (void *) 0x4085fc22;
    void *(*close)(Memory *) = (void *) 0x4085fc52;
#if defined(VV_ENABLE_PRIVATE_WORKSPACE) || defined(VV_ENABLE_OWN_STACK)
    void *(*open_private)(Memory *) = (void *) 0x4085fc82;
    void *(*close_private)(Memory *) = (void *) 0x4085fcbc;
    Memory workspace;
    int workspace_open = 0;
#endif
#ifdef VV_ENABLE_PACKET_BATCH
    Memory task_memory;
    Memory pcm_memory;
    int tasks_open = 0;
    int pcm_open = 0;
#endif
    if (bytes != 32)
        return -1;

    Memory shared;
#ifdef VV_ENABLE_OWN_STACK
    /* Public RPC/code, private stack and workspace must be disjoint. */
    create(&shared, (void *) 0x20000000, 0x30000);
#elif defined(VV_ENABLE_PRIVATE_WORKSPACE)
    create(&shared, (void *) 0x20000000, 0x40000);
#else
    create(&shared, (void *) 0x20000000, 0x400000);
#endif
    unsigned char *memory = open(&shared);
    if (!memory)
        return -2;
    VV_TRACE(2, 0);
    uint32_t *result = (void *) (memory + 256 + 12);
    result[0] = 0;
    result[1] = (unsigned) -1;
    unsigned char *workspace_memory = memory + 0x40000;

#if defined(VV_ENABLE_PRIVATE_WORKSPACE) || defined(VV_ENABLE_OWN_STACK)
    VV_TRACE(7, 0);
    create(&workspace, (void *) (0x20000000u + VV_LAYOUT_WORKSPACE_OFFSET),
           VV_LAYOUT_WORKSPACE_BYTES);
#ifdef VV_ENABLE_PRIVATE_WORKSPACE
    workspace_memory = open_private(&workspace);
#else
    workspace_memory = open(&workspace);
#endif
    if (!workspace_memory)
        goto done;
    workspace_open = 1;
    VV_TRACE(8, 0);
#endif

#ifdef VV_ENABLE_PACKET_BATCH
    if (workspace_memory != (void *) (0x20000000u + VV_LAYOUT_WORKSPACE_OFFSET))
        goto done;
    create(&task_memory, (void *) (0x20000000u + VV_LAYOUT_TASK_OFFSET),
           VV_BATCH_TASKS * VV_LAYOUT_TASK_STRIDE);
    if (!open_private(&task_memory))
        goto done;
    tasks_open = 1;
    if (task_memory.mapped != (void *) (0x20000000u + VV_LAYOUT_TASK_OFFSET))
        goto done;
    create(&pcm_memory, (void *) (0x20000000u + VV_LAYOUT_PCM_OFFSET), VV_LAYOUT_PCM_BYTES);
    if (!open_private(&pcm_memory))
        goto done;
    pcm_open = 1;
    if (pcm_memory.mapped != (void *) (0x20000000u + VV_LAYOUT_PCM_OFFSET))
        goto done;
    vv_batch_begin(resource, result, &workspace, &task_memory);
#endif

#ifdef VV_ENABLE_OWN_STACK
    Memory stack;
    VV_TRACE(9, 0);
    create(&stack, (void *) 0x20030000, 0x10000);
    unsigned char *stack_memory = open_private(&stack);
    if (!stack_memory)
        goto done;
    VV_TRACE(0x0a, 0);
    extern void vv_fixture_with_stack(uint32_t *, unsigned char *, void *);
    vv_fixture_with_stack(result, workspace_memory, stack_memory + 0x10000);
    VV_TRACE(0x0b, 0);
#ifdef VV_ENABLE_PACKET_BATCH
    if (vv_batch_end())
        return -3;
#endif
    /* The veneer has restored the firmware stack before publishing this one. */
    close_private(&stack);
#else
    vv_fixture_decode(result, workspace_memory);
#endif

#if defined(VV_ENABLE_PRIVATE_WORKSPACE) || defined(VV_ENABLE_OWN_STACK)
done:
#ifdef VV_ENABLE_PACKET_BATCH
    if (tasks_open)
        close_private(&task_memory);
    if (pcm_open)
        close_private(&pcm_memory);
#endif
    if (workspace_open)
#ifdef VV_ENABLE_PRIVATE_WORKSPACE
        close_private(&workspace);
#else
        close(&workspace);
#endif
#endif
    VV_TRACE(5, 0);
    close(&shared);
    VV_TRACE(6, 0);
    return 0;
}
