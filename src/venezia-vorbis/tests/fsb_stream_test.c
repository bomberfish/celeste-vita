/* Compare direct bank reads, seeks and I/O failures with independent PCM. */
#include "vnz_vorbis_fsb.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

typedef struct {
    FILE *file;
    uint64_t bias, bytes;
    unsigned calls, maximum;
    int fail;
} reader;

static vv_jobs jobs;
static unsigned executed_jobs;
static uint64_t synthesized_frames;
static unsigned pcm_stride, window_requests;
static int varied_window_limits;
#ifdef VV_TEST_MEP_ARENA
extern void vv_arena_init(void *memory, size_t bytes);
static uint64_t arena[2 * 1024 * 1024 / sizeof(uint64_t)];
#endif

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static int read_at(void *context, uint64_t offset, void *data, size_t bytes)
{
    reader *input = context;
    ++input->calls;
    if (bytes > input->maximum)
        input->maximum = (unsigned) bytes;
    input->bytes += bytes;
    if (input->fail || bytes > VV_FSB_READ_BYTES || offset < input->bias)
        return -1;
    offset -= input->bias;
    if ((uint64_t) (off_t) offset != offset || fseeko(input->file, (off_t) offset, SEEK_SET))
        return -1;
    return fread(data, 1, bytes, input->file) == bytes ? 0 : -1;
}

static int execute(void *context, const void *request, size_t bytes, int16_t *pcm,
                    size_t pcm_bytes, vv_job_reply *reply)
{
    ++executed_jobs;
    int result = vv_jobs_execute(context, request, bytes, pcm, pcm_bytes, reply);
    if (!result && !reply->status && read32(request) == VV_JOB_DECODE)
        synthesized_frames += reply->frames;
    return result;
}

static unsigned char *load(const char *path, size_t *bytes)
{
    FILE *file = fopen(path, "rb");
    if (!file)
        return NULL;
    if (fseeko(file, 0, SEEK_END)) {
        fclose(file);
        return NULL;
    }
    off_t size = ftello(file);
    if (size <= 0 || (uint64_t) size > SIZE_MAX || fseeko(file, 0, SEEK_SET)) {
        fclose(file);
        return NULL;
    }
    unsigned char *data = malloc((size_t) size);
    if (!data || fread(data, 1, (size_t) size, file) != (size_t) size) {
        free(data);
        data = NULL;
    }
    fclose(file);
    *bytes = (size_t) size;
    return data;
}

static int get_window(vv_fsb_stream *stream, unsigned offset,
                       const unsigned char **data, unsigned *available)
{
    if (!varied_window_limits)
        return vv_fsb_stream_window(stream, offset, data, available);
    unsigned limits[] = {4096, VV_FSB_PCM_BYTES, pcm_stride, VV_FSB_PCM_BYTES / 2};
    unsigned limit = limits[window_requests++ % 4];
    return vv_fsb_stream_window_limit(stream, offset, limit, data, available);
}

