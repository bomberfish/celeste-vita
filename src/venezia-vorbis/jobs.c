/* Bounded packet jobs shared by host validation and the future MeP service. */
#include "vnz_vorbis_jobs.h"
#include <stdlib.h>
#include <string.h>
#ifdef VV_ENABLE_PACKET_BATCH
#include "packet_batch.h"
#endif

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

void vv_jobs_init(vv_jobs *jobs)
{
    memset(jobs, 0, sizeof(*jobs));
    for (unsigned i = 0; i < VV_JOB_STREAMS; ++i)
        jobs->generations[i] = 1;
}

void vv_jobs_clear(vv_jobs *jobs)
{
    for (unsigned i = 0; i < VV_JOB_STREAMS; ++i) {
        vv_decoder_destroy(jobs->decoders[i]);
        jobs->decoders[i] = NULL;
        if (jobs->generations[i] <= 0xffffff)
            ++jobs->generations[i];
    }
    for (unsigned i = 0; i < VV_JOB_STREAMS; ++i) {
        vv_setup_release(jobs->setups[i]);
        free(jobs->setup_headers[i]);
        jobs->setups[i] = NULL;
        jobs->setup_headers[i] = NULL;
        jobs->setup_bytes[i] = jobs->setup_users[i] = 0;
    }
}

static int open_stream(vv_jobs *jobs, const unsigned char *data, size_t bytes,
                       vv_job_reply *reply)
{
    const unsigned char *encoded = data;
    size_t encoded_bytes = bytes;
    const uint8_t *headers[3];
    uint32_t lengths[3];
    for (unsigned i = 0; i < 3; ++i) {
        if (bytes < 4)
            return VV_INVALID;
        lengths[i] = read32(data);
        data += 4;
        bytes -= 4;
        if (!lengths[i] || lengths[i] > bytes)
            return VV_INVALID;
        headers[i] = data;
        data += lengths[i];
        bytes -= lengths[i];
    }
    if (bytes)
        return VV_INVALID;
    unsigned slot = 0;
    while (slot < VV_JOB_STREAMS &&
           (jobs->decoders[slot] || jobs->generations[slot] > 0xffffff))
        ++slot;
    if (slot == VV_JOB_STREAMS)
        return VV_NOMEM;
    unsigned setup_slot = 0;
    for (; setup_slot < VV_JOB_STREAMS; ++setup_slot) {
        if (jobs->setups[setup_slot] && jobs->setup_bytes[setup_slot] == encoded_bytes &&
            !memcmp(jobs->setup_headers[setup_slot], encoded, encoded_bytes))
            break;
    }
    if (setup_slot == VV_JOB_STREAMS) {
        /* Only evict a setup with no live stream references. Header bytes are
         * compared exactly; matching a checksum alone would not be sufficient. */
        /* Preserve formats warmed before playback while empty slots exist. */
        setup_slot = 0;
        while (setup_slot < VV_JOB_STREAMS && jobs->setups[setup_slot])
            ++setup_slot;
        if (setup_slot == VV_JOB_STREAMS) {
            setup_slot = 0;
            while (setup_slot < VV_JOB_STREAMS && jobs->setup_users[setup_slot])
                ++setup_slot;
            if (setup_slot == VV_JOB_STREAMS)
                return VV_NOMEM;
        }
        vv_setup_release(jobs->setups[setup_slot]);
        free(jobs->setup_headers[setup_slot]);
        jobs->setups[setup_slot] = NULL;
        jobs->setup_headers[setup_slot] = NULL;
        jobs->setup_bytes[setup_slot] = 0;
        vv_setup *setup = NULL;
        int result = vv_setup_create(headers, lengths, &setup);
        if (result != VV_OK)
            return result;
        unsigned char *copy = malloc(encoded_bytes);
        if (!copy) {
            vv_setup_release(setup);
            return VV_NOMEM;
        }
        memcpy(copy, encoded, encoded_bytes);
        jobs->setups[setup_slot] = setup;
        jobs->setup_headers[setup_slot] = copy;
        jobs->setup_bytes[setup_slot] = (uint32_t) encoded_bytes;
    }
    int result = vv_decoder_create_with_setup(jobs->setups[setup_slot], &jobs->decoders[slot]);
    if (result != VV_OK)
        return result;
    jobs->stream_setup[slot] = setup_slot;
    ++jobs->setup_users[setup_slot];
    reply->handle = jobs->generations[slot] << 8 | (slot + 1);
    reply->channels = vv_decoder_channels(jobs->decoders[slot]);
    reply->rate = vv_decoder_rate(jobs->decoders[slot]);
    return VV_OK;
}

