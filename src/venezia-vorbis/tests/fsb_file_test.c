/* Interleave independent banks/files against complete scalar PCM references. */
#include "vnz_vorbis_file.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned char *fixture, *packets, *pcm, *golden;
    size_t fixture_bytes, pcm_bytes, packet_bytes, setup_bytes;
    const unsigned char *setup;
    vv_fsb_source source;
    vv_pcm_sample samples[2];
    vv_fsb_layout layout;
    unsigned reads, resolves;
    int reject;
} bank;

typedef struct {
    vv_jobs jobs;
    unsigned opens, closes, calls;
    int fail_close, payload_failure;
} backend;

static unsigned read32(const unsigned char *data)
{
    return data[0] | (unsigned) data[1] << 8 |
           (unsigned) data[2] << 16 | (unsigned) data[3] << 24;
}

static unsigned char *load(const char *path, size_t *bytes)
{
    FILE *file = fopen(path, "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    long size = ftell(file);
    assert(size > 0 && size < 64 * 1024 * 1024 && !fseek(file, 0, SEEK_SET));
    unsigned char *data = malloc(size);
    assert(data && fread(data, 1, size, file) == (size_t) size && !fclose(file));
    *bytes = size;
    return data;
}

static int read_at(void *context, uint64_t offset, void *data, size_t bytes)
{
    bank *input = context;
    ++input->reads;
    assert(bytes <= VV_FSB_READ_BYTES && offset <= input->packet_bytes);
    assert(bytes <= input->packet_bytes - offset);
    memcpy(data, input->packets + offset, bytes);
    return VV_OK;
}

static int resolve(void *context, unsigned sample, vv_fsb_source *source,
                     const unsigned char **setup, size_t *bytes)
{
    bank *input = context;
    assert(sample < 2);
    ++input->resolves;
    if (input->reject == 1)
        return VV_BAD_PACKET;
    *source = input->source;
    if (input->reject == 2)
        ++source->frames;
    *setup = input->setup;
    *bytes = input->setup_bytes;
    return VV_OK;
}

static int execute(void *context, const void *request, size_t bytes,
                     int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    backend *state = context;
    unsigned operation = read32(request);
    ++state->calls;
    int result = vv_jobs_execute(&state->jobs, request, bytes, pcm, capacity, reply);
    if (operation == VV_JOB_OPEN && !result)
        ++state->opens;
    if (operation == VV_JOB_CLOSE) {
        ++state->closes;
        if (state->fail_close)
            return VV_BAD_PACKET;
    }
    if (!result && operation == (unsigned) state->payload_failure)
        reply->status = VV_BAD_PACKET;
    return result;
}

static void check_payload_errors(const bank *input, backend *state)
{
    for (unsigned operation = VV_JOB_OPEN; operation <= VV_JOB_CLOSE; ++operation) {
        state->payload_failure = operation == VV_JOB_OPEN ? operation : 0;
        vv_fsb_stream *stream = vv_fsb_stream_open(&input->source, input->setup,
            input->setup_bytes, execute, state);
        if (operation == VV_JOB_OPEN) {
            assert(!stream);
            continue;
        }
        assert(stream);
        const unsigned char *data;
        unsigned available;
        if (operation == VV_JOB_RESTART) {
            // Leave the first windows behind so returning to zero needs reset.
            assert(input->pcm_bytes > VV_FSB_PCM_CACHE_BYTES);
            assert(!vv_fsb_stream_window(stream, input->pcm_bytes - 1, &data, &available));
        }
        state->payload_failure = operation;
        if (operation == VV_JOB_CLOSE) {
            assert(vv_fsb_stream_close(stream) == VV_BAD_PACKET);
        } else {
            assert(vv_fsb_stream_window(stream, 0, &data, &available) != VV_OK);
            state->payload_failure = 0;
            assert(vv_fsb_stream_close(stream) == VV_OK);
        }
    }
    state->payload_failure = 0;
    assert(state->opens == state->closes);
}

static void prepare(bank *output, const char *fixture, const char *reference)
{
    output->fixture = load(fixture, &output->fixture_bytes);
    output->pcm = load(reference, &output->pcm_bytes);
    const unsigned char *cursor = output->fixture;
    const unsigned char *end = cursor + output->fixture_bytes;
    assert(output->fixture_bytes > 42 && !memcmp(cursor, "VVP1", 4));
    output->source.frames = read32(cursor + 4);
    output->source.channels = cursor[23];
    output->source.rate = read32(cursor + 24);
    output->source.block_sizes = cursor[40];
    assert(output->pcm_bytes == (size_t) output->source.frames * output->source.channels * 2);
    cursor += 8;
    for (unsigned header = 0; header < 3; ++header) {
        assert(end - cursor >= 4);
        unsigned bytes = read32(cursor);
        cursor += 4;
        assert(bytes <= (size_t) (end - cursor));
        if (header == 2) {
            output->setup = cursor;
            output->setup_bytes = bytes;
        }
        cursor += bytes;
    }
    assert(end - cursor >= 4);
    unsigned count = read32(cursor);
    cursor += 4;
    output->packets = calloc(1, output->fixture_bytes + 2);
    assert(output->packets);
    for (unsigned packet = 0; packet < count; ++packet) {
        assert(end - cursor >= 4);
        unsigned bytes = read32(cursor);
        cursor += 4;
        assert(bytes && bytes <= 65535 && bytes <= (size_t) (end - cursor));
        unsigned char *destination = output->packets + output->packet_bytes;
        destination[0] = bytes;
        destination[1] = bytes >> 8;
        memcpy(destination + 2, cursor, bytes);
        output->packet_bytes += bytes + 2;
        cursor += bytes;
    }
    assert(cursor == end);
    output->packet_bytes += 2;
    output->source.read_at = read_at;
    output->source.context = output;
    output->source.bytes = output->packet_bytes;
    unsigned pcm_bytes = output->pcm_bytes;
    output->samples[0] = (vv_pcm_sample) {37, pcm_bytes, output->source.frames, output->source.channels};
    output->samples[1] = output->samples[0];
    output->samples[1].offset += pcm_bytes + 19;
    unsigned tail = output->samples[1].offset + pcm_bytes + 11;
    output->golden = calloc(1, tail + 7);
    assert(output->golden);
    memcpy(output->golden, "file prefix", 11);
    memcpy(output->golden + tail, "suffix!", 7);
    for (unsigned i = 0; i < 2; ++i)
        memcpy(output->golden + output->samples[i].offset, output->pcm, pcm_bytes);
    output->layout = (vv_fsb_layout) {
        .file_bytes = tail + 7, .prefix_bytes = 11, .tail_offset = tail, .tail_bytes = 7,
        .count = 2, .prefix = output->golden, .tail = output->golden + tail,
        .samples = output->samples
    };
}

static void check(vv_fsb_file *file, const bank *input, unsigned bytes)
{
    unsigned char buffer[32771];
    assert(bytes <= sizeof(buffer));
    unsigned position = vv_fsb_file_position(file);
    unsigned expected = input->layout.file_bytes - position;
    if (expected > bytes)
        expected = bytes;
    unsigned received = 99;
    assert(vv_fsb_file_read(file, buffer, bytes, &received) == VV_OK);
    assert(received == expected && vv_fsb_file_position(file) == position + expected);
    assert(!memcmp(buffer, input->golden + position, received));
}

int main(int argc, char **argv)
{
    if (argc != 5) {
        fprintf(stderr, "usage: %s first.vvp first.pcm second.vvp second.pcm\n", argv[0]);
        return 2;
    }
#ifdef VV_TEST_MEP_ARENA
    extern void vv_arena_init(void *, size_t);
    static uint64_t arena[0x19f000 / sizeof(uint64_t)];
    vv_arena_init(arena, sizeof(arena));
#endif
    bank banks[2] = {0};
    backend state = {0};
    vv_jobs_init(&state.jobs);
    for (unsigned i = 0; i < 2; ++i)
        prepare(&banks[i], argv[1 + i * 2], argv[2 + i * 2]);
    check_payload_errors(&banks[0], &state);
    state.opens = state.closes = state.calls = 0;
    vv_fsb_file *files[4];
    for (unsigned i = 0; i < 4; ++i) {
        bank *input = &banks[i / 2];
        files[i] = vv_fsb_file_open(&input->layout, resolve, input, execute, &state);
        assert(files[i]);
        check(files[i], input, 37);
    }
    assert(!state.calls && !banks[0].resolves && !banks[1].resolves);
    unsigned remaining;
    do {
        remaining = 0;
        for (unsigned i = 0; i < 4; ++i) {
            bank *input = &banks[i / 2];
            if (vv_fsb_file_position(files[i]) < input->layout.file_bytes) {
                check(files[i], input, 8191 + i);
                ++remaining;
            }
        }
    } while (remaining);
    assert(state.opens == 8 && state.closes == 4);
    for (unsigned i = 0; i < 4; ++i) {
        bank *input = &banks[i / 2];
        unsigned last = input->samples[1].offset + input->samples[1].bytes;
        assert(vv_fsb_file_seek(files[i], last - 5) == VV_OK);
        check(files[i], input, 32771);
        assert(vv_fsb_file_seek(files[i], input->samples[0].offset + 3) == VV_OK);
        check(files[i], input, 32771);
        assert(vv_fsb_file_close(files[i]) == VV_OK);
    }
    assert(state.opens == state.closes);

    bank *input = &banks[0];
    vv_fsb_file *file = vv_fsb_file_open(&input->layout, resolve, input, execute, &state);
    assert(file);
    input->reject = 1;
    unsigned char buffer[64];
    unsigned received;
    assert(vv_fsb_file_read(file, buffer, sizeof(buffer), &received) == VV_BAD_PACKET);
    assert(received == 37 && vv_fsb_file_position(file) == 37);
    input->reject = 2;
    unsigned opens = state.opens;
    assert(vv_fsb_file_read(file, buffer, 1, &received) == VV_INVALID && !received);
    assert(state.opens == opens);
    input->reject = 0;
    check(file, input, 64);
    state.fail_close = 1;
    assert(vv_fsb_file_seek(file, input->samples[1].offset) == VV_OK);
    assert(vv_fsb_file_read(file, buffer, 1, &received) == VV_BAD_PACKET && !received);
    unsigned calls = state.calls;
    assert(vv_fsb_file_read(file, buffer, 1, &received) == VV_BAD_PACKET);
    assert(vv_fsb_file_seek(file, 0) == VV_BAD_PACKET && state.calls == calls);
    assert(vv_fsb_file_close(file) == VV_BAD_PACKET);
    assert(state.opens == state.closes);
    vv_jobs_clear(&state.jobs);
    for (unsigned i = 0; i < 2; ++i) {
        free(banks[i].fixture);
        free(banks[i].packets);
        free(banks[i].pcm);
        free(banks[i].golden);
    }
    puts("PASS two banks/four files: full PCM, interleaving, seeks, transport and codec failures");
    return 0;
}
