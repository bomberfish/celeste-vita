/* Test adapter from VVP packet fixtures to bounded decoder jobs. */
#include "bounded_fixture.h"
#include <stdlib.h>
#include <string.h>

struct vv_bounded_fixture {
    vv_probe_job_fn execute;
    const unsigned char *audio, *cursor, *end;
    unsigned frames, channels, packet_count, packet, decoded_frames;
    unsigned window_start, window_bytes;
    uint32_t handle;
    unsigned char request[VV_JOB_INPUT_LIMIT];
    int16_t pcm[VV_FIXTURE_WINDOW_BYTES / 2];
};

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static void write32(unsigned char *data, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        data[i] = value >> (i * 8);
}

static int control(vv_bounded_fixture *stream, unsigned operation)
{
    memset(stream->request, 0, 16);
    write32(stream->request, operation);
    write32(stream->request + 4, stream->handle);
    vv_job_reply reply;
    return stream->execute(stream->request, 16, NULL, 0, &reply);
}

int vv_bounded_fixture_close(vv_bounded_fixture *stream)
{
    if (!stream)
        return 0;
    int result = stream->handle ? control(stream, VV_JOB_CLOSE) : 0;
    free(stream);
    return result;
}

vv_bounded_fixture *vv_bounded_fixture_open(const unsigned char *fixture, size_t bytes,
                                            unsigned frames, unsigned channels,
                                            vv_probe_job_fn execute)
{
    if (!fixture || bytes < 8 || !execute || memcmp(fixture, "VVP1", 4) ||
        read32(fixture + 4) != frames || !frames || channels < 1 || channels > 2 ||
        frames > UINT32_MAX / (channels * 2))
        return NULL;
    size_t offset = 8;
    for (unsigned i = 0; i < 3; ++i) {
        if (bytes - offset < 4 || read32(fixture + offset) > bytes - offset - 4)
            return NULL;
        offset += 4 + read32(fixture + offset);
    }
    size_t headers = offset - 8;
    if (headers > VV_JOB_INPUT_LIMIT - 16 || bytes - offset < 4)
        return NULL;
    unsigned count = read32(fixture + offset);
    if (!count || count > bytes / 4)
        return NULL;
    vv_bounded_fixture *stream = calloc(1, sizeof(*stream));
    if (!stream)
        return NULL;
    stream->execute = execute;
    stream->audio = stream->cursor = fixture + offset + 4;
    stream->end = fixture + bytes;
    stream->frames = frames;
    stream->channels = channels;
    stream->packet_count = count;
    write32(stream->request, VV_JOB_OPEN);
    memcpy(stream->request + 16, fixture + 8, headers);
    vv_job_reply reply;
    int result = execute(stream->request, 16 + headers, NULL, 0, &reply);
    if (!result)
        stream->handle = reply.handle;
    if (result || !stream->handle || reply.channels != channels) {
        vv_bounded_fixture_close(stream);
        return NULL;
    }
    return stream;
}

static int fill_window(vv_bounded_fixture *stream)
{
    const unsigned char *input = stream->cursor;
    unsigned batch = 0;
    size_t size = 16;
    while (stream->packet + batch < stream->packet_count && batch < 17) {
        if (stream->end - input < 4)
            return -1;
        unsigned bytes = read32(input);
        if (!bytes || bytes > (size_t) (stream->end - input - 4))
            return -1;
        if (size > VV_JOB_INPUT_LIMIT - 16 || bytes > VV_JOB_INPUT_LIMIT - size - 16)
            break;
        unsigned last = stream->packet + batch + 1 == stream->packet_count;
        write32(stream->request + size, bytes);
        write32(stream->request + size + 4, last ? stream->frames : UINT32_MAX);
        write32(stream->request + size + 8, last ? 0 : UINT32_MAX);
        write32(stream->request + size + 12, last);
        memcpy(stream->request + size + 16, input + 4, bytes);
        input += 4 + bytes;
        size += 16 + bytes;
        ++batch;
    }
    unsigned capacity = VV_FIXTURE_WINDOW_BYTES / (stream->channels * 2);
    write32(stream->request, VV_JOB_DECODE);
    write32(stream->request + 4, stream->handle);
    write32(stream->request + 8, batch);
    write32(stream->request + 12, capacity);
    vv_job_reply reply;
    if (stream->execute(stream->request, size, stream->pcm, sizeof(stream->pcm), &reply) ||
        reply.handle != stream->handle || reply.channels != stream->channels ||
        (!reply.frames && !reply.packets_consumed) || reply.packets_consumed > batch ||
        reply.frames > capacity || reply.frames > stream->frames - stream->decoded_frames)
        return -1;
    stream->window_start = stream->decoded_frames * stream->channels * 2;
    stream->window_bytes = reply.frames * stream->channels * 2;
    stream->decoded_frames += reply.frames;
    for (unsigned i = 0; i < reply.packets_consumed; ++i)
        stream->cursor += 4 + read32(stream->cursor);
    stream->packet += reply.packets_consumed;
    if (stream->decoded_frames == stream->frames &&
        (stream->packet != stream->packet_count || stream->cursor != stream->end))
        return -1;
    return 0;
}

int vv_bounded_fixture_window(vv_bounded_fixture *stream, unsigned offset,
                              const unsigned char **data, unsigned *available)
{
    if (!stream || !data || !available || offset >= stream->frames * stream->channels * 2)
        return -1;
    if (offset < stream->window_start) {
        if (control(stream, VV_JOB_RESTART))
            return -1;
        stream->cursor = stream->audio;
        stream->packet = stream->decoded_frames = 0;
        stream->window_start = stream->window_bytes = 0;
    }
    while (offset >= stream->window_start + stream->window_bytes) {
        if (fill_window(stream))
            return -1;
    }
    unsigned within = offset - stream->window_start;
    *data = (const unsigned char *) stream->pcm + within;
    *available = stream->window_bytes - within;
    return 0;
}