static int validate_packets(const unsigned char *data, size_t bytes, unsigned count)
{
    for (unsigned i = 0; i < count; ++i) {
        if (bytes < 16)
            return VV_INVALID;
        uint32_t length = read32(data);
        uint64_t granule = read32(data + 4) | (uint64_t) read32(data + 8) << 32;
        uint32_t eos = read32(data + 12);
        if (!length || length > 65535 || length > bytes - 16 || eos > 1 ||
            (granule > INT64_MAX && granule != UINT64_MAX) || (eos && i + 1 != count))
            return VV_INVALID;
        data += 16 + length;
        bytes -= 16 + length;
    }
    return bytes ? VV_INVALID : VV_OK;
}

static int decode_packets(vv_decoder *decoder, const unsigned char *data,
                          unsigned count, unsigned frames, int16_t *pcm,
                          vv_job_reply *reply)
{
    unsigned channels = reply->channels;
    while (reply->frames < frames) {
        int got = vv_decoder_read(decoder, pcm + reply->frames * channels,
                                   frames - reply->frames);
        if (got < 0)
            return got;
        reply->frames += (unsigned) got;
        if (reply->frames == frames || reply->packets_consumed == count)
            break;
#ifdef VV_ENABLE_PACKET_BATCH
        vv_encoded_packet packets[VV_BATCH_TASKS];
        unsigned batch = count - reply->packets_consumed;
        if (batch > VV_BATCH_TASKS)
            batch = VV_BATCH_TASKS;
        const unsigned char *cursor = data;
        for (unsigned i = 0; i < batch; ++i) {
            packets[i].data = cursor + 16;
            packets[i].bytes = read32(cursor);
            packets[i].granule = (int64_t) (read32(cursor + 4) |
                                           (uint64_t) read32(cursor + 8) << 32);
            packets[i].eos = (int) read32(cursor + 12);
            cursor += 16 + packets[i].bytes;
        }
        unsigned written, consumed;
        int result = vv_decoder_decode_many(decoder, packets, batch,
                                            pcm + reply->frames * channels,
                                            frames - reply->frames, &written, &consumed);
        reply->frames += written;
        reply->packets_consumed += consumed;
        for (unsigned i = 0; i < consumed; ++i)
            data += 16 + packets[i].bytes;
        if (result != VV_OK)
            return result;
#else
        uint32_t length = read32(data);
        uint64_t granule = read32(data + 4) | (uint64_t) read32(data + 8) << 32;
        int result = vv_decoder_submit(decoder, data + 16, length,
                                       (int64_t) granule, (int) read32(data + 12));
        if (result != VV_OK)
            return result;
        ++reply->packets_consumed;
        data += 16 + length;
#endif
    }
    return VV_OK;
}

int vv_jobs_execute(vv_jobs *jobs, const void *request, size_t request_bytes,
                    int16_t *pcm, size_t pcm_bytes, vv_job_reply *reply)
{
    if (!reply)
        return VV_INVALID;
    memset(reply, 0, sizeof(*reply));
    reply->status = VV_INVALID;
    if (!jobs || !request || request_bytes < 16 || request_bytes > VV_JOB_INPUT_LIMIT)
        return reply->status;
    const unsigned char *data = request;
    unsigned operation = read32(data);
    uint32_t handle = read32(data + 4);
    unsigned count = read32(data + 8);
    unsigned frames = read32(data + 12);
    data += 16;
    request_bytes -= 16;
    if (operation == VV_JOB_OPEN) {
        if (handle || count || frames)
            return reply->status;
        reply->status = open_stream(jobs, data, request_bytes, reply);
        return reply->status;
    }

    unsigned slot = (handle & 255) - 1;
    if (slot >= VV_JOB_STREAMS || jobs->generations[slot] != handle >> 8 ||
        !jobs->decoders[slot])
        return reply->status;
    vv_decoder *decoder = jobs->decoders[slot];
    reply->handle = handle;
    reply->channels = vv_decoder_channels(decoder);
    reply->rate = vv_decoder_rate(decoder);
    if (operation == VV_JOB_DECODE) {
        if (!pcm || !frames || frames > VV_JOB_OUTPUT_LIMIT / (reply->channels * 2) ||
            (size_t) frames * reply->channels * 2 > pcm_bytes ||
            validate_packets(data, request_bytes, count) != VV_OK)
            return reply->status;
        reply->status = decode_packets(decoder, data, count, frames, pcm, reply);
    } else if (!request_bytes && !count && !frames) {
        if (operation == VV_JOB_RESTART)
            reply->status = vv_decoder_restart(decoder);
        else if (operation == VV_JOB_CLOSE) {
            vv_decoder_destroy(decoder);
            jobs->decoders[slot] = NULL;
            --jobs->setup_users[jobs->stream_setup[slot]];
            ++jobs->generations[slot];
            reply->status = VV_OK;
        }
    }
    return reply->status;
}
