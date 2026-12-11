/* Integration experiment: FMOD requests a virtual PCM bank while
 * the decoder consumes the original compressed packets. One sample is cached
 * per open file. This deliberately does not implement a production transport. */
#include "fmod.h"
#include "fmod_studio.h"
#include "vnz_vorbis.h"
#include "vnz_vorbis_fsb.h"
#include "vnz_vorbis_view.h"
#ifdef VV_PORTABLE_FILE
#include "vnz_vorbis_file.h"
#endif
#include "studio_virtual_probe.h"
#ifndef VV_NATIVE_FMOD
#include <dlfcn.h>
#else
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/threadmgr.h>
#endif
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

_Static_assert(sizeof(FMOD_STUDIO_ADVANCEDSETTINGS) == 24, "FMOD 1.10 settings size");
_Static_assert(offsetof(FMOD_STUDIO_ADVANCEDSETTINGS, streamingscheduledelay) == 20,
               "FMOD 1.10 streaming delay offset");

#ifndef VV_PROBE_SAMPLE_RATE
#define VV_PROBE_SAMPLE_RATE 48000
#endif
#if VV_PROBE_SAMPLE_RATE < 8000 || VV_PROBE_SAMPLE_RATE > 48000
#error "Unsupported probe mixer rate"
#endif
enum { PROBE_SAMPLE_RATE = VV_PROBE_SAMPLE_RATE };

typedef struct {
    uint32_t offset, size, frames, channels;
    vv_fsb_source source;
    uint32_t setup_crc;
    vv_packet_modes packet_modes;
} Sample;

typedef struct {
    FILE *file;
    uint32_t position;
    int cached_sample;
    unsigned char *pcm;
    vv_bounded_fixture *stream;
    unsigned char *fixture;
    vv_fsb_stream *bank_stream;
    FILE *source_file;
    uint64_t source_bytes;
    unsigned source_reads;
    unsigned trace_id;
    vv_fsb_view pcm_view;
#ifdef VV_PORTABLE_FILE
    vv_fsb_file *pcm_file;
    unsigned char *file_setup;
    unsigned file_pcm_bytes;
#endif
} Handle;

static struct {
    uint32_t size, prefix_size, tail_offset, tail_size, count;
    unsigned char *prefix, *tail;
    Sample *samples;
    vv_fsb_seekpoint *seekpoints;
} view;
static const char *fixtures;
static const char *sample_bank = "ui.bank";
static FILE *probe_log, *probe_errors;
static vv_probe_decode_fn fixture_decoder;
static vv_probe_job_fn job_decoder;
static vv_jobs local_jobs;
static atomic_flag local_job_lock = ATOMIC_FLAG_INIT;
static int bounded_decode;
static int bank_reads;
static vv_probe_setup_fn setup_lookup;
static const vv_fsb_index *bank_index;
static const vv_fsb_layout *bank_layout;
#ifdef VV_BANK_REGISTRY
static vv_probe_bank_files *bank_registry;
static const char *const *registry_bank_names;
static unsigned registry_bank_count;

void vv_studio_virtual_probe_registry(vv_probe_bank_files *files)
{
    bank_registry = files;
}

void vv_studio_virtual_probe_banks(const char *const *names, unsigned count)
{
    registry_bank_names = names;
    registry_bank_count = count;
}
#endif
static _Atomic unsigned opens, reads, seeks, decodes;
static _Atomic unsigned maximum_read;
static _Atomic size_t current_pcm, peak_pcm;
static struct {
    int16_t *pcm;
    unsigned frames, capacity;
    _Atomic unsigned completed_frames;
    unsigned calls;
    int failed, input_channels, output_channels;
#ifdef VV_NATIVE_FMOD
    SceUID main_thread, mixer_thread;
    unsigned threaded_calls;
#endif
} capture;

/* Record callback timing without file I/O on the streaming thread. Dump only
 * after FMOD release has joined its callbacks. Each slot has one writer. */
enum { IO_TRACE_CAPACITY = 4096 };
typedef struct {
    uint64_t begin_us, end_us;
    unsigned begin_frame, end_frame, handle, offset, requested, received;
    int sample, result;
    char operation;
} IoTrace;

static IoTrace io_trace[IO_TRACE_CAPACITY];
static _Atomic unsigned io_trace_count;
static int io_trace_enabled;

static uint64_t trace_time(void)
{
#ifdef VV_NATIVE_FMOD
    return sceKernelGetSystemTimeWide();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t) now.tv_sec * 1000000 + now.tv_nsec / 1000;
#endif
}

static IoTrace *trace_begin(Handle *handle, char operation, unsigned offset, unsigned requested)
{
    if (!io_trace_enabled)
        return NULL;
    unsigned index = atomic_fetch_add_explicit(&io_trace_count, 1, memory_order_relaxed);
    if (index >= IO_TRACE_CAPACITY)
        return NULL;
    IoTrace *trace = &io_trace[index];
    trace->begin_us = trace_time();
    trace->begin_frame = atomic_load_explicit(&capture.completed_frames, memory_order_acquire);
    trace->handle = handle->trace_id;
    trace->operation = operation;
    trace->offset = offset;
    trace->requested = requested;
    return trace;
}

static FMOD_RESULT trace_end(IoTrace *trace, Handle *handle, unsigned received, FMOD_RESULT result)
{
    if (trace) {
        trace->end_us = trace_time();
        trace->end_frame = atomic_load_explicit(&capture.completed_frames, memory_order_acquire);
        trace->received = received;
        trace->sample = handle->cached_sample;
        trace->result = result;
    }
    return result;
}

static int trace_dump(void)
{
    if (!io_trace_enabled)
        return 0;
    /* Native logs are unbuffered. Batch this post-playback dump so thousands
     * of small writes cannot delay worker shutdown or let the display sleep. */
    char output[4096];
    size_t used = 0;
    unsigned count = atomic_load(&io_trace_count);
    if (fprintf(probe_log, "io_trace count=%u capacity=%u\n", count, IO_TRACE_CAPACITY) < 0)
        return 1;
    for (unsigned i = 0; i < count && i < IO_TRACE_CAPACITY; ++i) {
#ifdef VV_NATIVE_FMOD
        if (i % 16 == 0 && sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT))
            return 1;
#endif
        const IoTrace *trace = &io_trace[i];
        char row[256];
        int length = snprintf(row, sizeof(row),
                "io %c handle=%u sample=%d offset=%u requested=%u received=%u "
                "frames=%u/%u time_us=%llu/%llu result=%d\n", trace->operation,
                trace->handle, trace->sample, trace->offset, trace->requested, trace->received,
                trace->begin_frame, trace->end_frame, (unsigned long long) trace->begin_us,
                (unsigned long long) trace->end_us, trace->result);
        if (length < 0 || (size_t) length >= sizeof(row))
            return 1;
        if (used + (size_t) length > sizeof(output)) {
            if (fwrite(output, 1, used, probe_log) != used)
                return 1;
            used = 0;
        }
        memcpy(output + used, row, (size_t) length);
        used += (size_t) length;
    }
    return used && fwrite(output, 1, used, probe_log) != used;
}

void vv_studio_virtual_probe_logs(FILE *log, FILE *errors)
{
    probe_log = log;
    probe_errors = errors;
}

void vv_studio_virtual_probe_decoder(vv_probe_decode_fn decode)
{
    fixture_decoder = decode;
}

void vv_studio_virtual_probe_jobs(vv_probe_job_fn execute)
{
    job_decoder = execute;
}

