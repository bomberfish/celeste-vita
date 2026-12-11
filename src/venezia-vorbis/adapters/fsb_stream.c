/* Bounded original-bank reads, independent of FMOD, stdio and Vita transport. */
#include "vnz_vorbis_fsb.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t start, bytes;
    int16_t pcm[VV_FSB_PCM_BYTES / 2];
} pcm_window;

struct vv_fsb_stream {
    vv_fsb_source source;
    vv_packet_modes modes;
    vv_fsb_job_fn execute;
    void *job_context;
    uint32_t handle, cursor, decoded_frames, restart_frame;
    uint32_t cache_start, cache_bytes;
    unsigned current_window;
    unsigned pending_packets, request_bytes, next_length;
    int length_ready, final_queued, failed;
    unsigned char request[VV_JOB_INPUT_LIMIT];
    unsigned char cache[VV_FSB_READ_BYTES];
    pcm_window windows[VV_FSB_PCM_WINDOWS];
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

static int read_bytes(vv_fsb_stream *stream, uint32_t offset, void *data, size_t bytes)
{
    if (offset > stream->source.bytes || bytes > stream->source.bytes - offset)
        return -1;
    unsigned char *output = data;
    while (bytes) {
        if (offset < stream->cache_start || offset - stream->cache_start >= stream->cache_bytes) {
            unsigned count = stream->source.bytes - offset;
            if (count > sizeof(stream->cache))
                count = sizeof(stream->cache);
            /* Publish the new cache range only after a successful exact read. */
            stream->cache_bytes = 0;
            if (stream->source.read_at(stream->source.context, stream->source.offset + offset,
                                       stream->cache, count))
                return -1;
            stream->cache_start = offset;
            stream->cache_bytes = count;
        }
        unsigned within = offset - stream->cache_start;
        unsigned count = stream->cache_bytes - within;
        if (count > bytes)
            count = (unsigned) bytes;
        memcpy(output, stream->cache + within, count);
        output += count;
        offset += count;
        bytes -= count;
    }
    return 0;
}

static int packet_length(vv_fsb_stream *stream, uint32_t offset, unsigned *length)
{
    if (offset > stream->source.bytes)
        return -1;
    unsigned remaining = stream->source.bytes - offset;
    unsigned char header[2] = {0};
    if (read_bytes(stream, offset, header, remaining < 2 ? remaining : 2))
        return -1;
    *length = header[0] | (unsigned) header[1] << 8;
    /* A zero terminator or zero alignment byte may end the padded sample. */
    return *length && (remaining < 2 || *length > remaining - 2) ? -1 : 0;
}

static int control(vv_fsb_stream *stream, unsigned operation)
{
    memset(stream->request, 0, 16);
    write32(stream->request, operation);
    write32(stream->request + 4, stream->handle);
    vv_job_reply reply;
    int result = stream->execute(stream->job_context, stream->request, 16, NULL, 0, &reply);
    // A delivered worker reply can still contain an ordinary codec failure.
    return result ? result : reply.status;
}

int vv_fsb_stream_close(vv_fsb_stream *stream)
{
    if (!stream)
        return 0;
    int result = stream->handle ? control(stream, VV_JOB_CLOSE) : 0;
    free(stream);
    return result;
}


/* Optional failure reporting; no additional work on a successful open. */
static vv_fsb_stream *open_failure(const vv_fsb_source *source, unsigned reason,
                                    unsigned detail, int transport,
                                    const vv_job_reply *reply)
{
#ifdef VV_FSB_OPEN_DIAGNOSTICS
    vv_fsb_open_failure(source, reason, detail, sizeof(vv_fsb_stream), transport, reply);
#else
    (void) source;
    (void) reason;
    (void) detail;
    (void) transport;
    (void) reply;
#endif
    return NULL;
}

vv_fsb_stream *vv_fsb_stream_open(const vv_fsb_source *source,
                                 const unsigned char *setup, size_t setup_bytes,
                                 vv_fsb_job_fn execute, void *job_context)
{
    if (!source || !source->read_at || !execute || !setup || setup_bytes < 7 ||
        memcmp(setup, "\005vorbis", 7) || setup_bytes > VV_JOB_INPUT_LIMIT - 74 ||
        source->bytes < 3 || source->offset > UINT64_MAX - source->bytes ||
        !source->frames || source->channels < 1 || source->channels > 2 || !source->rate ||
        source->frames > UINT32_MAX / (source->channels * 2) ||
        (source->block_sizes & 15) < 6 || (source->block_sizes >> 4) > 13 ||
        (source->block_sizes & 15) > (source->block_sizes >> 4) ||
        (source->seekpoint_count && !source->seekpoints))
        return open_failure(source, 1, 0, 0, NULL);
    for (unsigned i = 0; i < source->seekpoint_count; ++i) {
        const vv_fsb_seekpoint *point = &source->seekpoints[i];
        if (!point->frame || point->frame >= source->frames ||
            point->packet_offset > source->bytes - 3 ||
            (i && (point->frame <= source->seekpoints[i - 1].frame ||
                   point->packet_offset <= source->seekpoints[i - 1].packet_offset)))
            return open_failure(source, 2, i, 0, NULL);
    }
    vv_fsb_stream *stream = calloc(1, sizeof(*stream));
    if (!stream)
        return open_failure(source, 3, 0, 0, NULL);
    stream->source = *source;
    if (source->packet_modes) {
        const vv_packet_modes *modes = source->packet_modes;
        unsigned bits = 0;
        for (unsigned count = modes->mode_count ? modes->mode_count - 1 : 0; count; count >>= 1)
            ++bits;
        if (!modes->mode_count || modes->mode_count > 64 || modes->mode_bits != bits ||
            modes->block_sizes != source->block_sizes) {
            open_failure(source, 4, 0, 0, NULL);
            free(stream);
            return NULL;
        }
        for (unsigned i = 0; i < modes->mode_count; ++i) {
            if (modes->block_flags[i] > 1) {
                open_failure(source, 5, i, 0, NULL);
                free(stream);
                return NULL;
            }
        }
        stream->modes = *modes;
        stream->source.packet_modes = &stream->modes;
    }
    stream->execute = execute;
    stream->job_context = job_context;

    unsigned char identification[30] = {1, 'v', 'o', 'r', 'b', 'i', 's'};
    identification[11] = source->channels;
    write32(identification + 12, source->rate);
    identification[28] = source->block_sizes;
    identification[29] = 1;
    const unsigned char comment[16] = {3, 'v', 'o', 'r', 'b', 'i', 's',
                                      0, 0, 0, 0, 0, 0, 0, 0, 1};
    write32(stream->request, VV_JOB_OPEN);
    write32(stream->request + 16, sizeof(identification));
    memcpy(stream->request + 20, identification, sizeof(identification));
    write32(stream->request + 50, sizeof(comment));
    memcpy(stream->request + 54, comment, sizeof(comment));
    write32(stream->request + 70, (uint32_t) setup_bytes);
    memcpy(stream->request + 74, setup, setup_bytes);
    vv_job_reply reply = {0};
    int result = execute(job_context, stream->request, 74 + setup_bytes, NULL, 0, &reply);
    if (!result)
        stream->handle = reply.handle;
    if (result || reply.status || !stream->handle ||
        reply.channels != source->channels || reply.rate != source->rate) {
        open_failure(source, 6, 0, result, &reply);
        vv_fsb_stream_close(stream);
        return NULL;
    }
    return stream;
}

static unsigned packet_block_size(const vv_fsb_stream *stream, unsigned char header)
{
    unsigned shift = 0;
    if (stream->modes.mode_count) {
        unsigned mode = (header >> 1) & ((1u << stream->modes.mode_bits) - 1);
        if ((header & 1) || mode >= stream->modes.mode_count)
            return 0;
        shift = stream->modes.block_flags[mode] * 4;
    }
    /* Without modes, the short block gives a conservative output estimate. */
    return 1u << ((stream->source.block_sizes >> shift) & 15);
}

static int append_window(vv_fsb_stream *stream, pcm_window *window, unsigned window_bytes)
{
    unsigned output_bytes = window_bytes - window->bytes;
    unsigned capacity = output_bytes / (stream->source.channels * 2);
    unsigned projected = 0, previous_block = 0;

    if (!stream->pending_packets)
        stream->request_bytes = 16;

    /* Retain unconsumed packets, then top up for the current PCM window.
     * Counting overlap between packets excludes the first priming packet and
     * works whether the worker already has buffered output or starts fresh. */
    unsigned offset = 16;
    for (unsigned i = 0; i < stream->pending_packets; ++i) {
        unsigned block = packet_block_size(stream, stream->request[offset + 16]);
        if (!block)
            return -1;
        if (previous_block)
            projected += (previous_block + block) / 4;
        previous_block = block;
        offset += 16 + read32(stream->request + offset);
    }

    while (!stream->final_queued && projected < capacity) {
        if (!stream->length_ready) {
            if (packet_length(stream, stream->cursor, &stream->next_length))
                return -1;
            stream->length_ready = 1;
        }
        unsigned length = stream->next_length;
        if (!length || length > VV_JOB_INPUT_LIMIT - 32)
            return -1;
        if (length + 16 > VV_JOB_INPUT_LIMIT - stream->request_bytes)
            break;
        unsigned char *record = stream->request + stream->request_bytes;
        uint32_t next = stream->cursor + 2 + length;
        if (read_bytes(stream, stream->cursor + 2, record + 16, length) ||
            packet_length(stream, next, &stream->next_length))
            return -1;
        unsigned block = packet_block_size(stream, record[16]);
        if (!block)
            return -1;
        if (previous_block)
            projected += (previous_block + block) / 4;
        previous_block = block;
        /* Retain lookahead even when its two-byte prefix straddles cache
         * blocks; rereading that prefix would seek back into the old block. */
        stream->final_queued = stream->next_length == 0;
        write32(record, length);
        /* The decoder's granule origin resets along with its overlap. */
        write32(record + 4, stream->final_queued ?
                stream->source.frames - stream->restart_frame : UINT32_MAX);
        write32(record + 8, stream->final_queued ? 0 : UINT32_MAX);
        write32(record + 12, stream->final_queued);
        stream->request_bytes += 16 + length;
        stream->cursor = next;
        ++stream->pending_packets;
    }
    write32(stream->request, VV_JOB_DECODE);
    write32(stream->request + 4, stream->handle);
    write32(stream->request + 8, stream->pending_packets);
    write32(stream->request + 12, capacity);
    vv_job_reply reply;
    if (stream->execute(stream->job_context, stream->request, stream->request_bytes,
                         window->pcm + window->bytes / 2, output_bytes, &reply) ||
        reply.status || reply.handle != stream->handle || reply.channels != stream->source.channels ||
        (!reply.frames && !reply.packets_consumed) || reply.packets_consumed > stream->pending_packets ||
        reply.frames > capacity || reply.frames > stream->source.frames - stream->decoded_frames)
        return -1;
    /* Keep unconsumed packets in the request buffer. Re-reading the original
     * batch for every PCM window would thrash the small compressed cache. */
    unsigned consumed = 16;
    for (unsigned i = 0; i < reply.packets_consumed; ++i)
        consumed += 16 + read32(stream->request + consumed);
    unsigned remaining = stream->request_bytes - consumed;
    memmove(stream->request + 16, stream->request + consumed, remaining);
    stream->request_bytes = 16 + remaining;
    stream->pending_packets -= reply.packets_consumed;
    window->bytes += reply.frames * stream->source.channels * 2;
    stream->decoded_frames += reply.frames;
    return stream->decoded_frames == stream->source.frames &&
           (!stream->final_queued || stream->pending_packets) ? -1 : 0;
}


static int fill_window(vv_fsb_stream *stream, unsigned window_bytes)
{
    unsigned next = (stream->current_window + 1) % VV_FSB_PCM_WINDOWS;
    pcm_window *window = &stream->windows[next];
    unsigned capacity = window_bytes / (stream->source.channels * 2);
    int finish_tail = stream->source.frames - stream->decoded_frames <= capacity;
    window->start = stream->decoded_frames * stream->source.channels * 2;
    window->bytes = 0;

    /* A final granule can be shorter than one packet. Keep that tail in the
     * current buffer when it fits, without increasing the cache allocation. */
    do {
        if (append_window(stream, window, window_bytes))
            return -1;
    } while (!window->bytes ||
             (finish_tail && stream->decoded_frames < stream->source.frames));
    stream->current_window = next;
    return 0;
}

static int packet_block(vv_fsb_stream *stream, uint32_t offset, unsigned *bytes, unsigned *block)
{
    unsigned char header;
    if (packet_length(stream, offset, bytes) || !*bytes ||
        read_bytes(stream, offset + 2, &header, 1) || (header & 1))
        return -1;
    unsigned mode = (header >> 1) & ((1u << stream->modes.mode_bits) - 1);
    if (mode >= stream->modes.mode_count)
        return -1;
    unsigned shift = stream->modes.block_flags[mode] * 4;
    *block = 1u << ((stream->modes.block_sizes >> shift) & 15);
    return 0;
}

/* Advance the coarse anchor by reading packet headers, retaining one full
 * preroll packet. Vorbis output between adjacent blocks is (a + b) / 4. */
static int refine_anchor(vv_fsb_stream *stream, unsigned target, uint32_t *cursor, uint32_t *frame)
{
    if (!stream->modes.mode_count || *frame == target)
        return 0;
    unsigned bytes, block;
    if (packet_block(stream, *cursor, &bytes, &block))
        return -1;
    while (*frame < target) {
        uint32_t next = *cursor + 2 + bytes;
        unsigned next_bytes, next_block;
        if (packet_length(stream, next, &next_bytes))
            return -1;
        if (!next_bytes)
            break;
        if (packet_block(stream, next, &next_bytes, &next_block))
            return -1;
        unsigned step = (block + next_block) / 4;
        if (step > target - *frame)
            break;
        *cursor = next;
        *frame += step;
        bytes = next_bytes;
        block = next_block;
    }
    return 0;
}

int vv_fsb_stream_window_limit(vv_fsb_stream *stream, uint32_t offset,
                               unsigned window_bytes,
                               const unsigned char **data, unsigned *available)
{
    if (!stream || !data || !available || stream->failed ||
        !window_bytes || window_bytes > VV_FSB_PCM_BYTES ||
        window_bytes % (stream->source.channels * 2) ||
        offset >= stream->source.frames * stream->source.channels * 2)
        return -1;
    /* Small backward reads must not rewind the decoder. Keep its pending
     * packets and overlap at the newest window while serving cached history. */
    for (unsigned i = 0; i < VV_FSB_PCM_WINDOWS; ++i) {
        const pcm_window *cached = &stream->windows[i];
        if (offset >= cached->start && offset - cached->start < cached->bytes) {
            unsigned within = offset - cached->start;
            *data = (const unsigned char *) cached->pcm + within;
            *available = cached->bytes - within;
            return 0;
        }
    }
    pcm_window *window = &stream->windows[stream->current_window];
    unsigned frame = offset / (stream->source.channels * 2);
    unsigned low = 0, high = stream->source.seekpoint_count;
    while (low < high) {
        unsigned middle = low + (high - low) / 2;
        if (stream->source.seekpoints[middle].frame <= frame)
            low = middle + 1;
        else
            high = middle;
    }
    const vv_fsb_seekpoint *anchor = low ? &stream->source.seekpoints[low - 1] : NULL;
    unsigned window_frames = window_bytes / (stream->source.channels * 2);
    /* Distant forward seeks should scan packet headers, not synthesize all
     * intervening audio. Sequential refills still continue the live decoder. */
    int forward_jump = frame > stream->decoded_frames &&
        (!window->bytes || frame - stream->decoded_frames >= window_frames);
    if (offset < window->start || (anchor && anchor->frame > stream->decoded_frames) ||
        (stream->modes.mode_count && forward_jump)) {
        if (control(stream, VV_JOB_RESTART)) {
            stream->failed = 1;
            return -1;
        }
        stream->cursor = anchor ? anchor->packet_offset : 0;
        stream->restart_frame = anchor ? anchor->frame : 0;
        if (refine_anchor(stream, frame, &stream->cursor, &stream->restart_frame)) {
            stream->failed = 1;
            return -1;
        }
        stream->decoded_frames = stream->restart_frame;
        for (unsigned i = 0; i < VV_FSB_PCM_WINDOWS; ++i)
            stream->windows[i].bytes = 0;
        window->start = stream->restart_frame * stream->source.channels * 2;
        stream->cache_bytes = 0;
        stream->pending_packets = 0;
        stream->length_ready = 0;
        stream->final_queued = 0;
    }
    while (offset >= window->start + window->bytes) {
        if (fill_window(stream, window_bytes)) {
            stream->failed = 1;
            return -1;
        }
        window = &stream->windows[stream->current_window];
    }
    unsigned within = offset - window->start;
    *data = (const unsigned char *) window->pcm + within;
    *available = window->bytes - within;
    return 0;
}

int vv_fsb_stream_window(vv_fsb_stream *stream, uint32_t offset,
                         const unsigned char **data, unsigned *available)
{
    return vv_fsb_stream_window_limit(stream, offset, VV_FSB_PCM_BYTES, data, available);
}
