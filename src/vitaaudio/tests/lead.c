/* Drain two already-buffered sources while a third decode is held. The next
 * refill must serve the source with the least playback time remaining. */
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

static pthread_mutex_t control = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static unsigned order[256], order_count;
static int zero_started, release_zero;
static atomic_int live_decoders;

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
    assert(offset % 4 == 0 && offset < 90000u * 4);
    assert(window_bytes && window_bytes <= sizeof(stream->pcm));
    pthread_mutex_lock(&control);
    assert(order_count < 256);
    order[order_count++] = stream->source->id;
    pthread_cond_broadcast(&changed);
    if (stream->source->id == 0 && !zero_started) {
        zero_started = 1;
        pthread_cond_broadcast(&changed);
        while (!release_zero)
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

static int check_lead(unsigned first_rate, unsigned first_bytes,
                       unsigned second_rate, unsigned second_bytes, unsigned expected)
{
    assert(!codec_prefetch_start(execute, test_cache, sizeof(test_cache)));
    unsigned rates[] = {48000, first_rate, second_rate};
    TestSource sources[3];
    CodecPrefetch *clients[3];
    for (unsigned i = 0; i < 3; ++i) {
        sources[i].id = i;
        vv_fsb_source source = {
            .context = &sources[i], .frames = 90000, .channels = 2, .rate = rates[i]
        };
        clients[i] = codec_prefetch_open(&source, (const unsigned char *) "setup", 5);
        assert(clients[i]);
    }
    int16_t *scratch = calloc(1, VV_FSB_PCM_BYTES * (WINDOWS - 1) + STARTUP_BYTES);
    assert(scratch);
    for (unsigned i = 1; i < 3; ++i) {
        assert(!codec_prefetch_reposition(clients[i], 0));
        assert(!codec_prefetch_read(clients[i], 0, scratch, 1));
    }
    /* An idle producer has finished both initial and steady-state fills. */
    while (!host_event_waiting(wake))
        usleep(100);
    pthread_mutex_lock(&control);
    order_count = zero_started = release_zero = 0;
    pthread_mutex_unlock(&control);
    assert(!codec_prefetch_reposition(clients[0], 0));
    pthread_mutex_lock(&control);
    while (!zero_started)
        pthread_cond_wait(&changed, &control);
    pthread_mutex_unlock(&control);

    unsigned buffered = VV_FSB_PCM_BYTES * (WINDOWS - 1) + STARTUP_BYTES;
    assert(!codec_prefetch_read(clients[1], 1, scratch, (buffered - first_bytes) / 4 - 1));
    assert(!codec_prefetch_read(clients[2], 1, scratch, (buffered - second_bytes) / 4 - 1));
    pthread_mutex_lock(&control);
    release_zero = 1;
    pthread_cond_broadcast(&changed);
    while (order_count < 2)
        pthread_cond_wait(&changed, &control);
    unsigned next = order[1];
    pthread_mutex_unlock(&control);
    printf("lead: next=%u expected=%u %s\n", next, expected, next == expected ? "PASS" : "FAIL");
    for (unsigned i = 0; i < 3; ++i)
        assert(!codec_prefetch_close(clients[i]));
    assert(!codec_prefetch_stop(stdout));
    assert(!atomic_load(&live_decoders));
    free(scratch);
    return next == expected;
}

int main(void)
{
    alarm(30);
    int same_rate = check_lead(48000, 40960, 48000, 1024, 2);
    int mixed_rates = check_lead(96000, 2048, 48000, 1536, 1);
    return same_rate && mixed_rates ? 0 : 1;
}
