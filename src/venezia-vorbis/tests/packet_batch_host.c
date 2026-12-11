/* Test backend for the single-owner bounded-job service. Its persistent pool
 * models independent synthesis followed by the owner's ordered commits. */
#include "../packet_batch.h"
#include "../packet_scratch_bound.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct {
    pthread_t thread;
    vorbis_block block;
    ogg_packet packet;
    unsigned index;
    int status;
    void *scratch;
    size_t bound;
} Slot;

static struct {
    pthread_mutex_t mutex;
    pthread_cond_t work;
    pthread_cond_t done;
    unsigned generation;
    unsigned active;
    unsigned remaining;
    int stop;
    unsigned long groups;
    unsigned long packets;
    unsigned maximum_active;
    Slot slots[VV_BATCH_TASKS];
} pool;
static pthread_once_t initialized = PTHREAD_ONCE_INIT;

static void require(int condition)
{
    if (!condition)
        abort();
}

static void *worker(void *argument)
{
    Slot *slot = argument;
    unsigned seen = 0;
    require(pthread_mutex_lock(&pool.mutex) == 0);
    for (;;) {
        while (!pool.stop && seen == pool.generation)
            require(pthread_cond_wait(&pool.work, &pool.mutex) == 0);
        if (pool.stop)
            break;
        seen = pool.generation;
        if (slot->index >= pool.active)
            continue;
        require(pthread_mutex_unlock(&pool.mutex) == 0);
        slot->status = vorbis_synthesis(&slot->block, &slot->packet);
        require(slot->block.localstore == slot->scratch);
        require(slot->block.localalloc == VV_BATCH_SCRATCH_BYTES);
        require(slot->block.reap == NULL && slot->block.totaluse == 0);
        require((size_t) slot->block.localtop <= slot->bound);
        require(pthread_mutex_lock(&pool.mutex) == 0);
        if (--pool.remaining == 0)
            require(pthread_cond_signal(&pool.done) == 0);
    }
    require(pthread_mutex_unlock(&pool.mutex) == 0);
    return NULL;
}

static void stop_pool(void)
{
    require(pthread_mutex_lock(&pool.mutex) == 0);
    pool.stop = 1;
    require(pthread_cond_broadcast(&pool.work) == 0);
    require(pthread_mutex_unlock(&pool.mutex) == 0);
    for (unsigned i = 0; i < VV_BATCH_TASKS; ++i) {
        require(pthread_join(pool.slots[i].thread, NULL) == 0);
        free(pool.slots[i].scratch);
    }
    require(pthread_cond_destroy(&pool.work) == 0);
    require(pthread_cond_destroy(&pool.done) == 0);
    require(pthread_mutex_destroy(&pool.mutex) == 0);
    printf("BATCH groups=%lu packets=%lu max_active=%u\n",
           pool.groups, pool.packets, pool.maximum_active);
}

static void start_pool(void)
{
    require(pthread_mutex_init(&pool.mutex, NULL) == 0);
    require(pthread_cond_init(&pool.work, NULL) == 0);
    require(pthread_cond_init(&pool.done, NULL) == 0);
    for (unsigned i = 0; i < VV_BATCH_TASKS; ++i) {
        Slot *slot = &pool.slots[i];
        slot->index = i;
        slot->scratch = malloc(VV_BATCH_SCRATCH_BYTES);
        require(slot->scratch != NULL);
        require(pthread_create(&slot->thread, NULL, worker, slot) == 0);
    }
    require(atexit(stop_pool) == 0);
}

unsigned vv_batch_limit(const vorbis_dsp_state *dsp)
{
    size_t bound = vv_packet_scratch_bound(dsp->vi);
    return bound && bound <= VV_BATCH_SCRATCH_BYTES ? VV_BATCH_TASKS : 0;
}

int vv_batch_synthesize(vorbis_dsp_state *dsp, ogg_packet *packets, unsigned count,
                        vorbis_block **blocks, int *statuses)
{
    require(count && count <= vv_batch_limit(dsp));
    require(pthread_once(&initialized, start_pool) == 0);
    require(pthread_mutex_lock(&pool.mutex) == 0);
    for (unsigned i = 0; i < count; ++i) {
        Slot *slot = &pool.slots[i];
        require(vorbis_block_init(dsp, &slot->block) == 0);
        slot->block.localstore = slot->scratch;
        slot->block.localalloc = VV_BATCH_SCRATCH_BYTES;
        slot->bound = vv_packet_scratch_bound(dsp->vi);
        slot->packet = packets[i];
    }
    pool.active = pool.remaining = count;
    ++pool.generation;
    ++pool.groups;
    pool.packets += count;
    if (count > pool.maximum_active)
        pool.maximum_active = count;
    require(pthread_cond_broadcast(&pool.work) == 0);
    while (pool.remaining)
        require(pthread_cond_wait(&pool.done, &pool.mutex) == 0);
    for (unsigned i = 0; i < count; ++i) {
        blocks[i] = &pool.slots[i].block;
        statuses[i] = pool.slots[i].status;
    }
    require(pthread_mutex_unlock(&pool.mutex) == 0);
    return VV_OK;
}
