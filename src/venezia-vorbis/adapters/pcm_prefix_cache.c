#include "vnz_vorbis_pcm_cache.h"
#include <limits.h>
#include <stdalign.h>
#include <string.h>

struct vv_pcm_prefix_entry {
    const void *setup;
    size_t setup_bytes;
    uint64_t age;
    unsigned refs, encoded_bytes, pcm_bytes;
    unsigned frames, channels, rate, block_sizes;
    unsigned pcm_capacity;
    size_t reserved;
    unsigned char *encoded, *pcm;
};

struct vv_pcm_prefix_cache {
    unsigned entries, encoded_capacity, pcm_capacity;
    uint64_t age;
    vv_pcm_prefix_stats stats;
    unsigned char *scratch;
    vv_pcm_prefix_entry *entry;
    unsigned char *arena, *arena_end;
};

static size_t align_size(size_t bytes)
{
    const size_t mask = alignof(max_align_t) - 1;
    if (bytes > SIZE_MAX - mask)
        return 0;
    return (bytes + mask) & ~mask;
}

size_t vv_pcm_prefix_bytes(unsigned entries, unsigned encoded_bytes, unsigned pcm_bytes)
{
    if (!entries || !encoded_bytes || pcm_bytes < 4 || pcm_bytes % 4)
        return 0;
    size_t header = align_size(sizeof(vv_pcm_prefix_cache));
    if (entries > (SIZE_MAX - header) / sizeof(vv_pcm_prefix_entry))
        return 0;
    header = align_size(header + entries * sizeof(vv_pcm_prefix_entry));
    if (!header || encoded_bytes > SIZE_MAX - header)
        return 0;
    header = align_size(header + encoded_bytes);
    size_t encoded = align_size(encoded_bytes);
    if (!header || !encoded || pcm_bytes > SIZE_MAX - encoded)
        return 0;
    size_t stride = align_size(encoded + pcm_bytes);
    if (!stride || entries > (SIZE_MAX - header) / stride)
        return 0;
    return header + entries * stride;
}

vv_pcm_prefix_cache *vv_pcm_prefix_init(void *storage, size_t bytes, unsigned entries,
                                       unsigned encoded_bytes, unsigned pcm_bytes)
{
    size_t needed = vv_pcm_prefix_bytes(entries, encoded_bytes, pcm_bytes);
    if (!needed || !storage || bytes < needed || (uintptr_t) storage % alignof(max_align_t))
        return NULL;
    vv_pcm_prefix_cache *cache = storage;
    memset(cache, 0, sizeof(*cache));
    cache->entries = entries;
    cache->encoded_capacity = encoded_bytes;
    cache->pcm_capacity = pcm_bytes;
    cache->entry = (void *) ((unsigned char *) storage + align_size(sizeof(*cache)));
    memset(cache->entry, 0, entries * sizeof(*cache->entry));
    size_t offset = align_size(align_size(sizeof(*cache)) + entries * sizeof(*cache->entry));
    cache->scratch = (unsigned char *) storage + offset;
    offset = align_size(offset + encoded_bytes);
    for (unsigned i = 0; i < entries; ++i) {
        cache->entry[i].encoded = (unsigned char *) storage + offset;
        offset += align_size(encoded_bytes);
        cache->entry[i].pcm = (unsigned char *) storage + offset;
        cache->entry[i].pcm_capacity = pcm_bytes;
        offset = align_size(offset + pcm_bytes);
    }
    return cache;
}

vv_pcm_prefix_cache *vv_pcm_prefix_init_packed(void *storage, size_t bytes, unsigned entries,
                                              unsigned encoded_bytes, unsigned pcm_bytes)
{
    /* Reuse the fixed-layout overflow checks, but reserve metadata and one
     * scratch key only. The rest belongs to the shared payload arena. */
    if (!vv_pcm_prefix_bytes(entries, encoded_bytes, pcm_bytes) || !storage ||
        (uintptr_t) storage % alignof(max_align_t))
        return NULL;
    size_t metadata = align_size(align_size(sizeof(vv_pcm_prefix_cache)) +
                                 entries * sizeof(vv_pcm_prefix_entry));
    size_t header = align_size(metadata + encoded_bytes);
    if (header >= bytes)
        return NULL;
    vv_pcm_prefix_cache *cache = storage;
    memset(cache, 0, sizeof(*cache));
    cache->entries = entries;
    cache->encoded_capacity = encoded_bytes;
    cache->pcm_capacity = pcm_bytes;
    cache->entry = (void *) ((unsigned char *) storage + align_size(sizeof(*cache)));
    memset(cache->entry, 0, entries * sizeof(*cache->entry));
    cache->scratch = (unsigned char *) storage + metadata;
    cache->arena = (unsigned char *) storage + header;
    cache->arena_end = (unsigned char *) storage + bytes;
    return cache;
}