void vv_studio_virtual_probe_setups(vv_probe_setup_fn lookup)
{
    setup_lookup = lookup;
}

void vv_studio_virtual_probe_index(const vv_fsb_index *index)
{
    bank_index = index;
}

void vv_studio_virtual_probe_layout(const vv_fsb_layout *layout)
{
    bank_layout = layout;
}

static int read_index_file(void *context, uint64_t offset, void *data, size_t bytes)
{
    FILE *file = context;
    if (offset > INT64_MAX || (uint64_t) (off_t) offset != offset ||
        fseeko(file, (off_t) offset, SEEK_SET))
        return -1;
    return fread(data, 1, bytes, file) == bytes ? 0 : -1;
}

vv_fsb_index *vv_probe_index_open_file(const char *path, FILE **source)
{
    *source = NULL;
    FILE *file = fopen(path, "rb");
    struct stat info;
    uint64_t offset, bytes;
    if (!file)
        return NULL;
    if (fstat(fileno(file), &info) || info.st_size < 0 ||
        vv_fsb_locate(read_index_file, file, (uint64_t) info.st_size, &offset, &bytes)) {
        fclose(file);
        return NULL;
    }
    vv_fsb_index *index = vv_fsb_index_open(read_index_file, file, offset, bytes, 0xb8);
    if (!index) {
        fclose(file);
        return NULL;
    }
    *source = file;
    return index;
}

int vv_probe_layout_open_file(FILE *source, const vv_fsb_index *index,
                              const vv_fsb_layout_options *options, vv_fsb_layout *layout)
{
    struct stat info;
    if (!source || fstat(fileno(source), &info) || info.st_size < 0)
        return -1;
    return vv_fsb_layout_build(read_index_file, source, (uint64_t) info.st_size,
                               index, options, layout);
}

static int execute_local_job(const void *request, size_t bytes, int16_t *pcm,
                             size_t pcm_bytes, vv_job_reply *reply)
{
    while (atomic_flag_test_and_set(&local_job_lock))
        usleep(1000);
    int result = vv_jobs_execute(&local_jobs, request, bytes, pcm, pcm_bytes, reply);
    atomic_flag_clear(&local_job_lock);
    return result;
}

static int execute_bank_job(void *context, const void *request, size_t bytes,
                            int16_t *pcm, size_t pcm_bytes, vv_job_reply *reply)
{
    (void) context;
    return job_decoder(request, bytes, pcm, pcm_bytes, reply);
}

static int read_bank(void *context, uint64_t offset, void *data, size_t bytes)
{
    Handle *handle = context;
    if ((uint64_t) (off_t) offset != offset ||
        fseeko(handle->source_file, (off_t) offset, SEEK_SET))
        return -1;
    ++handle->source_reads;
    handle->source_bytes += bytes;
    return fread(data, 1, bytes, handle->source_file) == bytes ? 0 : -1;
}

static void record_pcm(size_t bytes)
{
    size_t live = atomic_fetch_add(&current_pcm, bytes) + bytes;
    size_t peak = atomic_load(&peak_pcm);
    while (live > peak && !atomic_compare_exchange_weak(&peak_pcm, &peak, live))
        ;
}

/* The native WAV writer uses Sony libc's unconfigured file heap. Capture the
 * mixer in a bounded buffer instead; no allocation or file I/O in its callback. */
static FMOD_RESULT capture_read(void *state, float *input, float *output,
                                unsigned frames, int channels, int *out_channels)
{
    (void) state;
    ++capture.calls;
#ifdef VV_NATIVE_FMOD
    SceUID thread = sceKernelGetThreadId();
    if (thread != capture.main_thread) {
        capture.mixer_thread = thread;
        ++capture.threaded_calls;
    }
#endif
    if (channels < 1 || channels > 2 || *out_channels != channels ||
        frames > capture.capacity - capture.frames) {
        capture.input_channels = channels;
        capture.output_channels = *out_channels;
        capture.failed = 1;
        return FMOD_ERR_DSP_FORMAT;
    }
    memcpy(output, input, (size_t) frames * channels * sizeof(float));
    for (unsigned i = 0; i < frames * 2; ++i) {
        /* FMOD starts an idle master bus as mono, then negotiates stereo. */
        float sample = input[channels == 1 ? i / 2 : i] * 32768.0f;
        if (sample > 32767.0f)
            sample = 32767.0f;
        if (sample < -32768.0f)
            sample = -32768.0f;
        capture.pcm[capture.frames * 2 + i] = (int16_t) sample;
    }
    capture.frames += frames;
    atomic_store_explicit(&capture.completed_frames, capture.frames, memory_order_release);
    return FMOD_OK;
}

static void write32(unsigned char *bytes, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        bytes[i] = value >> (i * 8);
}

static int save_capture(const char *path)
{
    if (capture.failed || !capture.frames)
        return -1;
    unsigned char header[44] = {
        'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 4, 0, 16, 0,
        'd', 'a', 't', 'a', 0, 0, 0, 0
    };
    uint32_t bytes = capture.frames * 4;
    write32(header + 4, bytes + 36);
    write32(header + 24, PROBE_SAMPLE_RATE);
    write32(header + 28, PROBE_SAMPLE_RATE * 4);
    write32(header + 40, bytes);
    FILE *file = fopen(path, "wb");
    if (!file)
        return -1;
    int failed = fwrite(header, 1, sizeof(header), file) != sizeof(header) ||
                 fwrite(capture.pcm, 1, bytes, file) != bytes;
    if (fclose(file))
        failed = 1;
    return failed ? -1 : 0;
}

static uint32_t read32(const unsigned char *data)
{
    return data[0] | (uint32_t) data[1] << 8 |
           (uint32_t) data[2] << 16 | (uint32_t) data[3] << 24;
}

static unsigned char *load_file(const char *directory, const char *name, size_t *size)
{
    char path[4096];
    if (snprintf(path, sizeof(path), "%s/%s", directory, name) >= (int) sizeof(path))
        return NULL;
    FILE *file = fopen(path, "rb");
    struct stat info;
    if (!file)
        return NULL;
    if (fstat(fileno(file), &info) || info.st_size < 0) {
        fclose(file);
        return NULL;
    }
    *size = (size_t) info.st_size;
    unsigned char *data = malloc(*size ? *size : 1);
    if (!data || fread(data, 1, *size, file) != *size) {
        free(data);
        data = NULL;
    }
    fclose(file);
    return data;
}

static int prepare_packet_modes(void)
{
    unsigned prepared = 0;
    for (unsigned i = 0; i < view.count; ++i) {
        Sample *sample = &view.samples[i];
        unsigned earlier = 0;
        for (; earlier < i; ++earlier) {
            const Sample *prior = &view.samples[earlier];
            if (prior->setup_crc == sample->setup_crc &&
                prior->source.channels == sample->source.channels &&
                prior->source.rate == sample->source.rate &&
                prior->source.block_sizes == sample->source.block_sizes)
                break;
        }
        if (earlier < i) {
            sample->packet_modes = view.samples[earlier].packet_modes;
        } else {
            size_t bytes = 0;
            const unsigned char *setup = NULL;
            unsigned char *owned_setup = NULL;
            if (setup_lookup) {
                if (setup_lookup(sample->setup_crc, &setup, &bytes))
                    return -1;
            } else {
                char name[32];
                snprintf(name, sizeof(name), "%08x.bin", sample->setup_crc);
                setup = owned_setup = load_file(fixtures, name, &bytes);
            }
            int result = vv_fsb_read_packet_modes(&sample->source, setup, bytes, &sample->packet_modes);
            free(owned_setup);
            if (result)
                return -1;
            ++prepared;
        }
        sample->source.packet_modes = &sample->packet_modes;
    }
    fprintf(probe_log, "packet modes prepared=%u samples=%u; header-only seek scans enabled\n",
            prepared, view.count);
    return 0;
}

