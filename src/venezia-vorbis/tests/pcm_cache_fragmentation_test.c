/* Exercise fragmentation and eviction while callers retain live PCM views. */
#include "vnz_vorbis_pcm_cache.h"
#include <assert.h>
#include <stdalign.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned char encoded[128], pcm[768];
    unsigned encoded_bytes, pcm_bytes, channels;
} Sample;

typedef struct {
    vv_pcm_prefix_entry *entry;
    unsigned sample;
    const unsigned char *view;
} Live;

static int read_at(void *context, uint64_t offset, void *data, size_t bytes)
{
    Sample *sample = context;
    assert(offset == 0 && bytes == sample->encoded_bytes);
    memcpy(data, sample->encoded, bytes);
    return 0;
}

static void verify(vv_pcm_prefix_cache *cache, const Live *live, const Sample *samples)
{
    if (!live->entry)
        return;
    const Sample *sample = &samples[live->sample];
    unsigned bytes = sample->pcm_bytes < 512 ? sample->pcm_bytes : 512;
    const unsigned char *view = NULL;
    assert(vv_pcm_prefix_view(cache, live->entry, 0, sample->pcm_bytes, &view) == bytes);
    assert(view == live->view && !memcmp(view, sample->pcm, bytes));
}

int main(void)
{
    enum { STORAGE = 4096, GUARD = 64, SAMPLES = 64, LIVE = 8 };
    unsigned char *memory = malloc(STORAGE + GUARD);
    assert(memory);
    memset(memory, 0xcd, STORAGE + GUARD);
    assert(!vv_pcm_prefix_init_packed(memory + 1, STORAGE - 1, 32, 128, 512));
    assert(!vv_pcm_prefix_init_packed(memory, 64, 32, 128, 512));
    vv_pcm_prefix_cache *cache = vv_pcm_prefix_init_packed(memory, STORAGE, 32, 128, 512);
    assert(cache);
    Sample samples[SAMPLES];
    for (unsigned i = 0; i < SAMPLES; ++i) {
        Sample *sample = &samples[i];
        sample->encoded_bytes = 8 + (i * 17) % 121;
        sample->pcm_bytes = 32 + ((i * 37) % 185) * 4;
        sample->channels = i % 2 + 1;
        for (unsigned byte = 0; byte < sample->encoded_bytes; ++byte)
            sample->encoded[byte] = i + byte * 3;
        for (unsigned byte = 0; byte < sample->pcm_bytes; ++byte)
            sample->pcm[byte] = i * 7 + byte * 11;
    }
    unsigned setup = 1, state = 42, admitted = 0, declined = 0;
    Live live[LIVE] = {0};
    for (unsigned iteration = 0; iteration < 20000; ++iteration) {
        state = state * 1664525u + 1013904223u;
        unsigned slot = (state >> 16) % LIVE;
        vv_pcm_prefix_release(cache, live[slot].entry);
        live[slot] = (Live) {0};
        unsigned id = (state >> 8) % SAMPLES;
        Sample *sample = &samples[id];
        vv_fsb_source source = {
            .context = sample, .read_at = read_at, .bytes = sample->encoded_bytes,
            .frames = sample->pcm_bytes / (sample->channels * 2),
            .channels = sample->channels, .rate = 48000, .block_sizes = 0xb8
        };
        vv_pcm_prefix_entry *entry = vv_pcm_prefix_acquire(cache, &source, &setup, sizeof(setup));
        if (entry) {
            ++admitted;
            const unsigned char *view = NULL;
            unsigned existing = vv_pcm_prefix_view(cache, entry, 0, sample->pcm_bytes, &view);
            assert(!existing || !memcmp(view, sample->pcm, existing));
            vv_pcm_prefix_store(cache, entry, 0, sample->pcm, sample->pcm_bytes);
            assert(vv_pcm_prefix_view(cache, entry, 0, sample->pcm_bytes, &view));
            live[slot] = (Live) {.entry = entry, .sample = id, .view = view};
            assert(vv_pcm_prefix_reset(cache) == -1);
        } else {
            ++declined;
        }
        for (unsigned i = 0; i < LIVE; ++i)
            verify(cache, &live[i], samples);
        for (unsigned i = STORAGE; i < STORAGE + GUARD; ++i)
            assert(memory[i] == 0xcd);
    }
    for (unsigned i = 0; i < LIVE; ++i)
        vv_pcm_prefix_release(cache, live[i].entry);
    vv_pcm_prefix_stats stats;
    vv_pcm_prefix_get_stats(cache, &stats);
    assert(admitted > 1000 && declined > 1000 && stats.matches > 100);
    assert(!stats.references && stats.full == declined && !stats.read_failures);
    assert(!vv_pcm_prefix_reset(cache));
    free(memory);
    printf("PASS packed: 20000 acquisitions, pinned views survive fragmentation; admitted=%u declined=%u\n",
           admitted, declined);
    return 0;
}