static vv_pcm_prefix_entry *oldest_unused(vv_pcm_prefix_cache *cache)
{
    vv_pcm_prefix_entry *oldest = NULL;
    for (unsigned i = 0; i < cache->entries; ++i) {
        vv_pcm_prefix_entry *entry = &cache->entry[i];
        if (entry->setup && !entry->refs && (!oldest || entry->age < oldest->age))
            oldest = entry;
    }
    return oldest;
}

static unsigned char *find_gap(vv_pcm_prefix_cache *cache, size_t bytes)
{
    unsigned char *cursor = cache->arena;
    for (unsigned scanned = 0; scanned <= cache->entries; ++scanned) {
        vv_pcm_prefix_entry *next = NULL;
        for (unsigned i = 0; i < cache->entries; ++i) {
            vv_pcm_prefix_entry *entry = &cache->entry[i];
            if (entry->setup && entry->encoded >= cursor &&
                (!next || entry->encoded < next->encoded))
                next = entry;
        }
        unsigned char *end = next ? next->encoded : cache->arena_end;
        if ((size_t) (end - cursor) >= bytes)
            return cursor;
        if (!next)
            return NULL;
        cursor = next->encoded + next->reserved;
    }
    return NULL;
}

static vv_pcm_prefix_entry *reserve_packed(vv_pcm_prefix_cache *cache,
                                           const vv_fsb_source *source)
{
    unsigned pcm_bytes = source->frames * source->channels * 2;
    if (pcm_bytes > cache->pcm_capacity)
        pcm_bytes = cache->pcm_capacity;
    size_t encoded_bytes = align_size(source->bytes);
    size_t reserved = encoded_bytes + align_size(pcm_bytes);
    if (reserved > (size_t) (cache->arena_end - cache->arena))
        return NULL;
    vv_pcm_prefix_entry *selected = NULL;
    for (unsigned i = 0; i < cache->entries; ++i) {
        if (!cache->entry[i].setup) {
            selected = &cache->entry[i];
            break;
        }
    }
    if (!selected) {
        selected = oldest_unused(cache);
        if (!selected)
            return NULL;
        selected->setup = NULL;
    }
    unsigned char *memory;
    while (!(memory = find_gap(cache, reserved))) {
        vv_pcm_prefix_entry *oldest = oldest_unused(cache);
        if (!oldest)
            return NULL;
        /* Unpinned data can be discarded, but live views must keep their
         * addresses and contents even when free space is fragmented. */
        oldest->setup = NULL;
    }
    selected->encoded = memory;
    selected->pcm = memory + encoded_bytes;
    selected->pcm_capacity = pcm_bytes;
    selected->reserved = reserved;
    return selected;
}

static int eligible(const vv_pcm_prefix_cache *cache, const vv_fsb_source *source)
{
    return source && source->read_at && source->bytes &&
        source->bytes <= cache->encoded_capacity && source->frames &&
        source->channels >= 1 && source->channels <= 2 && source->rate &&
        source->frames <= UINT32_MAX / (source->channels * 2) &&
        source->offset <= UINT64_MAX - source->bytes;
}

static vv_pcm_prefix_entry *acquire(vv_pcm_prefix_cache *cache, const vv_fsb_source *source,
                                    const void *setup, size_t setup_bytes,
                                    const unsigned char **complete, unsigned *ready_bytes)
{
    if (!cache)
        return NULL;
    ++cache->stats.acquisitions;
    if (!setup || !setup_bytes || !eligible(cache, source) || cache->age == UINT64_MAX ||
        cache->stats.references == UINT_MAX) {
        ++cache->stats.ineligible;
        return NULL;
    }
    if (source->read_at(source->context, source->offset, cache->scratch, source->bytes)) {
        ++cache->stats.read_failures;
        return NULL;
    }
    vv_pcm_prefix_entry *selected = NULL;
    for (unsigned i = 0; i < cache->entries; ++i) {
        vv_pcm_prefix_entry *entry = &cache->entry[i];
        if (entry->setup == setup && entry->setup_bytes == setup_bytes &&
            entry->encoded_bytes == source->bytes && entry->frames == source->frames &&
            entry->channels == source->channels && entry->rate == source->rate &&
            entry->block_sizes == source->block_sizes &&
            !memcmp(entry->encoded, cache->scratch, source->bytes)) {
            if (complete && (!entry->pcm_bytes ||
                    (!ready_bytes && entry->pcm_bytes != source->frames * source->channels * 2)))
                return NULL;
            ++cache->stats.matches;
            selected = entry;
            break;
        }
    }
    if (!selected) {
        if (complete)
            return NULL;
        if (cache->arena) {
            selected = reserve_packed(cache, source);
        } else {
            for (unsigned i = 0; i < cache->entries; ++i) {
                vv_pcm_prefix_entry *entry = &cache->entry[i];
                if (!entry->refs && (!selected || entry->age < selected->age))
                    selected = entry;
            }
        }
        if (!selected) {
            ++cache->stats.full;
            return NULL;
        }
        selected->setup = setup;
        selected->setup_bytes = setup_bytes;
        selected->encoded_bytes = source->bytes;
        selected->pcm_bytes = 0;
        selected->frames = source->frames;
        selected->channels = source->channels;
        selected->rate = source->rate;
        selected->block_sizes = source->block_sizes;
        memcpy(selected->encoded, cache->scratch, source->bytes);
        ++cache->stats.inserts;
    }
    selected->age = ++cache->age;
    ++selected->refs;
    if (++cache->stats.references > cache->stats.peak_references)
        cache->stats.peak_references = cache->stats.references;
    if (complete)
        *complete = selected->pcm;
    if (ready_bytes)
        *ready_bytes = selected->pcm_bytes;
    return selected;
}

