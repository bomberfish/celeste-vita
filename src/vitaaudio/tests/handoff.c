
/* Hold the first decode until its reader waits, then observe whether the
 * producer starts a background fill before the next reader can submit. */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>
#include PREFETCH_SOURCE

static unsigned char test_cache[CODEC_PREFETCH_CACHE_BYTES]
    __attribute__((aligned(16)));

unsigned host_event_waiting(int id);
extern void (*host_delay_hook)(unsigned);

typedef struct { unsigned id; } TestSource;
struct vv_fsb_stream {
    TestSource *source;
    unsigned char pcm[VV_FSB_PCM_BYTES];
};

static pthread_mutex_t control = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static unsigned order[256], order_count;
static int first_started, release_first, delayed, background_started, release_next;
static atomic_int live_decoders;

vv_fsb_stream *vv_fsb_stream_open(const vv_fsb_source *source,
                                 const unsigned char *setup, size_t bytes,
                                 vv_fsb_job_fn execute, void *context)
{
    (void) setup; (void) bytes; (void) execute; (void) context;
    vv_fsb_stream *stream = calloc(1, sizeof(*stream));
    assert(stream);
    stream->source = source->context;
    ++live_decoders;
    return stream;
}

int vv_fsb_stream_window_limit(vv_fsb_stream *stream, uint32_t offset,
                               unsigned window_bytes, const unsigned char **pcm,
                               unsigned *bytes)
{
    assert(offset % 4 == 0 && offset < 90000u * 4);
    assert(window_bytes && window_bytes <= VV_FSB_PCM_BYTES);
    pthread_mutex_lock(&control);
    assert(order_count < 256);
    unsigned job = order_count++;
    order[job] = stream->source->id;
    if (job == 0) {
        first_started = 1;
        pthread_cond_broadcast(&changed);
        while (!release_first)
            pthread_cond_wait(&changed, &control);
    } else if (job == 1 && stream->source->id == 0) {
        background_started = 1;
        pthread_cond_broadcast(&changed);
        while (!release_next)
            pthread_cond_wait(&changed, &control);
    }
    pthread_mutex_unlock(&control);
    *pcm = stream->pcm;
    *bytes = window_bytes;
    return 0;
}

int vv_fsb_stream_close(vv_fsb_stream *stream)
{
    if (stream) {
        --live_decoders;
        free(stream);
    }
    return 0;
}

void codec_diagnostic_record(void *state, unsigned stage, int result,
                              uint32_t position, uint32_t requested, uint32_t received)
{
    (void) state; (void) stage; (void) result;
    (void) position; (void) requested; (void) received;
    abort();
}

static int execute(void *context, const void *request, size_t bytes,
                    int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    (void) context; (void) request; (void) bytes;
    (void) pcm; (void) capacity; (void) reply;
    abort();
}

static void reader_handoff(unsigned microseconds)
{
    assert(microseconds == 1000);
    /* A scheduler pause must not retain the queue semaphore. */
    assert(!lock());
    unlock();
    pthread_mutex_lock(&control);
    delayed = 1;
    pthread_cond_broadcast(&changed);
    while (!release_next)
        pthread_cond_wait(&changed, &control);
    pthread_mutex_unlock(&control);
}

static void *read_source(void *argument)
{
    int16_t pcm[2];
    assert(!codec_prefetch_read(argument, 0, pcm, 1));
    return NULL;
}

int main(void)
{
    alarm(30);
    host_delay_hook = reader_handoff;
    assert(!codec_prefetch_start(execute, test_cache, sizeof(test_cache)));
    TestSource sources[2] = {{0}, {1}};
    CodecPrefetch *clients[2];
    for (unsigned i = 0; i < 2; ++i) {
        vv_fsb_source source = {
            .context = &sources[i], .frames = 90000, .channels = 2, .rate = 48000
        };
        clients[i] = codec_prefetch_open(&source, (const unsigned char *) "setup", 5);
        assert(clients[i]);
    }
    assert(!codec_prefetch_reposition(clients[0], 0));
    pthread_mutex_lock(&control);
    while (!first_started)
        pthread_cond_wait(&changed, &control);
    pthread_mutex_unlock(&control);
    pthread_t readers[2];
    assert(!pthread_create(&readers[0], NULL, read_source, clients[0]));
    while (!host_event_waiting(clients[0]->changed))
        usleep(100);
    pthread_mutex_lock(&control);
    release_first = 1;
    pthread_cond_broadcast(&changed);
    while (!delayed && !background_started)
        pthread_cond_wait(&changed, &control);
    pthread_mutex_unlock(&control);
    assert(!pthread_join(readers[0], NULL));
    assert(!codec_prefetch_reposition(clients[1], 0));
    assert(!pthread_create(&readers[1], NULL, read_source, clients[1]));
    while (!host_event_waiting(clients[1]->changed))
        usleep(100);
    pthread_mutex_lock(&control);
    release_next = 1;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&control);
    assert(!pthread_join(readers[1], NULL));
    pthread_mutex_lock(&control);
    int passed = order_count >= 2 && order[1] == 1;
    printf("startup handoff: next=%u expected=1 %s\n", order[1], passed ? "PASS" : "FAIL");
    pthread_mutex_unlock(&control);
    for (unsigned i = 0; i < 2; ++i)
        assert(!codec_prefetch_close(clients[i]));
    assert(!codec_prefetch_stop(stdout));
    assert(!atomic_load(&live_decoders));
    host_delay_hook = NULL;
    return passed ? 0 : 1;
}