static int load_seekpoints(const char *directory)
{
    size_t bytes = 0;
    unsigned char *table = load_file(directory, "seek.bin", &bytes);
    if (!table || bytes < 8 || memcmp(table, "VVI1", 4) || read32(table + 4) != view.count) {
        free(table);
        return -1;
    }
    view.seekpoints = calloc(bytes / 8, sizeof(*view.seekpoints));
    if (!view.seekpoints) {
        free(table);
        return -1;
    }
    size_t offset = 8, position = 0;
    int result = -1;
    for (unsigned i = 0; i < view.count; ++i) {
        if (bytes - offset < 4)
            goto finished;
        unsigned count = read32(table + offset);
        offset += 4;
        if (count > (bytes - offset) / 8)
            goto finished;
        view.samples[i].source.seekpoints = view.seekpoints + position;
        view.samples[i].source.seekpoint_count = count;
        for (unsigned p = 0; p < count; ++p) {
            view.seekpoints[position].frame = read32(table + offset);
            view.seekpoints[position].packet_offset = read32(table + offset + 4);
            ++position;
            offset += 8;
        }
    }
    result = offset == bytes ? 0 : -1;
finished:
    free(table);
    return result;
}

static int load_sources(const char *directory)
{
    if (bank_index) {
        if (vv_fsb_index_count(bank_index) != view.count)
            return -1;
        for (unsigned i = 0; i < view.count; ++i) {
            const vv_fsb_sample *input = vv_fsb_index_sample(bank_index, i);
            Sample *sample = &view.samples[i];
            if (input->source.frames != sample->frames || input->source.channels != sample->channels)
                return -1;
            sample->source = input->source;
            sample->setup_crc = input->setup_crc;
        }
        fprintf(probe_log, "bank index samples=%u; no sources/seek sidecar reads\n", view.count);
        return 0;
    }
    size_t size = 0;
    unsigned char *table = load_file(directory, "sources.bin", &size);
    if (!table || size != 8 + view.count * 32 || memcmp(table, "VVS1", 4) ||
        read32(table + 4) != view.count) {
        free(table);
        return -1;
    }
    int result = -1;
    for (unsigned i = 0; i < view.count; ++i) {
        Sample *sample = &view.samples[i];
        const unsigned char *record = table + 8 + i * 32;
        sample->source.offset = read32(record) | (uint64_t) read32(record + 4) << 32;
        sample->source.bytes = read32(record + 8);
        sample->source.frames = read32(record + 12);
        sample->source.channels = read32(record + 16);
        sample->source.rate = read32(record + 20);
        sample->setup_crc = read32(record + 24);
        unsigned block_sizes = read32(record + 28);
        if (sample->source.frames != sample->frames || sample->source.channels != sample->channels ||
            block_sizes > UINT8_MAX)
            goto finished;
        sample->source.block_sizes = (uint8_t) block_sizes;
    }
    result = 0;
finished:
    free(table);
    return result ? result : load_seekpoints(directory);
}

static int load_view(const char *directory)
{
    if (bank_layout) {
        if (!bank_reads || !bank_index || !bank_layout->prefix ||
            !bank_layout->count || bank_layout->count != vv_fsb_index_count(bank_index))
            return -1;
        view.size = bank_layout->file_bytes;
        view.prefix_size = bank_layout->prefix_bytes;
        view.tail_offset = bank_layout->tail_offset;
        view.tail_size = bank_layout->tail_bytes;
        view.count = bank_layout->count;
        view.prefix = bank_layout->prefix;
        view.tail = bank_layout->tail;
        view.samples = calloc(view.count, sizeof(*view.samples));
        if (!view.samples)
            return -1;
        for (unsigned i = 0; i < view.count; ++i) {
            const vv_pcm_sample *sample = &bank_layout->samples[i];
            view.samples[i].offset = sample->offset;
            view.samples[i].size = sample->bytes;
            view.samples[i].frames = sample->frames;
            view.samples[i].channels = sample->channels;
        }
        fprintf(probe_log, "runtime layout samples=%u bytes=%u metadata=%u; no layout sidecar reads\n",
                view.count, view.size, view.prefix_size + view.tail_size);
        return load_sources(directory);
    }
    size_t size;
    unsigned char *map = load_file(directory, "map.bin", &size);
    if (!map || size < 24 || memcmp(map, "VVB1", 4)) {
        free(map);
        return -1;
    }
    view.size = read32(map + 4);
    view.prefix_size = read32(map + 8);
    view.tail_offset = read32(map + 12);
    view.tail_size = read32(map + 16);
    view.count = read32(map + 20);
    if (view.count != 150 || size != 24 + view.count * 16 ||
        view.prefix_size > view.tail_offset || view.tail_offset > view.size ||
        view.tail_size != view.size - view.tail_offset) {
        free(map);
        return -1;
    }
    view.samples = calloc(view.count, sizeof(*view.samples));
    if (!view.samples) {
        free(map);
        return -1;
    }
    uint32_t previous_end = view.prefix_size;
    for (unsigned i = 0; i < view.count; ++i) {
        Sample *sample = &view.samples[i];
        const unsigned char *record = map + 24 + i * 16;
        sample->offset = read32(record);
        sample->size = read32(record + 4);
        sample->frames = read32(record + 8);
        sample->channels = read32(record + 12);
        if (sample->offset < previous_end || sample->offset > view.tail_offset ||
            sample->size > view.tail_offset - sample->offset ||
            sample->size > 8 * 1024 * 1024 || !sample->frames ||
            sample->channels < 1 || sample->channels > 2 ||
            (uint64_t) sample->frames * sample->channels * 2 != sample->size) {
            free(map);
            return -1;
        }
        previous_end = sample->offset + sample->size;
    }
    free(map);
    view.prefix = load_file(directory, "prefix.bin", &size);
    if (!view.prefix || size != view.prefix_size)
        return -1;
    view.tail = load_file(directory, "tail.bin", &size);
    if (!view.tail || size != view.tail_size)
        return -1;
    return bank_reads ? load_sources(directory) : 0;
}

static const unsigned char *take(const unsigned char **cursor,
                                 const unsigned char *end, uint32_t *size)
{
    if (end - *cursor < 4)
        return NULL;
    *size = read32(*cursor);
    *cursor += 4;
    if (!*size || *size > (size_t) (end - *cursor))
        return NULL;
    const unsigned char *data = *cursor;
    *cursor += *size;
    return data;
}

static int decode_fixture(const unsigned char *data, size_t bytes, int16_t *pcm,
                           unsigned frames, unsigned channels)
{
    const unsigned char *cursor = data + 8, *end = data + bytes;
    const unsigned char *headers[3];
    uint32_t lengths[3];
    vv_decoder *decoder = NULL;
    int result = -1;
    for (unsigned i = 0; i < 3; ++i) {
        headers[i] = take(&cursor, end, &lengths[i]);
        if (!headers[i])
            goto finished;
    }
    if (vv_decoder_create(headers, lengths, &decoder) != VV_OK ||
        vv_decoder_channels(decoder) != channels || end - cursor < 4)
        goto finished;
    uint32_t count = read32(cursor);
    cursor += 4;
    unsigned total = 0;
    for (unsigned i = 0; i < count; ++i) {
        uint32_t length;
        const unsigned char *packet = take(&cursor, end, &length);
        int last = i + 1 == count;
        if (!packet || vv_decoder_submit(decoder, packet, length,
                                         last ? (int64_t) frames : -1,
                                         last) != VV_OK)
            goto finished;
        int got = vv_decoder_read(decoder, pcm + total * channels, frames - total);
        if (got < 0)
            goto finished;
        total += (unsigned) got;
    }
    if (total != frames || cursor != end)
        goto finished;
    result = 0;
finished:
    vv_decoder_destroy(decoder);
    return result;
}