vv_pcm_prefix_entry *vv_pcm_prefix_acquire(vv_pcm_prefix_cache *cache,
                                         const vv_fsb_source *source,
                                         const void *setup, size_t setup_bytes)
{
    return acquire(cache, source, setup, setup_bytes, NULL, NULL);
}

vv_pcm_prefix_entry *vv_pcm_prefix_acquire_complete(vv_pcm_prefix_cache *cache,
                                                  const vv_fsb_source *source,
                                                  const void *setup, size_t setup_bytes,
                                                  const unsigned char **pcm)
{
    if (!pcm)
        return NULL;
    *pcm = NULL;
    return acquire(cache, source, setup, setup_bytes, pcm, NULL);
}

vv_pcm_prefix_entry *vv_pcm_prefix_acquire_ready(vv_pcm_prefix_cache *cache,
                                               const vv_fsb_source *source,
                                               const void *setup, size_t setup_bytes,
                                               const unsigned char **pcm, unsigned *bytes)
{
    if (!pcm || !bytes)
        return NULL;
    *pcm = NULL;
    *bytes = 0;
    return acquire(cache, source, setup, setup_bytes, pcm, bytes);
}

void vv_pcm_prefix_release(vv_pcm_prefix_cache *cache, vv_pcm_prefix_entry *entry)
{
    if (cache && entry && entry->refs) {
        --entry->refs;
        --cache->stats.references;
    }
}

unsigned vv_pcm_prefix_view(vv_pcm_prefix_cache *cache, vv_pcm_prefix_entry *entry,
                             uint32_t offset, unsigned limit, const unsigned char **pcm)
{
    if (pcm)
        *pcm = NULL;
    if (!cache || !entry || !entry->refs || !pcm ||
        offset % (entry->channels * 2) || limit % (entry->channels * 2) ||
        offset >= entry->pcm_bytes)
        return 0;
    unsigned available = entry->pcm_bytes - offset;
    if (available > limit)
        available = limit;
    *pcm = entry->pcm + offset;
    cache->stats.hit_bytes += available;
    return available;
}

void vv_pcm_prefix_store(vv_pcm_prefix_cache *cache, vv_pcm_prefix_entry *entry,
                          uint32_t offset, const void *pcm, unsigned bytes)
{
    if (!cache || !entry || !entry->refs || !pcm || offset > entry->pcm_bytes ||
        offset % (entry->channels * 2) || bytes % (entry->channels * 2) ||
        offset > entry->frames * entry->channels * 2 ||
        bytes > entry->frames * entry->channels * 2 - offset)
        return;
    unsigned covered = entry->pcm_bytes - offset;
    if (covered >= bytes)
        return;
    unsigned append = bytes - covered;
    unsigned remaining = entry->pcm_capacity - entry->pcm_bytes;
    if (append > remaining)
        append = remaining;
    memcpy(entry->pcm + entry->pcm_bytes, (const unsigned char *) pcm + covered, append);
    entry->pcm_bytes += append;
    cache->stats.stored_bytes += append;
}

void vv_pcm_prefix_get_stats(const vv_pcm_prefix_cache *cache, vv_pcm_prefix_stats *stats)
{
    if (cache && stats)
        *stats = cache->stats;
}

int vv_pcm_prefix_reset(vv_pcm_prefix_cache *cache)
{
    if (!cache || cache->stats.references)
        return -1;
    for (unsigned i = 0; i < cache->entries; ++i) {
        cache->entry[i].setup = NULL;
        cache->entry[i].pcm_bytes = 0;
        cache->entry[i].age = 0;
    }
    cache->age = 0;
    memset(&cache->stats, 0, sizeof(cache->stats));
    return 0;
}
