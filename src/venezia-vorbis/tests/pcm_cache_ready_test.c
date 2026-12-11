
#include "vnz_vorbis_pcm_cache.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int read_at(void *context, uint64_t offset, void *output, size_t bytes)
{
    assert(offset == 0 && bytes == 16);
    memcpy(output, context, bytes);
    return 0;
}

int main(void)
{
    size_t capacity = vv_pcm_prefix_bytes(2, 16, 64);
    void *memory = malloc(capacity);
    assert(memory);
    vv_pcm_prefix_cache *cache = vv_pcm_prefix_init_packed(memory, capacity, 2, 16, 64);
    assert(cache);
    unsigned setup = 1;
    unsigned char encoded[16] = {1}, pcm[64];
    for (unsigned i = 0; i < sizeof(pcm); ++i)
        pcm[i] = i * 17;
    vv_fsb_source source = {
        .context = encoded, .read_at = read_at, .bytes = 16, .frames = 16,
        .channels = 2, .rate = 48000, .block_sizes = 0xb8
    };
    const unsigned char *view = (void *) 1;
    unsigned bytes = 99;
    assert(!vv_pcm_prefix_acquire_ready(cache, &source, &setup, sizeof(setup), &view, &bytes));
    assert(!view && !bytes);
    vv_pcm_prefix_entry *entry = vv_pcm_prefix_acquire(cache, &source, &setup, sizeof(setup));
    assert(entry);
    assert(!vv_pcm_prefix_acquire_ready(cache, &source, &setup, sizeof(setup), &view, &bytes));
    assert(!view && !bytes);
    vv_pcm_prefix_store(cache, entry, 0, pcm, 32);
    vv_pcm_prefix_entry *ready = vv_pcm_prefix_acquire_ready(
        cache, &source, &setup, sizeof(setup), &view, &bytes);
    assert(ready == entry && bytes == 32 && !memcmp(view, pcm, bytes));
    const unsigned char *complete = (void *) 1;
    assert(!vv_pcm_prefix_acquire_complete(cache, &source, &setup, sizeof(setup), &complete));
    assert(!complete);
    vv_pcm_prefix_stats before, after;
    vv_pcm_prefix_get_stats(cache, &before);
    for (unsigned i = 2; i < 100; ++i) {
        encoded[0] = i;
        const unsigned char *missing = (void *) 1;
        unsigned missing_bytes = 99;
        assert(!vv_pcm_prefix_acquire_ready(cache, &source, &setup, sizeof(setup),
                                           &missing, &missing_bytes));
        assert(!missing && !missing_bytes && !memcmp(view, pcm, 32));
    }
    vv_pcm_prefix_get_stats(cache, &after);
    assert(after.inserts == before.inserts && after.references == before.references);
    vv_pcm_prefix_store(cache, entry, 32, pcm + 32, 32);
    assert(!memcmp(view, pcm, 32));
    assert(vv_pcm_prefix_view(cache, ready, 28, 36, &view) == 36);
    assert(!memcmp(view, pcm + 28, 36));
    vv_pcm_prefix_release(cache, entry);
    assert(vv_pcm_prefix_reset(cache) == -1);
    vv_pcm_prefix_release(cache, ready);
    assert(!vv_pcm_prefix_reset(cache));
    free(memory);
    puts("PASS: empty/missing prefixes, published bounds, append, identity and pinned ownership");
    return 0;
}
