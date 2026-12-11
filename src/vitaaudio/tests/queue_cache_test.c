/* Concurrent queue clients reuse an exact PCM model; real Vorbis fixtures
 * separately cover cache-to-decoder seeks and complete output bytes. */
#include "codec_prefetch.h"
#include "codec_diagnostics.h"
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static unsigned char test_cache[CODEC_PREFETCH_CACHE_BYTES]
    __attribute__((aligned(16)));

typedef struct {
    unsigned id;
    atomic_int active;
} Input;

struct vv_fsb_stream {
    vv_fsb_source source;
    int16_t pcm[VV_FSB_PCM_BYTES / 2];
};

static atomic_uint opens, live;
static const unsigned char setup[] = {5, 'v', 'o', 'r', 'b', 'i', 's'};

static int16_t sample(unsigned id, unsigned frame, unsigned channel)
{
    return (int16_t) (frame * 17 + channel * 73 + id * 971);
}

static int read_at(void *context, uint64_t offset, void *destination, size_t bytes)
{
    Input *input = context;
    assert(offset == input->id * 256 && bytes == 128);
    unsigned char *data = destination;
    for (unsigned i = 0; i < bytes; ++i)
        data[i] = (unsigned char) (i * 3 ^ input->id);
    return 0;
}

vv_fsb_stream *vv_fsb_stream_open(const vv_fsb_source *source,
                                 const unsigned char *header, size_t header_bytes,
                                 vv_fsb_job_fn execute, void *context)
{
    (void) execute;
    (void) context;
    assert(header == setup && header_bytes == sizeof(setup));
    vv_fsb_stream *stream = calloc(1, sizeof(*stream));
    assert(stream);
    stream->source = *source;
    Input *input = source->context;
    assert(!atomic_fetch_add(&input->active, 1));
    ++opens;
    ++live;
    return stream;
}

int vv_fsb_stream_window_limit(vv_fsb_stream *stream, uint32_t offset,
                               unsigned limit, const unsigned char **pcm,
                               unsigned *bytes)
{
    unsigned stride = stream->source.channels * 2;
    unsigned frame = offset / stride;
    assert(offset % stride == 0 && frame < stream->source.frames);
    unsigned frames = limit / stride;
    if (frames > stream->source.frames - frame)
        frames = stream->source.frames - frame;
    Input *input = stream->source.context;
    for (unsigned i = 0; i < frames; ++i)
        for (unsigned c = 0; c < stream->source.channels; ++c)
            stream->pcm[i * stream->source.channels + c] = sample(input->id, frame + i, c);
    *pcm = (const unsigned char *) stream->pcm;
    *bytes = frames * stride;
    return 0;
}

int vv_fsb_stream_close(vv_fsb_stream *stream)
{
    if (stream) {
        Input *input = stream->source.context;
        assert(atomic_fetch_sub(&input->active, 1) == 1);
        --live;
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

static CodecPrefetch *open_source(Input *input, unsigned frames)
{
    vv_fsb_source source = {
        .read_at = read_at, .context = input, .offset = input->id * 256,
        .bytes = 128, .frames = frames, .channels = 2, .rate = 48000, .block_sizes = 0xb8
    };
    CodecPrefetch *stream = codec_prefetch_open(&source, setup, sizeof(setup));
    assert(stream && !codec_prefetch_reposition(stream, 0));
    return stream;
}

static void read_exact(CodecPrefetch *stream, unsigned id, unsigned frame, unsigned frames)
{
    int16_t pcm[1024];
    while (frames) {
        unsigned count = frames < 512 ? frames : 512;
        assert(!codec_prefetch_read(stream, frame, pcm, count));
        for (unsigned i = 0; i < count; ++i)
            for (unsigned c = 0; c < 2; ++c)
                assert(pcm[i * 2 + c] == sample(id, frame + i, c));
        frame += count;
        frames -= count;
    }
}

static void *play_shared(void *argument)
{
    Input *input = argument;
    CodecPrefetch *stream = open_source(input, 16000);
    read_exact(stream, input->id, 0, 16000);
    assert(!codec_prefetch_pause(stream));
    assert(!codec_prefetch_reposition(stream, 1000));
    read_exact(stream, input->id, 1000, 9000);
    assert(!codec_prefetch_close(stream));
    return NULL;
}

int main(void)
{
    alarm(60);
    assert(!codec_prefetch_start(execute, test_cache, sizeof(test_cache)));
    Input first = {.id = 7};
    play_shared(&first);
    unsigned cold = opens;
    assert(cold == 1 && !live);
    pthread_t threads[12];
    Input shared[12] = {0};
    for (unsigned i = 0; i < 12; ++i) {
        shared[i].id = 7;
        assert(!pthread_create(&threads[i], NULL, play_shared, &shared[i]));
    }
    for (unsigned i = 0; i < 12; ++i)
        assert(!pthread_join(threads[i], NULL));
    assert(opens == cold && !live);

    for (unsigned pass = 0; pass < 2; ++pass) {
        Input large = {.id = 9};
        CodecPrefetch *stream = open_source(&large, 100000);
        read_exact(stream, large.id, 0, 100000);
        unsigned positions[] = {0, 32767, 32768, 50000, 4, 99900};
        for (unsigned i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i) {
            assert(!codec_prefetch_pause(stream));
            assert(!codec_prefetch_reposition(stream, positions[i]));
            read_exact(stream, large.id, positions[i], 100);
        }
        assert(!codec_prefetch_close(stream));
        assert(!live && !large.active);
    }
    assert(!codec_prefetch_stop(stdout));
    assert(!live);
    puts("Shared cache: twelve simultaneous warm voices need zero decoders; prefix handoff/seeks PASS");
    return 0;
}
