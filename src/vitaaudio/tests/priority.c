/* Hold one decode in progress, queue thirty background fills, then request
 * a read or close. The urgent request must be serviced next after the hold. */
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <unistd.h>
#include PREFETCH_SOURCE

static unsigned char test_cache[CODEC_PREFETCH_CACHE_BYTES]
    __attribute__((aligned(16)));

unsigned host_event_waiting(int id);

typedef struct {
    unsigned id;
} TestSource;

struct vv_fsb_stream {
    TestSource *source;
    unsigned char pcm[VV_FSB_PCM_BYTES];
};

static pthread_mutex_t control_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t control_changed = PTHREAD_COND_INITIALIZER;
static int hold_zero, zero_started, release_zero;
static unsigned order[256], order_count;
static atomic_int live_decoders;

static void record(unsigned id)
{
    assert(order_count < 256);
    order[order_count++] = id;
}

vv_fsb_stream *vv_fsb_stream_open(const vv_fsb_source *source,
                                 const unsigned char *setup, size_t bytes,
                                 vv_fsb_job_fn execute, void *context)
{
    (void) setup;
    (void) bytes;
    (void) execute;
    (void) context;
    vv_fsb_stream *stream = calloc(1, sizeof(*stream));
    assert(stream);
    stream->source = source->context;
    ++live_decoders;
    return stream;
}

int vv_fsb_stream_window_limit(vv_fsb_stream *stream, uint32_t offset,
                               unsigned window_bytes,
                         const unsigned char **pcm, unsigned *bytes)
{
    assert(offset < 90000u * 4 && offset % 4 == 0);
    pthread_mutex_lock(&control_mutex);
    record(stream->source->id);
    if (hold_zero && stream->source->id == 0) {
        zero_started = 1;
        pthread_cond_broadcast(&control_changed);
        while (!release_zero)
            pthread_cond_wait(&control_changed, &control_mutex);
    }
    pthread_mutex_unlock(&control_mutex);
    *pcm = stream->pcm;
    *bytes = window_bytes;
    return 0;
}

int vv_fsb_stream_close(vv_fsb_stream *stream)
{
    if (stream) {
        pthread_mutex_lock(&control_mutex);
        record(100 + stream->source->id);
        pthread_mutex_unlock(&control_mutex);
        --live_decoders;
        free(stream);
    }
    return 0;
}

void codec_diagnostic_record(void *state, unsigned stage, int result,
                              uint32_t position, uint32_t requested, uint32_t received)
{
    (void) state;
    (void) stage;
    (void) result;
    (void) position;
    (void) requested;
    (void) received;
    abort();
}

static int execute(void *context, const void *request, size_t bytes,
                    int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    (void) context;
    (void) request;
    (void) bytes;
    (void) pcm;
    (void) capacity;
    (void) reply;
    abort();
}

typedef struct {
    CodecPrefetch *stream;
    int close;
} Request;

static void *request(void *context)
{
    Request *operation = context;
    int16_t pcm[2];
    int result = operation->close ? codec_prefetch_close(operation->stream) :
        codec_prefetch_read(operation->stream, 0, pcm, 1);
    assert(result == 0);
    return NULL;
}

static int check_priority(int close)
{
    assert(!codec_prefetch_start(execute, test_cache, sizeof(test_cache)));
    TestSource sources[32];
    CodecPrefetch *clients[32];
    for (unsigned i = 0; i < 32; ++i) {
        sources[i].id = i;
        vv_fsb_source source = {
            .context = &sources[i], .frames = 90000, .channels = 2, .rate = 48000
        };
        clients[i] = codec_prefetch_open(&source, (const unsigned char *) "setup", 5);
        assert(clients[i]);
    }
    if (close) {
        /* Give the close target a real decoder so its retirement is observable. */
        assert(!codec_prefetch_reposition(clients[31], 0));
        int16_t pcm[2];
        assert(!codec_prefetch_read(clients[31], 0, pcm, 1));
        assert(!codec_prefetch_pause(clients[31]));
    }
    pthread_mutex_lock(&control_mutex);
    order_count = zero_started = release_zero = 0;
    hold_zero = 1;
    pthread_mutex_unlock(&control_mutex);
    assert(!codec_prefetch_reposition(clients[0], 0));
    pthread_mutex_lock(&control_mutex);
    while (!zero_started)
        pthread_cond_wait(&control_changed, &control_mutex);
    pthread_mutex_unlock(&control_mutex);
    for (unsigned i = 1; i < 31; ++i)
        assert(!codec_prefetch_reposition(clients[i], 0));
    if (!close)
        assert(!codec_prefetch_reposition(clients[31], 0));

    Request operation = {.stream = clients[31], .close = close};
    pthread_t caller;
    assert(!pthread_create(&caller, NULL, request, &operation));
    /* Wait for the caller to actually block, not an arbitrary scheduling delay. */
    while (!host_event_waiting(clients[31]->changed))
        usleep(100);
    pthread_mutex_lock(&control_mutex);
    release_zero = 1;
    pthread_cond_broadcast(&control_changed);
    pthread_mutex_unlock(&control_mutex);
    assert(!pthread_join(caller, NULL));
    if (close)
        clients[31] = NULL;
    pthread_mutex_lock(&control_mutex);
    assert(order_count >= 2 && order[0] == 0);
    unsigned expected = close ? 131 : 31;
    int passed = order[1] == expected;
    printf("%s: next=%u expected=%u %s\n", close ? "close" : "read",
           order[1], expected, passed ? "PASS" : "FAIL");
    hold_zero = 0;
    pthread_mutex_unlock(&control_mutex);
    for (unsigned i = 0; i < 32; ++i)
        assert(!codec_prefetch_close(clients[i]));
    assert(!codec_prefetch_stop(stdout));
    assert(!atomic_load(&live_decoders));
    return passed;
}

int main(void)
{
    alarm(20);
    int reader = check_priority(0);
    int closer = check_priority(1);
    return reader && closer ? 0 : 1;
}
