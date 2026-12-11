/* Optional exact-content PCM prefix reuse for immutable FSB sources.
 * Serialize all calls and pass entries only to their owning cache.
 * No FMOD or Vita dependency. */
#ifndef VV_PCM_PREFIX_CACHE_H
#define VV_PCM_PREFIX_CACHE_H

#include "vnz_vorbis_fsb.h"
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct vv_pcm_prefix_cache vv_pcm_prefix_cache;
typedef struct vv_pcm_prefix_entry vv_pcm_prefix_entry;

typedef struct {
    uint64_t acquisitions, matches, inserts, full, ineligible, read_failures;
    uint64_t hit_bytes, stored_bytes;
    unsigned references, peak_references;
} vv_pcm_prefix_stats;

/* The caller owns storage, which must be aligned for max_align_t. Initialization
 * clears metadata only. Capacities bound all key and PCM storage up front. */
size_t vv_pcm_prefix_bytes(unsigned entries, unsigned encoded_bytes, unsigned pcm_bytes);
vv_pcm_prefix_cache *vv_pcm_prefix_init(void *storage, size_t bytes, unsigned entries,
                                       unsigned encoded_bytes, unsigned pcm_bytes);

/* Share the remaining storage between variable-sized entries. Each reserves its
 * exact encoded length and the smaller of its PCM length and the prefix limit.
 * Acquired entries never move. All allocation and eviction stay within storage. */
vv_pcm_prefix_cache *vv_pcm_prefix_init_packed(void *storage, size_t bytes, unsigned entries,
                                              unsigned encoded_bytes, unsigned pcm_bytes);

/* Equal immutable setup pointers identify the same encoder configuration.
 * Keep setup storage alive and unchanged until reset. A match additionally
 * compares every encoded source byte, channels/rate/block sizes and frame count.
 * NULL is a cache miss/decline, never a decoder error. The source is not retained. */
vv_pcm_prefix_entry *vv_pcm_prefix_acquire(vv_pcm_prefix_cache *cache,
                                         const vv_fsb_source *source,
                                         const void *setup, size_t setup_bytes);
void vv_pcm_prefix_release(vv_pcm_prefix_cache *cache, vv_pcm_prefix_entry *entry);

/* Find only an already complete clip; misses never allocate or evict. The
 * returned PCM is immutable and remains valid until this reference is released.
 * This lookup does not count hit_bytes: the caller measures bytes actually used. */
vv_pcm_prefix_entry *vv_pcm_prefix_acquire_complete(vv_pcm_prefix_cache *cache,
                                                  const vv_fsb_source *source,
                                                  const void *setup, size_t setup_bytes,
                                                  const unsigned char **pcm);

/* Pin an existing nonempty prefix without allocating or evicting on a miss.
 * Only the returned byte range is published and immutable. Later stores may
 * append more PCM; obtain an updated view while holding the caller's lock. */
vv_pcm_prefix_entry *vv_pcm_prefix_acquire_ready(vv_pcm_prefix_cache *cache,
                                               const vv_fsb_source *source,
                                               const void *setup, size_t setup_bytes,
                                               const unsigned char **pcm, unsigned *bytes);

/* Views remain valid while their entry is acquired. Offsets/limits are PCM bytes
 * and must contain complete frames. Store extends only a contiguous prefix. */
unsigned vv_pcm_prefix_view(vv_pcm_prefix_cache *cache, vv_pcm_prefix_entry *entry,
                             uint32_t offset, unsigned limit, const unsigned char **pcm);
void vv_pcm_prefix_store(vv_pcm_prefix_cache *cache, vv_pcm_prefix_entry *entry,
                          uint32_t offset, const void *pcm, unsigned bytes);
void vv_pcm_prefix_get_stats(const vv_pcm_prefix_cache *cache, vv_pcm_prefix_stats *stats);
int vv_pcm_prefix_reset(vv_pcm_prefix_cache *cache);

#ifdef __cplusplus
}
#endif

#endif