static int decode_sample(Handle *handle, unsigned index)
{
    Sample *sample = &view.samples[index];
    if (handle->cached_sample == (int) index)
        return 0;
    if (handle->pcm)
        current_pcm -= view.samples[handle->cached_sample].size;
    free(handle->pcm);
    handle->pcm = NULL;
    handle->cached_sample = -1;

    char name[32];
    snprintf(name, sizeof(name), "ui-%04u.vvp", index);
    size_t size;
    unsigned char *data = load_file(fixtures, name, &size);
    if (!data || size < 8 || memcmp(data, "VVP1", 4) ||
        read32(data + 4) != sample->frames) {
        free(data);
        return -1;
    }
    handle->pcm = malloc(sample->size);
    vv_probe_decode_fn decode = fixture_decoder ? fixture_decoder : decode_fixture;
    int result = handle->pcm ? decode(data, size, (int16_t *) handle->pcm,
                                      sample->frames, sample->channels) : -1;
    free(data);
    if (result) {
        free(handle->pcm);
        handle->pcm = NULL;
        return result;
    }
    handle->cached_sample = (int) index;
    record_pcm(sample->size);
    ++decodes;
    fprintf(probe_log, "decode sample=%u frames=%u bytes=%u\n", index, sample->frames, sample->size);
    return 0;
}

static int sample_window(Handle *handle, unsigned index, unsigned offset,
                          const unsigned char **data, unsigned *available)
{
    Sample *sample = &view.samples[index];
    if (handle->cached_sample != (int) index) {
        int close_result = vv_bounded_fixture_close(handle->stream);
        if (vv_fsb_stream_close(handle->bank_stream))
            close_result = -1;
        if (handle->stream)
            current_pcm -= VV_FIXTURE_WINDOW_BYTES;
        if (handle->bank_stream)
            current_pcm -= VV_FSB_PCM_CACHE_BYTES;
        handle->stream = NULL;
        handle->bank_stream = NULL;
        free(handle->fixture);
        handle->fixture = NULL;
        handle->cached_sample = -1;
        if (close_result)
            return -1;
        char name[32];
        size_t bytes = 0;
        if (bank_reads) {
            const unsigned char *setup = NULL;
            unsigned char *owned_setup = NULL;
            if (setup_lookup) {
                if (setup_lookup(sample->setup_crc, &setup, &bytes))
                    return -1;
            } else {
                snprintf(name, sizeof(name), "%08x.bin", sample->setup_crc);
                owned_setup = load_file(fixtures, name, &bytes);
                setup = owned_setup;
            }
            vv_fsb_source source = sample->source;
            source.read_at = read_bank;
            source.context = handle;
            handle->bank_stream = vv_fsb_stream_open(&source, setup, bytes, execute_bank_job, NULL);
            free(owned_setup);
            if (!handle->bank_stream)
                return -1;
        } else {
            snprintf(name, sizeof(name), "ui-%04u.vvp", index);
            handle->fixture = load_file(fixtures, name, &bytes);
            handle->stream = vv_bounded_fixture_open(handle->fixture, bytes, sample->frames,
                                                      sample->channels, job_decoder);
            if (!handle->stream)
                return -1;
        }
        handle->cached_sample = (int) index;
        unsigned cache_bytes = bank_reads ? VV_FSB_PCM_CACHE_BYTES : VV_FIXTURE_WINDOW_BYTES;
        record_pcm(cache_bytes);
        ++decodes;
        fprintf(probe_log, "bounded sample=%u frames=%u window_bytes=%u direct_bank=%d cache_bytes=%u\n",
                index, sample->frames, VV_FIXTURE_WINDOW_BYTES, bank_reads, cache_bytes);
    }
    if (bank_reads)
        return vv_fsb_stream_window(handle->bank_stream, offset, data, available);
    return vv_bounded_fixture_window(handle->stream, offset, data, available);
}

#ifndef VV_PORTABLE_FILE
static int portable_window(void *context, unsigned sample, unsigned offset,
                            const unsigned char **data, unsigned *available)
{
    return sample_window(context, sample, offset, data, available);
}
#endif

#ifdef VV_PORTABLE_FILE
static int resolve_file_sample(void *context, unsigned index, vv_fsb_source *source,
                                 const unsigned char **setup, size_t *bytes)
{
    Handle *handle = context;
    if (index >= view.count)
        return VV_INVALID;
    const Sample *sample = &view.samples[index];
    free(handle->file_setup);
    handle->file_setup = NULL;
    if (setup_lookup) {
        if (setup_lookup(sample->setup_crc, setup, bytes))
            return VV_BAD_PACKET;
    } else {
        char name[32];
        snprintf(name, sizeof(name), "%08x.bin", sample->setup_crc);
        handle->file_setup = load_file(fixtures, name, bytes);
        *setup = handle->file_setup;
        if (!*setup)
            return VV_BAD_PACKET;
    }
    *source = sample->source;
    source->read_at = read_bank;
    source->context = handle;
    handle->cached_sample = (int) index;
    ++decodes;
    return VV_OK;
}
#endif

static FMOD_RESULT file_open(const char *name, unsigned *size, void **output, void *user)
{
    (void) user;
#ifdef VV_BANK_REGISTRY
    if (bank_registry)
        return vv_probe_bank_open(bank_registry, name, size, output);
#endif
    Handle *handle = calloc(1, sizeof(*handle));
    if (!handle)
        return FMOD_ERR_MEMORY;
    handle->cached_sample = -1;
    const char *base = strrchr(name, '/');
    base = base ? base + 1 : name;
    if (view.prefix && !strcmp(base, sample_bank)) {
        if (bank_reads) {
            handle->source_file = fopen(name, "rb");
            if (!handle->source_file) {
                free(handle);
                return FMOD_ERR_FILE_NOTFOUND;
            }
        }
        if (getenv("VV_PORTABLE_VIEW")) {
#ifdef VV_PORTABLE_FILE
            if (bounded_decode && bank_reads && bank_layout)
                handle->pcm_file = vv_fsb_file_open(bank_layout, resolve_file_sample, handle,
                                                    execute_bank_job, NULL);
            if (!handle->pcm_file) {
                if (handle->source_file)
                    fclose(handle->source_file);
                free(handle);
                return FMOD_ERR_FILE_BAD;
            }
            fprintf(probe_log, "portable file reader=1\n");
#else
            if (!bounded_decode || !bank_layout ||
                vv_fsb_view_init(&handle->pcm_view, bank_layout, portable_window, handle)) {
                if (handle->source_file)
                    fclose(handle->source_file);
                free(handle);
                return FMOD_ERR_FILE_BAD;
            }
#endif
            fprintf(probe_log, "portable virtual cursor=1\n");
        }
        *size = view.size;
        handle->trace_id = ++opens;
        fprintf(probe_log, "virtual open bytes=%u\n", *size);
    } else {
        struct stat info;
        handle->file = fopen(name, "rb");
        if (!handle->file) {
            free(handle);
            return FMOD_ERR_FILE_NOTFOUND;
        }
        if (fstat(fileno(handle->file), &info) || info.st_size < 0 ||
            (uint64_t) info.st_size > UINT_MAX) {
            fclose(handle->file);
            free(handle);
            return FMOD_ERR_FILE_BAD;
        }
        *size = (unsigned) info.st_size;
    }
    *output = handle;
    return FMOD_OK;
}