static int check(vv_fsb_stream *stream, const unsigned char *golden, unsigned size,
                  unsigned offset, unsigned bytes)
{
    while (bytes) {
        const unsigned char *data;
        unsigned available;
        if (get_window(stream, offset, &data, &available) || !available ||
            available > VV_FSB_PCM_BYTES || available > size - offset)
            return -1;
        unsigned count = available < bytes ? available : bytes;
        if (memcmp(data, golden + offset, count)) {
            fprintf(stderr, "PCM mismatch at byte %u\n", offset);
            return -1;
        }
        offset += count;
        bytes -= count;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 6 && argc != 7) {
        fprintf(stderr, "usage: %s bank sources.bin sample-index setup.bin reference.pcm [seek.bin]\n", argv[0]);
        return 2;
    }
    size_t table_bytes = 0, setup_bytes = 0, pcm_bytes = 0;
    unsigned char *table = load(argv[2], &table_bytes);
    unsigned char *setup = load(argv[4], &setup_bytes);
    unsigned char *golden = load(argv[5], &pcm_bytes);
    vv_fsb_seekpoint *points = NULL;
    unsigned index = (unsigned) strtoul(argv[3], NULL, 10);
    reader input = {.file = fopen(argv[1], "rb")};
    vv_fsb_stream *stream = NULL;
    int result = 1;
    uint64_t tail_seek_bytes = 0;
    unsigned checked_seekpoints = 0;
    const char *stage = "inputs";
#ifdef VV_TEST_MEP_ARENA
    vv_arena_init(arena, sizeof(arena));
#endif
    vv_jobs_init(&jobs);
    if (!table || !setup || !golden || !input.file || table_bytes < 8 ||
        memcmp(table, "VVS1", 4) || index >= read32(table + 4) ||
        (uint64_t) read32(table + 4) * 32 + 8 != table_bytes)
        goto finished;
    const unsigned char *record = table + 8 + index * 32;
    vv_fsb_source source = {
        .read_at = read_at, .context = &input,
        .offset = read32(record) | (uint64_t) read32(record + 4) << 32,
        .bytes = read32(record + 8), .frames = read32(record + 12),
        .channels = read32(record + 16), .rate = read32(record + 20),
        .block_sizes = (uint8_t) read32(record + 28)
    };
    pcm_stride = source.channels * 2;
    varied_window_limits = getenv("VV_WINDOW_LIMITS") != NULL;
    if (argc == 7) {
        size_t index_bytes = 0;
        unsigned char *table = load(argv[6], &index_bytes);
        if (!table || index_bytes < 8 || memcmp(table, "VVI1", 4) || index >= read32(table + 4)) {
            free(table);
            goto finished;
        }
        size_t offset = 8;
        for (unsigned i = 0; i <= index; ++i) {
            if (index_bytes - offset < 4) {
                free(table);
                goto finished;
            }
            unsigned count = read32(table + offset);
            offset += 4;
            if (count > (index_bytes - offset) / 8) {
                free(table);
                goto finished;
            }
            if (i == index && count) {
                points = calloc(count, sizeof(*points));
                if (!points) {
                    free(table);
                    goto finished;
                }
                for (unsigned p = 0; p < count; ++p) {
                    points[p].frame = read32(table + offset + p * 8);
                    points[p].packet_offset = read32(table + offset + p * 8 + 4);
                }
                source.seekpoints = points;
                source.seekpoint_count = count;
            }
            offset += (size_t) count * 8;
        }
        free(table);
    }
    if (pcm_bytes > UINT32_MAX || (uint64_t) source.frames * source.channels * 2 != pcm_bytes)
        goto finished;
    unsigned size = (unsigned) pcm_bytes;
    vv_packet_modes modes;
    if (getenv("VV_FAST_SEEK")) {
        stage = "packet modes";
        if (vv_fsb_read_packet_modes(&source, setup, setup_bytes, &modes))
            goto finished;
        stage = "invalid packet modes";
        for (unsigned i = 0; i < 5; ++i) {
            vv_packet_modes invalid = modes;
            if (i == 0)
                invalid.mode_count = 0;
            else if (i == 1)
                invalid.mode_count = 65;
            else if (i == 2)
                ++invalid.mode_bits;
            else if (i == 3)
                invalid.block_flags[0] = 2;
            else
                invalid.block_sizes ^= 1;
            source.packet_modes = &invalid;
            stream = vv_fsb_stream_open(&source, setup, setup_bytes, execute, &jobs);
            if (stream || input.calls)
                goto finished;
        }
        source.packet_modes = &modes;
    }
    stage = "open";
    stream = vv_fsb_stream_open(&source, setup, setup_bytes, execute, &jobs);
    if (!stream || input.calls) /* Opening must not preload compressed audio. */
        goto finished;
    if (varied_window_limits) {
        stage = "window limit validation";
        const unsigned char *data;
        unsigned available, before = executed_jobs;
        unsigned invalid[] = {0, 1, VV_FSB_PCM_BYTES + pcm_stride};
        for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
            if (!vv_fsb_stream_window_limit(stream, 0, invalid[i], &data, &available) ||
                    executed_jobs != before || input.calls)
                goto finished;
        }
        /* Invalid limits must leave the stream usable. Exercise a single-frame
         * first fill before switching to larger batches and odd byte reads. */
        if (vv_fsb_stream_window_limit(stream, 0, pcm_stride, &data, &available) ||
                available != pcm_stride || memcmp(data, golden, available))
            goto finished;
    }
    stage = "sequential";
    for (unsigned offset = 0; offset < size;) {
        unsigned count = size - offset < 7919 ? size - offset : 7919;
        if (check(stream, golden, size, offset, count))
            goto finished;
        offset += count;
    }
    /* A sequential decode must not fetch the same compressed range again. */
    if (input.bytes > source.bytes)
        goto finished;
    stage = "recent PCM history";
    if (size > VV_FSB_PCM_BYTES * 3) {
        const unsigned char *data;
        unsigned first_bytes, second_bytes;
        if (vv_fsb_stream_window(stream, 0, &data, &first_bytes) || !first_bytes ||
            memcmp(data, golden, first_bytes) ||
            vv_fsb_stream_window(stream, first_bytes, &data, &second_bytes) || !second_bytes ||
            memcmp(data, golden + first_bytes, second_bytes))
            goto finished;
        unsigned before = executed_jobs;
        unsigned previous = first_bytes / 2 + 1;
        for (unsigned i = 0; i < 4; ++i) {
            if (check(stream, golden, size, previous, first_bytes - previous) ||
                check(stream, golden, size, first_bytes, second_bytes))
                goto finished;
        }
#if VV_FSB_PCM_WINDOWS == 2
        if (executed_jobs != before)
            goto finished;
#else
        if (executed_jobs == before)
            goto finished;
#endif
        // Move past the retained windows, then seek into evicted history.
        // Both paths must still agree with independent complete PCM.
        if (check(stream, golden, size, first_bytes + second_bytes, VV_FSB_PCM_BYTES) ||
            check(stream, golden, size, 0, first_bytes))
            goto finished;
    }
    stage = "seeks";
    unsigned positions[] = {size - 1, 1, size / 2 + 1, 0, size - 3, 3};
    for (unsigned i = 0; i < sizeof(positions) / sizeof(positions[0]); ++i) {
        unsigned offset = positions[i] % size;
        unsigned count = size - offset < VV_FSB_PCM_BYTES + 7 ? size - offset : VV_FSB_PCM_BYTES + 7;
        if (check(stream, golden, size, offset, count))
            goto finished;
    }
    stage = "indexed preroll boundaries";
    /* Full-bank validation can visit every anchor instead of a bounded sample. */
    unsigned seek_step = getenv("VV_ALL_SEEKPOINTS") ? 1 : source.seekpoint_count / 16 + 1;
    for (unsigned i = 0; i < source.seekpoint_count; i += seek_step) {
        unsigned start = points[i].frame * source.channels * 2;
        unsigned offsets[] = {start + 1, start - 1, start};
        for (unsigned p = 0; p < 3; ++p) {
            unsigned count = size - offsets[p] < 8193 ? size - offsets[p] : 8193;
            if (check(stream, golden, size, offsets[p], count))
                goto finished;
        }
        ++checked_seekpoints;
    }
    if (source.packet_modes) {
        stage = "refined seek positions";
        /* Odd byte positions cover channel/sample boundaries; short reads
         * ensure later seeks also leave pending output in the decoder. */
        uint32_t random = 0x47a981u;
        for (unsigned i = 0; i < 64; ++i) {
            random = random * 1664525u + 1013904223u;
            unsigned offset = random % size;
            unsigned count = size - offset < 2051 ? size - offset : 2051;
            if (check(stream, golden, size, offset, count))
                goto finished;
        }
    }
    const unsigned char *data;
    unsigned available;
    if (!vv_fsb_stream_window(stream, size, &data, &available))
        goto finished;
    if (vv_fsb_stream_close(stream)) {
        stream = NULL;
        goto finished;
    }
    stage = "distant forward seek without index";
    unsigned window_frames = VV_FSB_PCM_BYTES / (source.channels * 2);
    if (source.packet_modes && source.frames > window_frames * 6) {
        vv_fsb_source unindexed = source;
        unindexed.seekpoints = NULL;
        unindexed.seekpoint_count = 0;
        stream = vv_fsb_stream_open(&unindexed, setup, setup_bytes, execute, &jobs);
        if (!stream || check(stream, golden, size, 0, 64 * source.channels * 2))
            goto finished;
        uint64_t before = synthesized_frames;
        if (check(stream, golden, size, size - 1, 1) ||
            synthesized_frames - before > window_frames * 2) {
            fprintf(stderr, "Forward seek synthesized %llu frames (limit %u)\n",
                    (unsigned long long) (synthesized_frames - before), window_frames * 2);
            goto finished;
        }
        if (vv_fsb_stream_close(stream)) {
            stream = NULL;
            goto finished;
        }
    }
    /* A logical mapping above 4 GiB catches accidental offset narrowing. */
    stage = "high-offset";
    input.bias = UINT64_C(1) << 33;
    source.offset += input.bias;
    stream = vv_fsb_stream_open(&source, setup, setup_bytes, execute, &jobs);
    if (!stream || check(stream, golden, size, 0, size < 65537 ? size : 65537))
        goto finished;
    uint64_t before_tail = input.bytes;
    unsigned tail_bytes = size < 8193 ? size : 8193;
    if (check(stream, golden, size, size - tail_bytes, tail_bytes))
        goto finished;
    tail_seek_bytes = input.bytes - before_tail;
    if (vv_fsb_stream_close(stream)) {
        stream = NULL;
        goto finished;
    }
    stage = "I/O failure";
    stream = vv_fsb_stream_open(&source, setup, setup_bytes, execute, &jobs);
    input.fail = 1;
    if (!stream || !get_window(stream, 0, &data, &available))
        goto finished;
    unsigned calls = input.calls;
    if (!get_window(stream, 0, &data, &available) || input.calls != calls)
        goto finished;
    input.fail = 0;
    if (vv_fsb_stream_close(stream)) {
        stream = NULL;
        goto finished;
    }
    /* The first packet no longer fits inside the declared sample range. */
    stage = "truncated packet";
    source.bytes = 3;
    source.seekpoint_count = 0;
    stream = vv_fsb_stream_open(&source, setup, setup_bytes, execute, &jobs);
    if (!stream || !get_window(stream, 0, &data, &available))
        goto finished;
    result = 0;
finished:
    if (vv_fsb_stream_close(stream))
        result = 1;
    vv_jobs_clear(&jobs);
    if (input.file)
        fclose(input.file);
    free(table);
    free(setup);
    free(golden);
    free(points);
    if (!result)
        printf("PASS direct-bank/seek/high-offset/io-failure/truncated calls=%u max_read=%u "
               "bytes=%llu tail_seek_bytes=%llu window_limits=%s seekpoints=%u\n", input.calls, input.maximum,
               (unsigned long long) input.bytes, (unsigned long long) tail_seek_bytes,
               varied_window_limits ? "varied" : "default", checked_seekpoints);
    else
        fprintf(stderr, "FAIL %s sample=%u stage=%s\n", argv[1], index, stage);
    return result;
}
