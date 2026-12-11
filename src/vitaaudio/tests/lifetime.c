#include "codec_timing.h"
/* Exercise ownership and queue behavior with an independently indexed PCM source.
 * Native tests separately verify actual Vorbis output and FMOD callbacks. */
#include "codec_prefetch.h"
#include "codec_diagnostics.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static unsigned char test_cache[CODEC_PREFETCH_CACHE_BYTES]
    __attribute__((aligned(16)));

typedef struct {
    atomic_int active;
    unsigned generation;
    int fail;
} Source;
struct vv_fsb_stream {
    vv_fsb_source source;
    int16_t pcm[VV_FSB_PCM_BYTES / 2];
};
static atomic_int decoders;
static int16_t sample(unsigned frame, unsigned channel)
{
    return (int16_t)(frame * 17 + channel * 73);
}
vv_fsb_stream *vv_fsb_stream_open(const vv_fsb_source *source, const unsigned char *setup,
                                 size_t bytes, vv_fsb_job_fn execute, void *context)
{
    (void)setup; (void)bytes; (void)execute; (void)context;
    vv_fsb_stream *stream = calloc(1, sizeof(*stream));
    assert(stream);
    stream->source = *source;
    ++decoders;
    return stream;
}
int vv_fsb_stream_window_limit(vv_fsb_stream *stream, uint32_t offset,
                               unsigned window_bytes,
                         const unsigned char **pcm, unsigned *bytes)
{
    Source *source = stream->source.context;
    assert(atomic_fetch_add(&source->active, 1) == 0);
    unsigned generation = source->generation;
    usleep(200);
    assert(generation == source->generation);
    unsigned frame = offset / 4;
    assert(!(offset % 4) && frame < stream->source.frames);
    unsigned frames = stream->source.frames - frame;
    if (frames > window_bytes / 4)
        frames = window_bytes / 4;
    for (unsigned i = 0; i < frames; ++i) {
        stream->pcm[i * 2] = sample(frame + i, 0);
        stream->pcm[i * 2 + 1] = sample(frame + i, 1);
    }
    *pcm = (const unsigned char *)stream->pcm;
    *bytes = frames * 4;
    assert(atomic_fetch_sub(&source->active, 1) == 1);
    return source->fail ? -1 : 0;
}
int vv_fsb_stream_close(vv_fsb_stream *stream)
{
    if (stream) {
        assert(!atomic_load(&((Source *)stream->source.context)->active));
        --decoders;
        free(stream);
    }
    return 0;
}
static int execute(void *context, const void *request, size_t bytes,
                    int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    (void)context; (void)request; (void)bytes; (void)pcm; (void)capacity; (void)reply;
    abort();
}
static CodecPrefetch *open_source(Source *context)
{
    vv_fsb_source source = {.context = context, .frames = 90000, .channels = 2, .rate = 48000};
    return codec_prefetch_open(&source, (const unsigned char *)"setup", 5);
}
static void read_exact(CodecPrefetch *stream, unsigned frame, unsigned count)
{
    int16_t pcm[1800];
    assert(count <= 900);
    assert(!codec_prefetch_read(stream, frame, pcm, count));
    for (unsigned i = 0; i < count; ++i) {
        assert(pcm[i * 2] == sample(frame + i, 0));
        assert(pcm[i * 2 + 1] == sample(frame + i, 1));
    }
}
typedef struct {
    Source source;
    CodecPrefetch *stream;
    unsigned id;
} Client;
static void *consume(void *argument)
{
    Client *client = argument;
    for (unsigned cycle = 0; cycle < 4; ++cycle) {
        unsigned frame = cycle % 2 ? 12123 : 17;
        assert(!codec_prefetch_pause(client->stream));
        assert(!atomic_load(&client->source.active));
        ++client->source.generation;
        assert(!codec_prefetch_reposition(client->stream, frame));
        while (frame < 90000) {
            unsigned count = 1 + (frame * 23 + client->id) % 900;
            if (count > 90000 - frame)
                count = 90000 - frame;
            read_exact(client->stream, frame, count);
            frame += count;
            usleep(20);
        }
    }
    /* Close while an early refill may still be using the source. */
    assert(!codec_prefetch_pause(client->stream));
    assert(!codec_prefetch_reposition(client->stream, 0));
    read_exact(client->stream, 0, 1);
    assert(!codec_prefetch_close(client->stream));
    assert(!atomic_load(&client->source.active));
    return NULL;
}
int main(void)
{
    alarm(60);
    codec_timing_advance(CODEC_TIME_CAPTURE);
    assert(!codec_prefetch_start(execute, test_cache, sizeof(test_cache)));
    for (unsigned generation = 0; generation < 3; ++generation) {
        Client clients[32] = {0};
        pthread_t threads[32];
        for (unsigned i = 0; i < 32; ++i) {
            clients[i].id = i;
            clients[i].stream = open_source(&clients[i].source);
            assert(clients[i].stream);
        }
        Source overflow = {0};
        assert(!open_source(&overflow));
        for (unsigned i = 0; i < 32; ++i)
            assert(!pthread_create(&threads[i], NULL, consume, &clients[i]));
        for (unsigned i = 0; i < 32; ++i)
            assert(!pthread_join(threads[i], NULL));
        assert(!atomic_load(&decoders));
    }
    Source failed = {.fail = 1};
    CodecPrefetch *stream = open_source(&failed);
    assert(stream && !codec_prefetch_reposition(stream, 0));
    int16_t pcm[2];
    assert(codec_prefetch_read(stream, 0, pcm, 1));
    assert(codec_prefetch_close(stream));
    assert(!atomic_load(&decoders));
    assert(!codec_prefetch_stop(stdout));
    puts("Passed: 96 stream lifetimes, concurrent reads/seeks, active close, capacity and failed refill");
    return 0;
}

void codec_diagnostic_record(void *state, unsigned stage, int result,
                              uint32_t position, uint32_t requested, uint32_t received)
{
    assert(state && stage == CODEC_DIAG_PRODUCER_WINDOW && result == -1);
    assert(position == 0 && requested == VV_FSB_PCM_BYTES && received == 4096);
}