static FMOD_RESULT file_close(void *opaque, void *user)
{
    (void) user;
#ifdef VV_BANK_REGISTRY
    if (bank_registry)
        return vv_probe_bank_close(opaque);
#endif
    Handle *handle = opaque;
    if (handle->file)
        fclose(handle->file);
    if (handle->pcm)
        current_pcm -= view.samples[handle->cached_sample].size;
    int close_result = vv_bounded_fixture_close(handle->stream);
    if (vv_fsb_stream_close(handle->bank_stream))
        close_result = -1;
    if (handle->stream)
        current_pcm -= VV_FIXTURE_WINDOW_BYTES;
    if (handle->bank_stream)
        current_pcm -= VV_FSB_PCM_CACHE_BYTES;
#ifdef VV_PORTABLE_FILE
    if (vv_fsb_file_close(handle->pcm_file))
        close_result = -1;
    current_pcm -= handle->file_pcm_bytes;
    free(handle->file_setup);
#endif
    if (handle->source_file) {
        fprintf(probe_log, "bank source reads=%u bytes=%llu read_cache=%u\n",
                handle->source_reads, (unsigned long long) handle->source_bytes, VV_FSB_READ_BYTES);
        fclose(handle->source_file);
    }
    free(handle->fixture);
    free(handle->pcm);
    free(handle);
    return close_result ? FMOD_ERR_FILE_BAD : FMOD_OK;
}

static FMOD_RESULT file_seek(void *opaque, unsigned position, void *user)
{
    (void) user;
#ifdef VV_BANK_REGISTRY
    if (bank_registry)
        return vv_probe_bank_seek(opaque, position);
#endif
    Handle *handle = opaque;
    if (handle->file)
        return fseeko(handle->file, position, SEEK_SET) ? FMOD_ERR_FILE_COULDNOTSEEK : FMOD_OK;
    if (position > view.size)
        return FMOD_ERR_FILE_COULDNOTSEEK;
#ifdef VV_PORTABLE_FILE
    if (handle->pcm_file && vv_fsb_file_seek(handle->pcm_file, position))
        return FMOD_ERR_FILE_COULDNOTSEEK;
#endif
    if (handle->pcm_view.layout && vv_fsb_view_seek(&handle->pcm_view, position))
        return FMOD_ERR_FILE_COULDNOTSEEK;
    IoTrace *trace = trace_begin(handle, 'S', position, 0);
    handle->position = position;
    ++seeks;
    return trace_end(trace, handle, 0, FMOD_OK);
}

static FMOD_RESULT file_read(void *opaque, void *buffer, unsigned requested,
                             unsigned *received, void *user)
{
    (void) user;
#ifdef VV_BANK_REGISTRY
    if (bank_registry)
        return vv_probe_bank_read(opaque, buffer, requested, received);
#endif
    Handle *handle = opaque;
    *received = 0;
    if (handle->file) {
        *received = (unsigned) fread(buffer, 1, requested, handle->file);
        return *received == requested ? FMOD_OK : FMOD_ERR_FILE_EOF;
    }
    ++reads;
    IoTrace *trace = trace_begin(handle, 'R', handle->position, requested);
    unsigned previous_maximum = atomic_load(&maximum_read);
    while (requested > previous_maximum &&
           !atomic_compare_exchange_weak(&maximum_read, &previous_maximum, requested))
        ;
    if (getenv("VV_LOG_READS"))
        fprintf(probe_log, "read offset=%u bytes=%u\n", handle->position, requested);
#ifdef VV_PORTABLE_FILE
    if (handle->pcm_file) {
        int result = vv_fsb_file_read(handle->pcm_file, buffer, requested, received);
        unsigned cache_bytes = vv_fsb_file_pcm_bytes(handle->pcm_file);
        if (cache_bytes > handle->file_pcm_bytes) {
            record_pcm(cache_bytes - handle->file_pcm_bytes);
            fprintf(probe_log, "portable file cache_bytes=%u\n", cache_bytes);
        } else {
            current_pcm -= handle->file_pcm_bytes - cache_bytes;
        }
        handle->file_pcm_bytes = cache_bytes;
        handle->position = vv_fsb_file_position(handle->pcm_file);
        return trace_end(trace, handle, *received,
            result ? FMOD_ERR_FILE_BAD : (*received == requested ? FMOD_OK : FMOD_ERR_FILE_EOF));
    }
#endif
    if (handle->pcm_view.layout) {
        int result = vv_fsb_view_read(&handle->pcm_view, buffer, requested, received);
        handle->position = handle->pcm_view.position;
        return trace_end(trace, handle, *received,
            result ? FMOD_ERR_FILE_BAD : (*received == requested ? FMOD_OK : FMOD_ERR_FILE_EOF));
    }
    unsigned remaining = view.size - handle->position;
    if (remaining > requested)
        remaining = requested;
    while (remaining) {
        const unsigned char *source = NULL;
        uint32_t position = handle->position, available;
        if (position < view.prefix_size) {
            source = view.prefix + position;
            available = view.prefix_size - position;
        } else if (position >= view.tail_offset) {
            source = view.tail + position - view.tail_offset;
            available = view.size - position;
        } else {
            unsigned index = 0;
            while (index < view.count && position >= view.samples[index].offset +
                                                       view.samples[index].size)
                ++index;
            if (index == view.count) {
                available = view.tail_offset - position;
            } else if (position < view.samples[index].offset) {
                available = view.samples[index].offset - position;
            } else {
                unsigned within = position - view.samples[index].offset;
                if (bounded_decode) {
                    if (sample_window(handle, index, within, &source, &available))
                        return trace_end(trace, handle, *received, FMOD_ERR_FILE_BAD);
                } else {
                    if (decode_sample(handle, index))
                        return trace_end(trace, handle, *received, FMOD_ERR_FILE_BAD);
                    source = handle->pcm + within;
                    available = view.samples[index].size - within;
                }
            }
        }
        if (available > remaining)
            available = remaining;
        if (source)
            memcpy((unsigned char *) buffer + *received, source, available);
        else
            memset((unsigned char *) buffer + *received, 0, available);
        handle->position += available;
        *received += available;
        remaining -= available;
    }
    return trace_end(trace, handle, *received,
                     *received == requested ? FMOD_OK : FMOD_ERR_FILE_EOF);
}

