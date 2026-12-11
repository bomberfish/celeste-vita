/* Complete lookups cannot publish partial PCM or evict on a miss. */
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
    size_t bytes = vv_pcm_prefix_bytes(2, 16, 64);
    void *memory = malloc(bytes);
    assert(memory);
    vv_pcm_prefix_cache *cache = vv_pcm_prefix_init_packed(memory, bytes, 2, 16, 64);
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
    assert(!vv_pcm_prefix_acquire_complete(cache, &source, &setup, sizeof(setup), &view));
    assert(!view);
    vv_pcm_prefix_entry *entry = vv_pcm_prefix_acquire(cache, &source, &setup, sizeof(setup));
    assert(entry);
    vv_pcm_prefix_store(cache, entry, 0, pcm, 32);
    assert(!vv_pcm_prefix_acquire_complete(cache, &source, &setup, sizeof(setup), &view));
    assert(!view);
    vv_pcm_prefix_stats stats;
    vv_pcm_prefix_get_stats(cache, &stats);
    assert(stats.inserts == 1 && stats.references == 1 && !stats.matches);
    vv_pcm_prefix_store(cache, entry, 32, pcm + 32, 32);
    vv_pcm_prefix_entry *resident = vv_pcm_prefix_acquire_complete(
        cache, &source, &setup, sizeof(setup), &view);
    assert(resident == entry && !memcmp(view, pcm, sizeof(pcm)));
    vv_pcm_prefix_release(cache, entry);
    /* Only the complete lookup now keeps this address alive. */
    for (unsigned i = 2; i < 100; ++i) {
        encoded[0] = i;
        const unsigned char *missing = (void *) 1;
        assert(!vv_pcm_prefix_acquire_complete(cache, &source, &setup, sizeof(setup), &missing));
        assert(!missing);
        vv_pcm_prefix_entry *other = vv_pcm_prefix_acquire(cache, &source, &setup, sizeof(setup));
        assert(other && other != resident);
        vv_pcm_prefix_store(cache, other, 0, pcm, 64);
        vv_pcm_prefix_release(cache, other);
        assert(!memcmp(view, pcm, sizeof(pcm)));
    }
    vv_pcm_prefix_get_stats(cache, &stats);
    assert(stats.references == 1 && stats.matches == 1 && !stats.hit_bytes);
    assert(vv_pcm_prefix_reset(cache) == -1);
    vv_pcm_prefix_release(cache, resident);
    assert(!vv_pcm_prefix_reset(cache));
    free(memory);
    puts("PASS: complete-only lookup, nonmutating miss, partial rejection and pinned immutable PCM");
    return 0;
}
