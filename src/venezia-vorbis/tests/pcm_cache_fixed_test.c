#include "vnz_vorbis_pcm_cache.h"
#include <assert.h>
#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned char data[16];
    uint64_t origin;
    unsigned reads;
    int fail;
} Input;

static int read_at(void *context, uint64_t offset, void *data, size_t bytes)
{
    Input *input = context;
    ++input->reads;
    if (input->fail || offset != input->origin || bytes != sizeof(input->data))
        return -1;
    memcpy(data, input->data, bytes);
    return 0;
}

int main(void)
{
    size_t bytes = vv_pcm_prefix_bytes(2, 16, 32);
    assert(bytes && !vv_pcm_prefix_bytes(0, 16, 32));
    assert(!vv_pcm_prefix_bytes(2, 16, 3));
    unsigned char *memory = malloc(bytes + alignof(max_align_t));
    assert(memory);
    assert(!vv_pcm_prefix_init(memory + 1, bytes, 2, 16, 32));
    assert(!vv_pcm_prefix_init(memory, bytes - 1, 2, 16, 32));
    memset(memory, 0xcd, bytes + alignof(max_align_t));
    vv_pcm_prefix_cache *cache = vv_pcm_prefix_init(memory, bytes, 2, 16, 32);
    assert(cache);
    unsigned char setup[] = {1, 2, 3}, other_setup[] = {1, 2, 3};
    Input inputs[3] = {
        {.origin = 10, .data = {1}}, {.origin = UINT64_C(0x100000003), .data = {1}},
        {.origin = 99, .data = {2}}
    };
    vv_fsb_source source = {
        .context = &inputs[0], .read_at = read_at, .offset = inputs[0].origin,
        .bytes = 16, .frames = 16, .channels = 2, .rate = 48000, .block_sizes = 0xb8
    };
    vv_pcm_prefix_entry *first = vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup));
    assert(first && vv_pcm_prefix_reset(cache) == -1);
    const unsigned char *view = (void *) 1;
    assert(!vv_pcm_prefix_view(cache, first, 0, 32, &view) && !view);
    unsigned char pcm[64];
    for (unsigned i = 0; i < sizeof(pcm); ++i)
        pcm[i] = i;
    vv_pcm_prefix_store(cache, first, 0, pcm, 12);
    vv_pcm_prefix_store(cache, first, 16, pcm + 16, 4); /* A gap must not publish PCM. */
    assert(vv_pcm_prefix_view(cache, first, 0, 64, &view) == 12);
    assert(!memcmp(view, pcm, 12));
    vv_pcm_prefix_store(cache, first, 8, pcm + 8, 28);
    assert(vv_pcm_prefix_view(cache, first, 0, 64, &view) == 32);
    assert(!memcmp(view, pcm, 32));
    assert(vv_pcm_prefix_view(cache, first, 24, 4, &view) == 4);
    assert(!memcmp(view, pcm + 24, 4));
    assert(!vv_pcm_prefix_view(cache, first, 1, 4, &view));
    assert(!vv_pcm_prefix_view(cache, first, 0, 3, &view));
    assert(!vv_pcm_prefix_view(cache, first, 32, 4, &view));

    /* Offset and reader identity may differ; complete encoded content is equal. */
    source.context = &inputs[1];
    source.offset = inputs[1].origin;
    vv_pcm_prefix_entry *shared = vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup));
    assert(shared == first);
    assert(vv_pcm_prefix_view(cache, shared, 0, 64, &view) == 32);
    assert(!memcmp(view, pcm, 32));

    inputs[1].data[15] = 7;
    vv_pcm_prefix_entry *changed = vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup));
    assert(changed && changed != first);
    assert(!vv_pcm_prefix_view(cache, changed, 0, 32, &view));
    source.context = &inputs[2];
    source.offset = inputs[2].origin;
    assert(!vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup)));
    vv_pcm_prefix_release(cache, changed);
    vv_pcm_prefix_entry *evicted = vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup));
    assert(evicted == changed); /* The pinned original remains intact. */
    assert(vv_pcm_prefix_view(cache, shared, 0, 64, &view) == 32);
    assert(!memcmp(view, pcm, 32));
    vv_pcm_prefix_release(cache, evicted);
    vv_pcm_prefix_release(cache, shared);
    vv_pcm_prefix_release(cache, first);
    source.context = &inputs[0];
    source.offset = inputs[0].origin;
    vv_pcm_prefix_entry *different_format = vv_pcm_prefix_acquire(
        cache, &source, other_setup, sizeof(other_setup));
    assert(different_format && !vv_pcm_prefix_view(cache, different_format, 0, 32, &view));
    vv_pcm_prefix_release(cache, different_format);
    inputs[0].fail = 1;
    assert(!vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup)));
    inputs[0].fail = 0;
    unsigned reads = inputs[0].reads;
    source.offset = UINT64_MAX - 3;
    assert(!vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup)));
    source.offset = inputs[0].origin;
    source.bytes = 17;
    assert(!vv_pcm_prefix_acquire(cache, &source, setup, sizeof(setup)));
    assert(inputs[0].reads == reads);
    vv_pcm_prefix_stats stats;
    vv_pcm_prefix_get_stats(cache, &stats);
    assert(stats.matches == 1 && stats.references == 0 && stats.peak_references == 3);
    assert(stats.full == 1 && stats.read_failures == 1 && stats.ineligible == 2);
    assert(stats.stored_bytes == 32);
    assert(!vv_pcm_prefix_reset(cache));
    vv_pcm_prefix_get_stats(cache, &stats);
    assert(!stats.acquisitions && !stats.references && !stats.matches);
    for (size_t i = bytes; i < bytes + alignof(max_align_t); ++i)
        assert(memory[i] == 0xcd);
    free(memory);
    puts("Exact encoded identity, shared references, eviction, bounded prefixes and failure paths PASS");
    return 0;
}