#ifdef VV_NATIVE_FMOD
#define API(name, local) __typeof__(&name) local = &name
#else
#define API(name, local) \
    __typeof__(&name) local = dlsym(library, #name); \
    if (!local) { fprintf(probe_errors, "Missing %s\n", #name); return 2; }
#endif
#define CHECK(call) do { \
    int code = (call); \
    if (code) { fprintf(probe_errors, "%s: %d\n", #call, code); goto finished; } \
} while (0)

static int probe_option(const char *name, unsigned fallback, unsigned maximum,
                        unsigned *value)
{
    const char *text = getenv(name);
    *value = fallback;
    if (!text)
        return 0;
    if (!*text || strspn(text, "0123456789") != strlen(text))
        return -1;
    char *end;
    unsigned long parsed = strtoul(text, &end, 10);
    if (*end || parsed > maximum)
        return -1;
    *value = (unsigned) parsed;
    return 0;
}

static const char *selected_bank(void)
{
    const char *name = getenv("VV_BANK_NAME");
    if (!name)
        return "ui.bank";
    /* Select one bank in the supplied directory; never interpret a path. */
    size_t length = strlen(name);
    if (length < 6 || length > 64 || strpbrk(name, "/\\") ||
        strcmp(name + length - 5, ".bank") || strstr(name, ".."))
        return NULL;
    return name;
}

int vv_studio_virtual_probe(int argc, char **argv)
{
    if (!probe_log)
        probe_log = stdout;
    if (!probe_errors)
        probe_errors = stderr;
    if (argc != 7) {
        fprintf(probe_errors, "usage: %s studio.dylib banks plan-or-dash fixtures output.wav event\n", argv[0]);
        return 2;
    }
    unsigned updates, start_ms, prime_updates, stream_delay, stream_buffer, decode_buffer;
    sample_bank = selected_bank();
    io_trace_enabled = getenv("VV_TRACE_IO") != NULL;
    if (!sample_bank ||
        probe_option("VV_UPDATES", 300, 18000, &updates) || !updates ||
        probe_option("VV_START_MS", 0, INT_MAX, &start_ms) ||
        probe_option("VV_PRIME_UPDATES", 0, 1000, &prime_updates) ||
        probe_option("VV_STREAM_DELAY_MS", 0, 2000, &stream_delay) ||
        probe_option("VV_STREAM_BUFFER_BYTES", 0, 1048576, &stream_buffer) ||
        (stream_buffer && (stream_buffer < 4096 || stream_buffer % 2048)) ||
        probe_option("VV_DECODE_BUFFER_MS", 0, 2000, &decode_buffer) ||
        (decode_buffer && decode_buffer < 50))
        return 2;
    fixtures = argv[4];
    bank_reads = getenv("VV_BANK_READS") != NULL;
    bounded_decode = bank_reads || getenv("VV_BOUNDED") != NULL;
    /* Other banks need runtime ranges and bounded reads, not UI fixtures. */
    if (strcmp(argv[3], "-") && strcmp(sample_bank, "ui.bank") &&
        (!bank_reads || !bank_index || !bank_layout))
        return 2;
    if (bounded_decode && fixture_decoder)
        return 2;
    vv_jobs_init(&local_jobs);
    if (!job_decoder)
        job_decoder = execute_local_job;
    if (strcmp(argv[3], "-") && load_view(argv[3]))
        return 2;
    if (bank_reads && getenv("VV_FAST_SEEK") && prepare_packet_modes())
        return 2;
#ifndef VV_NATIVE_FMOD
    void *library = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        fprintf(probe_errors, "%s\n", dlerror());
        return 2;
    }
#endif
    API(FMOD_Studio_System_Create, create);
    API(FMOD_Studio_System_GetLowLevelSystem, get_core);
    API(FMOD_System_GetVersion, version);
    API(FMOD_System_SetFileSystem, filesystem);
    API(FMOD_System_SetOutput, output);
    API(FMOD_System_GetOutput, get_output);
    API(FMOD_System_SetDSPBufferSize, buffer_size);
    API(FMOD_System_SetStreamBufferSize, set_stream_buffer);
    API(FMOD_System_GetStreamBufferSize, get_stream_buffer);
    API(FMOD_System_SetAdvancedSettings, set_core_advanced);
    API(FMOD_System_GetAdvancedSettings, get_core_advanced);
    API(FMOD_System_SetSoftwareFormat, software_format);
    API(FMOD_System_CreateDSP, create_dsp);
    API(FMOD_System_GetMasterChannelGroup, master_group);
    API(FMOD_ChannelGroup_AddDSP, add_dsp);
    API(FMOD_ChannelGroup_RemoveDSP, remove_dsp);
    API(FMOD_DSP_Release, release_dsp);
    API(FMOD_Studio_System_Initialize, init);
    API(FMOD_Studio_System_GetAdvancedSettings, get_advanced);
    API(FMOD_Studio_System_SetAdvancedSettings, set_advanced);
    API(FMOD_Studio_System_LoadBankFile, load);
    API(FMOD_Studio_System_GetEvent, event);
    API(FMOD_Studio_EventDescription_LoadSampleData, load_samples);
    API(FMOD_Studio_EventDescription_IsStream, is_stream);
    API(FMOD_Studio_EventDescription_GetLength, event_length);
    API(FMOD_Studio_System_FlushSampleLoading, flush_samples);
    API(FMOD_Studio_EventDescription_CreateInstance, instance);
    API(FMOD_Studio_EventInstance_Start, start);
    API(FMOD_Studio_EventInstance_SetPaused, set_paused);
    API(FMOD_Studio_EventInstance_GetPlaybackState, state);
    API(FMOD_Studio_EventInstance_SetTimelinePosition, set_timeline);
    API(FMOD_Studio_EventInstance_GetTimelinePosition, get_timeline);
#if defined(VV_BANK_REGISTRY) && !defined(VV_NATIVE_FMOD)
    API(FMOD_Studio_EventInstance_SetParameterValue, set_parameter);
#endif
    API(FMOD_Studio_System_Update, update);
    API(FMOD_Studio_System_Release, release);

    int exit_status = 1;
    void *studio = NULL, *system = NULL;
    void *master = NULL, *dsp = NULL;
    int dsp_added = 0;
    int use_capture = getenv("VV_CAPTURE_DSP") != NULL;
    int realtime = getenv("VV_REALTIME") != NULL;
    CHECK(create(&studio, 0x11000));
    CHECK(get_core(studio, &system));
    FMOD_ADVANCEDSETTINGS core_advanced = {.cbSize = sizeof(core_advanced)};
    CHECK(get_core_advanced(system, &core_advanced));
#if defined(VV_BANK_REGISTRY) && !defined(VV_NATIVE_FMOD)
    if (getenv("VV_ASYNC_STREAMS")) {
        /* ASan's thread interceptors exceed desktop FMOD's small default
         * stacks. The Vita retains its independently tested stack sizes. */
        core_advanced.stackSizeStream = 1024 * 1024;
        core_advanced.stackSizeNonBlocking = 1024 * 1024;
        core_advanced.stackSizeMixer = 1024 * 1024;
        CHECK(set_core_advanced(system, &core_advanced));
    }
#endif
    fprintf(probe_log, "decode_buffer_ms=%u override_ms=%u\n",
            core_advanced.defaultDecodeBufferSize, decode_buffer);
    if (decode_buffer) {
        core_advanced.defaultDecodeBufferSize = decode_buffer;
        CHECK(set_core_advanced(system, &core_advanced));
        CHECK(get_core_advanced(system, &core_advanced));
        fprintf(probe_log, "decode_buffer_applied_ms=%u\n", core_advanced.defaultDecodeBufferSize);
        if (core_advanced.defaultDecodeBufferSize != decode_buffer)
            goto finished;
    }
    FMOD_STUDIO_ADVANCEDSETTINGS advanced = {.cbsize = sizeof(advanced)};
    CHECK(get_advanced(studio, &advanced));
    fprintf(probe_log, "stream_schedule_frames=%d override_ms=%u\n",
            advanced.streamingscheduledelay, stream_delay);
    if (stream_delay) {
        /* FMOD 1.10 measures this lead time in output frames, not milliseconds. */
        int frames = (int) (stream_delay * (PROBE_SAMPLE_RATE / 1000));
        advanced.streamingscheduledelay = frames;
        CHECK(set_advanced(studio, &advanced));
        CHECK(get_advanced(studio, &advanced));
        fprintf(probe_log, "stream_schedule_applied_frames=%d\n", advanced.streamingscheduledelay);
        if (advanced.streamingscheduledelay != frames)
            goto finished;
    }
    unsigned library_version = 0;
    CHECK(version(system, &library_version));
    fprintf(probe_log, "FMOD version=%08x\n", library_version);
    CHECK(filesystem(system, file_open, file_close, file_read, file_seek, NULL, NULL, 2048));
    CHECK(output(system, realtime ? FMOD_OUTPUTTYPE_AUTODETECT :
                         (use_capture ? FMOD_OUTPUTTYPE_NOSOUND_NRT : FMOD_OUTPUTTYPE_WAVWRITER_NRT)));
    CHECK(software_format(system, PROBE_SAMPLE_RATE, FMOD_SPEAKERMODE_STEREO, 0));
    CHECK(buffer_size(system, 512, 4));
    // Bound FMOD's read-ahead separately from the decoder's PCM window.
    if (stream_buffer)
        CHECK(set_stream_buffer(system, stream_buffer, FMOD_TIMEUNIT_RAWBYTES));
    unsigned actual_buffer = 0;
    FMOD_TIMEUNIT buffer_unit = 0;
    CHECK(get_stream_buffer(system, &actual_buffer, &buffer_unit));
    fprintf(probe_log, "stream_buffer=%u unit=%u override_bytes=%u\n",
            actual_buffer, buffer_unit, stream_buffer);
    if (stream_buffer && (actual_buffer != stream_buffer || buffer_unit != FMOD_TIMEUNIT_RAWBYTES))
        goto finished;
#ifdef VV_BANK_REGISTRY
    FMOD_INITFLAGS core_flags = realtime ? 0 :
        FMOD_INITFLAGS_STREAM_FROM_UPDATE | FMOD_INITFLAGS_MIX_FROM_UPDATE;
    if (!realtime && getenv("VV_ASYNC_STREAMS"))
        core_flags &= ~FMOD_INITFLAGS_STREAM_FROM_UPDATE;
#ifndef VV_NATIVE_FMOD
    // Host-only capacity experiment: let FMOD stop decoding silent voices.
    if (getenv("VV_VIRTUAL_SILENT"))
        core_flags |= FMOD_INITFLAGS_VOL0_BECOMES_VIRTUAL;
#endif
    fprintf(probe_log, "core_flags=%08x asynchronous_streams=%d\n",
            (unsigned) core_flags, !(core_flags & FMOD_INITFLAGS_STREAM_FROM_UPDATE));
    CHECK(init(studio, 64, FMOD_STUDIO_INITFLAGS_SYNCHRONOUS_UPDATE |
                          FMOD_STUDIO_INITFLAGS_LOAD_FROM_UPDATE,
               core_flags, argv[5]));
#else
    CHECK(init(studio, 64, FMOD_STUDIO_INITFLAGS_SYNCHRONOUS_UPDATE |
                          FMOD_STUDIO_INITFLAGS_LOAD_FROM_UPDATE,
               realtime ? 0 : FMOD_INITFLAGS_STREAM_FROM_UPDATE | FMOD_INITFLAGS_MIX_FROM_UPDATE,
               argv[5]));
#endif
    fprintf(probe_log, "realtime_output=%d\n", realtime);
    FMOD_OUTPUTTYPE selected_output = FMOD_OUTPUTTYPE_AUTODETECT;
    CHECK(get_output(system, &selected_output));
    fprintf(probe_log, "selected_output=%d\n", selected_output);
    if (realtime && (selected_output == FMOD_OUTPUTTYPE_NOSOUND_NRT ||
                     selected_output == FMOD_OUTPUTTYPE_WAVWRITER_NRT))
        goto finished;
    if (use_capture) {
#ifdef VV_NATIVE_FMOD
        capture.main_thread = sceKernelGetThreadId();
#endif
        /* Allow warm-up and scheduling slack while keeping capture memory
         * bounded. Defaults retain the existing eight-second allocation. */
        unsigned capture_updates = updates + prime_updates;
        capture.capacity = capture_updates <= 300 ? PROBE_SAMPLE_RATE * 8 :
            capture_updates * 1024 + PROBE_SAMPLE_RATE * 2;
        capture.pcm = malloc((size_t) capture.capacity * 4);
        if (!capture.pcm) {
            fprintf(probe_errors, "capture allocation failed bytes=%lu\n",
                    (unsigned long) capture.capacity * 4);
            goto finished;
        }
        FMOD_DSP_DESCRIPTION description = {0};
        description.pluginsdkversion = 110;
        memcpy(description.name, "Probe capture", sizeof("Probe capture"));
        description.version = 1;
        description.numinputbuffers = description.numoutputbuffers = 1;
        description.read = capture_read;
        CHECK(create_dsp(system, &description, &dsp));
        CHECK(master_group(system, &master));
        CHECK(add_dsp(master, FMOD_CHANNELCONTROL_DSP_HEAD, dsp));
        dsp_added = 1;
    }

    const char *default_names[] = {"Master Bank.bank", "Master Bank.strings.bank", sample_bank};
    const char *const *names = default_names;
    unsigned name_count = sizeof(default_names) / sizeof(default_names[0]);
#ifdef VV_BANK_REGISTRY
    if (registry_bank_names) {
        names = registry_bank_names;
        name_count = registry_bank_count;
    }
#endif
    for (unsigned i = 0; i < name_count; ++i) {
        char path[4096];
#ifdef VV_BANK_REGISTRY
        if (names[i][0] == '/' || strchr(names[i], ':'))
            snprintf(path, sizeof(path), "%s", names[i]);
        else
#endif
        snprintf(path, sizeof(path), "%s/%s", argv[2], names[i]);
        void *bank = NULL;
        CHECK(load(studio, path, 0, &bank));
        fprintf(probe_log, "loaded %s\n", names[i]);
    }
    void *description = NULL, *sound = NULL;
    CHECK(event(studio, argv[6], &description));
    FMOD_BOOL streaming;
    CHECK(is_stream(description, &streaming));
    fprintf(probe_log, "streaming=%d\n", streaming);
    int length_ms = 0;
    CHECK(event_length(description, &length_ms));
    fprintf(probe_log, "event_length_ms=%d start_ms=%u updates=%u\n", length_ms, start_ms, updates);
    CHECK(load_samples(description));
    CHECK(flush_samples(studio));
    CHECK(instance(description, &sound));
#if defined(VV_BANK_REGISTRY) && !defined(VV_NATIVE_FMOD)
    if (getenv("VV_EVENT_PROGRESS")) {
        /* Farewell selects its music layers through the checkpoint's progress. */
        unsigned progress;
        if (probe_option("VV_EVENT_PROGRESS", 0, 100, &progress))
            goto finished;
        CHECK(set_parameter(sound, "progress", (float) progress));
        fprintf(probe_log, "event_progress=%u\n", progress);
    }
#endif
#ifdef VV_BANK_REGISTRY
    void *second_sound = NULL;
    void *second_description = NULL;
    const char *second_event = getenv("VV_SECOND_EVENT");
    if (second_event) {
        CHECK(event(studio, second_event, &second_description));
        fprintf(probe_log, "second_event=%s\n", second_event);
    }
#endif
    if (start_ms)
        CHECK(set_timeline(sound, (int) start_ms));
    if (prime_updates)
        CHECK(set_paused(sound, 1));
    unsigned before_start = atomic_load_explicit(&capture.completed_frames, memory_order_acquire);
    CHECK(start(sound));
    if (use_capture)
        fprintf(probe_log, "capture event_start before=%u after=%u paused=%d\n",
                before_start, atomic_load_explicit(&capture.completed_frames, memory_order_acquire),
                prime_updates != 0);
    if (prime_updates) {
        /* Observe whether paused events open/fill their streams before the
         * first audible update. This is an optional scheduling control. */
        for (unsigned i = 0; i < prime_updates; ++i) {
#ifdef VV_NATIVE_FMOD
            if (i % 50 == 0)
                sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
#endif
            usleep(10000);
            CHECK(update(studio));
        }
        int position = 0;
        FMOD_STUDIO_PLAYBACK_STATE primed_state;
        CHECK(get_timeline(sound, &position));
        CHECK(state(sound, &primed_state));
        fprintf(probe_log, "primed updates=%u position_ms=%d state=%d decodes=%u\n",
                prime_updates, position, primed_state, (unsigned) decodes);
        unsigned before_unpause = atomic_load_explicit(&capture.completed_frames, memory_order_acquire);
        CHECK(set_paused(sound, 0));
        if (use_capture)
            fprintf(probe_log, "capture event_unpause before=%u after=%u\n", before_unpause,
                    atomic_load_explicit(&capture.completed_frames, memory_order_acquire));
    }
#ifdef VV_BANK_REGISTRY
    if (getenv("VV_AUDIBLE_PRIME")) {
        if (realtime || !use_capture)
            goto finished;
        unsigned scanned = atomic_load_explicit(&capture.completed_frames, memory_order_acquire);
        int audible = 0;
        for (unsigned i = 0; i < 500 && !audible; ++i) {
            usleep(10000);
            CHECK(update(studio));
            unsigned completed = atomic_load_explicit(&capture.completed_frames, memory_order_acquire);
            for (unsigned frame = scanned; frame < completed; ++frame) {
                if (capture.pcm[frame * 2] || capture.pcm[frame * 2 + 1]) {
                    fprintf(probe_log, "audible_prime updates=%u frame=%u block_end=%u\n",
                            i + 1, frame, completed);
                    audible = 1;
                    break;
                }
            }
            scanned = completed;
        }
        if (!audible) {
            fprintf(probe_errors, "audible priming timed out\n");
            goto finished;
        }
    }
#endif
    int previous_position = -1;
    unsigned timeline_wraps = 0;
    for (unsigned i = 0; i < updates; ++i) {
#ifdef VV_BANK_REGISTRY
        if (second_description && i == 50) {
            /* Exercise another bank's decode while music is already streaming. */
            CHECK(load_samples(second_description));
            CHECK(flush_samples(studio));
            CHECK(instance(second_description, &second_sound));
        }
        if (second_sound && i % 50 == 0)
            CHECK(start(second_sound));
#endif
#ifdef VV_NATIVE_FMOD
        /* Idle suspension is tested separately; keep playback captures awake. */
        if (i % 50 == 0)
            sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
#endif
        /* FMOD still uses an asynchronous open worker for streaming sounds.
         * Give it wall time even though the mixer runs in non-real-time mode. */
        if (realtime || getenv("VV_PACED"))
            usleep(10000);
        CHECK(update(studio));
        int position = 0;
        CHECK(get_timeline(sound, &position));
        if (previous_position >= 0 && position < previous_position) {
            ++timeline_wraps;
            fprintf(probe_log, "timeline wrap update=%u from_ms=%d to_ms=%d\n",
                    i, previous_position, position);
        }
        previous_position = position;
    }
    fprintf(probe_log, "timeline_end_ms=%d wraps=%u\n", previous_position, timeline_wraps);
    FMOD_STUDIO_PLAYBACK_STATE playback;
    CHECK(state(sound, &playback));
    fprintf(probe_log, "playback_state=%d\n", playback);
    exit_status = 0;
finished:
    if (dsp_added && remove_dsp(master, dsp))
        exit_status = 1;
    if (dsp && release_dsp(dsp))
        exit_status = 1;
    if (studio) {
        int result = release(studio);
        fprintf(probe_log, "release=%d\n", result);
        if (result)
            exit_status = 1;
    }
    vv_jobs_clear(&local_jobs);
#ifdef VV_NATIVE_FMOD
    if (use_capture) {
        fprintf(probe_log, "capture main_thread=%08x mixer_thread=%08x threaded_calls=%u\n",
                capture.main_thread, capture.mixer_thread, capture.threaded_calls);
        if (realtime && !capture.threaded_calls)
            exit_status = 1;
    }
#endif
    if (use_capture && !exit_status && save_capture(argv[5]))
        exit_status = 1;
    if (use_capture)
        fprintf(probe_log, "capture calls=%u frames=%u failed=%d channels=%d/%d\n",
                capture.calls, capture.frames, capture.failed,
                capture.input_channels, capture.output_channels);
    free(capture.pcm);
    fprintf(probe_log, "opens=%u reads=%u seeks=%u decodes=%u peak_pcm=%lu remaining_pcm=%lu\n",
           opens, reads, seeks, decodes, (unsigned long) peak_pcm, (unsigned long) current_pcm);
    fprintf(probe_log, "maximum_virtual_read=%u\n", maximum_read);
    if (trace_dump())
        exit_status = 1;
    if (!bank_layout) {
        free(view.prefix);
        free(view.tail);
    }
    free(view.samples);
    free(view.seekpoints);
    return exit_status;
}

#if !defined(VV_NATIVE_FMOD) && !defined(VV_NO_HOST_MAIN)
int main(int argc, char **argv)
{
    FILE *source = NULL;
    vv_fsb_index *index = NULL;
    vv_fsb_layout layout = {0};
    if (getenv("VV_BANK_INDEX")) {
        if (argc != 7 || !getenv("VV_BANK_READS"))
            return 2;
        char path[4096];
        const char *name = selected_bank();
        if (!name || snprintf(path, sizeof(path), "%s/%s", argv[2], name) >= (int) sizeof(path))
            return 2;
        index = vv_probe_index_open_file(path, &source);
        if (!index)
            return 2;
        vv_studio_virtual_probe_index(index);
    }
    if (getenv("VV_BANK_LAYOUT")) {
        /* Preserve authored streaming flags outside the forced-stream UI test. */
        const char *name = selected_bank();
        unsigned streaming;
        if (probe_option("VV_FORCE_STREAM", name && !strcmp(name, "ui.bank"), 1, &streaming)) {
            vv_fsb_index_close(index);
            if (source)
                fclose(source);
            return 2;
        }
        vv_fsb_layout_options options = {2048, 131072, 0, streaming};
        if (!index || vv_probe_layout_open_file(source, index, &options, &layout)) {
            vv_fsb_index_close(index);
            if (source)
                fclose(source);
            return 2;
        }
        vv_studio_virtual_probe_layout(&layout);
    }
    int result = vv_studio_virtual_probe(argc, argv);
    vv_studio_virtual_probe_layout(NULL);
    vv_fsb_layout_clear(&layout);
    vv_studio_virtual_probe_index(NULL);
    vv_fsb_index_close(index);
    if (source)
        fclose(source);
    return result;
}
#endif
