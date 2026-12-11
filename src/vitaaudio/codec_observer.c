#include "codec_timing.h"
/* FMOD 1.10.19 adapter. Check the module and entry points before hooking.
 * FMOD keeps compressed storage, event scheduling and mixing. */
#include <vitasdk.h>
#include <taihen.h>
#include "fmod.h"
#include "setups.h"
#include "codec_formats.h"
#include "codec_seekpoints.h"
#include "codec_extent.h"
#include "codec_admission.h"
#include "codec_callback_audit.h"
#include "codec_diagnostics.h"
#include <stdlib.h>
#include "vnz_vorbis_fsb.h"
#include "codec_prefetch.h"
#include "codec_files.h"
#include "audio.h"
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define READ_OFFSET 0x28c92u
#define SEEK_OFFSET 0x28df2u
#define CLOSE_OFFSET 0x29284u
#define ASSIGN_OFFSET 0x29114u
#define MAX_STREAMS 32u

static _Atomic unsigned calls;
static tai_hook_ref_t read_reference;
static SceUID hook_id = -1;
static int observing, borrowed_worker;

static tai_hook_ref_t seek_reference, close_reference;
static SceUID seek_hook = -1, close_hook = -1;
static tai_hook_ref_t assign_reference;
static SceUID assign_hook = -1;
static _Atomic unsigned reassignments;
static uintptr_t module_text;
static vv_vita_setups setups;
typedef struct {
    const CodecFormat *identity;
    const unsigned char *packet;
    size_t bytes;
    vv_packet_modes modes;
} PreparedFixture;

static PreparedFixture prepared[CODEC_FORMAT_COUNT];
static vv_jobs jobs;
static _Atomic unsigned direct_reads, direct_frames, direct_opens, direct_closes;
static _Atomic unsigned direct_seeks, direct_failures, fallback_reads;
static _Atomic unsigned maximum_read_us;

typedef struct {
    int subsounds;
    uint32_t *waveformat;
    void *plugin_data;
    void *file;
    unsigned size;
    FMOD_FILE_READCALLBACK read;
    FMOD_FILE_SEEKCALLBACK seek;
    void *metadata;
    int waveformat_version;
} CodecState;

#include "codec_diagnostics.inc"
#include "codec_open_trace.inc"

typedef struct {
    CodecState *owner;
    CodecPrefetch *stream;
    vv_fsb_seekpoint *seekpoints;
    unsigned seekpoint_count;
    uint32_t frame, encoded_frames, tail_bytes, tail_remaining;
    int busy, started;
    int file_descriptor;
    unsigned file_origin;
} DirectStream;

typedef struct {
    uintptr_t owner, file;
    unsigned origin, file_bytes;
    int descriptor;
    char path[256];
} FileMapping;
static FileMapping file_mappings[32];
static _Atomic unsigned file_mapping_count;

static DirectStream streams[MAX_STREAMS];
static CodecAdmission admission;
static SceUID registry_gate = -1, decoder_gate = -1;
static unsigned active_streams, peak_streams;
static uintptr_t pool_base;
static size_t pool_bytes;
static _Atomic unsigned index_copies, copied_points, live_points;

void codec_observer_borrow_worker(int borrowed)
{
    borrowed_worker = borrowed;
}

void codec_observer_pool(void *base, size_t bytes)
{
    /* Published before FMOD starts callbacks, retained through its release. */
    pool_base = (uintptr_t) base;
    pool_bytes = bytes;
}

static int pool_contains(uintptr_t address, size_t bytes)
{
    return pool_base && address >= pool_base && bytes <= pool_bytes &&
        address - pool_base <= pool_bytes - bytes;
}

static int copy_native_index(const CodecState *state, const vv_fsb_source *source,
                              vv_fsb_seekpoint **points, unsigned *count)
{
    const uint32_t *words = (const uint32_t *) state;
    if (!pool_contains((uintptr_t) state, 300))
        return -1;
    uintptr_t table = words[0x128 / 4];
    if (table < 8 || !pool_contains(table - 8, 8))
        return -1;
    uint32_t header[2];
    memcpy(header, (const void *) (table - 8), sizeof(header));
    if (header[1] > CODEC_SEEKPOINT_BYTES ||
        !pool_contains(table - 8, (size_t) header[1] + 8))
        return -1;
    return codec_seekpoints_copy((const unsigned char *) (table - 8),
        (size_t) header[1] + 8, words[0x11c / 4], source, points, count);
}

static int wait_gate(SceUID gate)
{
    int result;
    do {
        result = sceKernelWaitSema(gate, 1, NULL);
    } while ((unsigned) result == 0x8002802d);
    return result;
}

static CodecBackend choose_backend(CodecState *state, int eligible)
{
    if (wait_gate(registry_gate))
        return CODEC_BACKEND_UNKNOWN;
    CodecBackend backend = codec_admission_choose(&admission, (uintptr_t) state, eligible);
    if (sceKernelSignalSema(registry_gate, 1))
        return CODEC_BACKEND_UNKNOWN;
    return backend;
}

static int release_backend(CodecState *state)
{
    if (wait_gate(registry_gate))
        return FMOD_ERR_INTERNAL;
    codec_admission_release(&admission, (uintptr_t) state);
    return sceKernelSignalSema(registry_gate, 1) ? FMOD_ERR_INTERNAL : FMOD_OK;
}

static DirectStream *acquire_stream(CodecState *state, int create, int *error)
{
    *error = FMOD_ERR_INTERNAL;
    if (wait_gate(registry_gate))
        return NULL;
    DirectStream *found = NULL, *vacant = NULL;
    for (unsigned i = 0; i < MAX_STREAMS; ++i) {
        if (streams[i].owner == state)
            found = &streams[i];
        else if (!streams[i].owner && !vacant)
            vacant = &streams[i];
    }
    if (!found && create && vacant) {
        found = vacant;
        found->owner = state;
        found->file_descriptor = -1;
        if (++active_streams > peak_streams)
            peak_streams = active_streams;
    }
    if (found && !found->busy) {
        found->busy = 1;
        *error = FMOD_OK;
    } else {
        if (!found && !create)
            *error = FMOD_OK;
        found = NULL;
    }
    if (sceKernelSignalSema(registry_gate, 1)) {
        *error = FMOD_ERR_INTERNAL;
        return NULL;
    }
    return found;
}

static int release_stream(DirectStream *stream, int erase)
{
    if (wait_gate(registry_gate))
        return FMOD_ERR_INTERNAL;
    if (erase) {
        memset(stream, 0, sizeof(*stream));
        --active_streams;
    } else {
        stream->busy = 0;
    }
    return sceKernelSignalSema(registry_gate, 1) ? FMOD_ERR_INTERNAL : FMOD_OK;
}

static _Atomic uint64_t source_total_us, source_max_us;
static _Atomic unsigned source_calls, source_seeks, source_contiguous;
typedef int (*NativeFileTell)(void *file, unsigned *position);
static NativeFileTell native_file_tell;

static int source_read(void *context, uint64_t offset, void *data, size_t bytes)
{
    CodecState *state = context;
    if (offset > UINT32_MAX || bytes > UINT32_MAX)
        return -1;
    unsigned received = 0;
    unsigned timing_phase = codec_timing_phase();
    uint64_t begin = sceKernelGetSystemTimeWide();
    unsigned position = 0;
    int descriptor = -1;
    unsigned origin = 0;
    if (wait_gate(registry_gate))
        return -1;
    for (unsigned i = 0; i < MAX_STREAMS; ++i) {
        if (streams[i].owner == state) {
            descriptor = streams[i].file_descriptor;
            origin = streams[i].file_origin;
            break;
        }
    }
    sceKernelSignalSema(registry_gate, 1);
    int result;
    if (descriptor >= 0) {
        result = codec_files_read(descriptor, (uint64_t) origin + offset, data, bytes);
        received = result ? 0 : (unsigned) bytes;
    } else {
        result = native_file_tell(state->file, &position);
        if (!result && position != offset) {
            ++source_seeks;
            result = state->seek(state->file, (unsigned) offset, NULL);
        } else if (!result) {
            /* Consecutive reads retain the native ring-buffer cursor. */
            ++source_contiguous;
        }
        if (!result)
            result = state->read(state->file, data, (unsigned) bytes, &received, NULL);
    }
    uint64_t elapsed = sceKernelGetSystemTimeWide() - begin;
    codec_timing_record(CODEC_TIME_SOURCE, timing_phase, elapsed);
    /* The mixer can inspect a new source while the producer fills another. */
    atomic_fetch_add_explicit(&source_calls, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&source_total_us, elapsed, memory_order_relaxed);
    uint64_t maximum = atomic_load_explicit(&source_max_us, memory_order_relaxed);
    while (elapsed > maximum && !atomic_compare_exchange_weak_explicit(
               &source_max_us, &maximum, elapsed, memory_order_relaxed, memory_order_relaxed))
        ;
    if (result || received != bytes)
        codec_diagnostic_record(state, CODEC_DIAG_SOURCE, result, offset, bytes, received);
    return result || received != bytes ? -1 : 0;
}

static int execute(void *context, const void *request, size_t bytes,
                   int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    (void) context;
    if (observing == 3)
        return cv_audio_worker_job(request, bytes, pcm, capacity, reply);
    if (wait_gate(decoder_gate))
        return VV_INVALID;
    int result = vv_jobs_execute(&jobs, request, bytes, pcm, capacity, reply);
    return sceKernelSignalSema(decoder_gate, 1) ? VV_INVALID : result;
}

static const PreparedFixture *fixture_matches(CodecState *state)
{
    const uint32_t *words = (const uint32_t *) state;
    const uint32_t *wave = state->waveformat;
    /* Only the observed direct-file and Studio memory layouts are supported.
     * Source length and base come from this codec instance, not a fixture list. */
    if (!wave || (state->waveformat_version != 0 && state->waveformat_version != 3) ||
        wave[1] != 2 || wave[3] != 48000 || wave[2] < 1 || wave[2] > 2 ||
        wave[4] < 3 || !wave[5] || wave[5] > UINT32_MAX / (wave[2] * 2) ||
        words[0xa8 / 4] > UINT32_MAX - wave[4] ||
        (uintptr_t) state->read != module_text + 0x136e6d ||
        (uintptr_t) state->seek != module_text + 0x136e85)
        return NULL;
    for (unsigned i = 0; i < CODEC_FORMAT_COUNT; ++i) {
        const CodecFormat *fixture = prepared[i].identity;
        if (fixture && wave[2] == fixture->channels && words[0x11c / 4] == fixture->crc)
            return &prepared[i];
    }
    return NULL;
}

static int open_direct(DirectStream *direct, CodecState *state)
{
    if (direct->stream)
        return 0;
    codec_diagnostic_record(state, CODEC_DIAG_OPEN, 0, 0, 0, 0);
    const PreparedFixture *format = fixture_matches(state);
    if (!format)
        return FMOD_ERR_INTERNAL;
    const uint32_t *words = (const uint32_t *) state;
    vv_fsb_source source = {
        .read_at = source_read, .context = state,
        .offset = words[0xa8 / 4],
        .bytes = state->waveformat[4], .frames = state->waveformat[5],
        .channels = state->waveformat[2], .rate = 48000, .block_sizes = 0xb8,
        .packet_modes = &format->modes
    };
    if (copy_native_index(state, &source, &direct->seekpoints,
                          &direct->seekpoint_count)) {
        codec_diagnostic_record(state, CODEC_DIAG_INDEX, -1, 0, 0, 0);
        return FMOD_ERR_INTERNAL;
    }
    if (state->waveformat_version == 0 && direct->file_descriptor < 0) {
        /* FMOD retains a bounded filename at +0x2c. Its +0x1c field is
         * for attached filesystem observers, not the active file backend.
         * Match an open original file before cloning its descriptor. */
        if (!pool_contains((uintptr_t) state->file, 0x15c))
            goto failed_file;
        const uint32_t *file = state->file;
        unsigned bytes = 0;
        if (codec_files_clone((const char *) state->file + 0x2c,
                              &direct->file_descriptor, &bytes))
            goto failed_file;
        direct->file_origin = file[0x158 / 4];
        uint64_t end = (uint64_t) direct->file_origin + source.offset + source.bytes;
        if (end > bytes)
            goto failed_file;
    }
    source.seekpoints = direct->seekpoints;
    source.seekpoint_count = direct->seekpoint_count;
    /* FMOD's raw ReadData API exposes the encoder's tail beyond the FSB trim.
     * Channel playback still obtains its logical length from native waveformat. */
    if (codec_encoded_extent_tail(&source, &direct->encoded_frames, &direct->tail_bytes)) {
        codec_diagnostic_record(state, CODEC_DIAG_EXTENT, -1, 0, 0, 0);
        free(direct->seekpoints);
        direct->seekpoints = NULL;
        direct->seekpoint_count = 0;
        return FMOD_ERR_INTERNAL;
    }
    source.frames = direct->encoded_frames;
    direct->tail_remaining = direct->tail_bytes;
    direct->stream = codec_prefetch_open(&source, format->packet, format->bytes);
    if (!direct->stream) {
        free(direct->seekpoints);
        direct->seekpoints = NULL;
        direct->seekpoint_count = 0;
        return FMOD_ERR_INTERNAL;
    }
    ++index_copies;
    copied_points += direct->seekpoint_count;
    live_points += direct->seekpoint_count;
    ++direct_opens;
    return FMOD_OK;

failed_file:
    unsigned mapping_index = atomic_fetch_add_explicit(&file_mapping_count, 1, memory_order_relaxed);
    if (mapping_index < 32) {
        FileMapping *mapping = &file_mappings[mapping_index];
        mapping->owner = (uintptr_t) state;
        mapping->file = (uintptr_t) state->file;
        mapping->descriptor = direct->file_descriptor;
        if (pool_contains((uintptr_t) state->file, 0x15c)) {
            const uint32_t *file = state->file;
            mapping->origin = file[0x158 / 4];
            mapping->file_bytes = file[0x14 / 4];
            memcpy(mapping->path, (const char *) state->file + 0x2c, sizeof(mapping->path));
        }
    }
    codec_diagnostic_record(state, CODEC_DIAG_SOURCE, -1, source.offset, source.bytes, 0);
    free(direct->seekpoints);
    direct->seekpoints = NULL;
    direct->seekpoint_count = 0;
    return FMOD_ERR_INTERNAL;
}

static int direct_read(CodecState *state, void *buffer, unsigned frames,
                       unsigned *received)
{
    *received = 0;
    int result;
    DirectStream *direct = acquire_stream(state, 1, &result);
    if (!direct) {
        ++direct_failures;
        return FMOD_ERR_INTERNAL;
    }
    result = open_direct(direct, state);
    if (!result && !direct->started) {
        result = codec_prefetch_reposition(direct->stream, direct->frame) ?
            FMOD_ERR_INTERNAL : FMOD_OK;
        direct->started = !result;
        if (result)
            codec_diagnostic_record(state, CODEC_DIAG_REPOSITION, result, direct->frame, frames, 0);
    }
    if (!result) {
        unsigned remaining = direct->encoded_frames - direct->frame;
        unsigned wanted = frames < remaining ? frames : remaining;
        if (codec_prefetch_read(direct->stream, direct->frame, buffer, wanted)) {
            codec_diagnostic_record(state, CODEC_DIAG_READ, -1, direct->frame, wanted, 0);
            result = FMOD_ERR_INTERNAL;
        } else {
            direct->frame += wanted;
            *received = wanted;
            ++direct_reads;
            direct_frames += wanted;
            if (wanted != frames) {
                /* Native Vorbis writes PCM first, but publishes its count only
                 * on success. Zero alignment pairs are invalid empty packets. */
                *received = 0;
                result = direct->tail_remaining >= 2 ? FMOD_ERR_FILE_BAD : FMOD_ERR_FILE_EOF;
                direct->tail_remaining = direct->tail_remaining >= 2 ? direct->tail_remaining - 2 : 0;
            }
        }
    }
    if (release_stream(direct, 0))
        result = FMOD_ERR_INTERNAL;
    if (result && result != FMOD_ERR_FILE_EOF && result != FMOD_ERR_FILE_BAD)
        ++direct_failures;
    return result;
}

static int observe_seek(CodecState *state, int subsound, unsigned frame,
                        unsigned timeunit)
{
    /* This pinned entry seeks only the codec's native Vorbis state. FMOD's
     * caller still owns its channel bookkeeping. Claimed sources use our PCM
     * position, absolute file reads and decoder restart instead. */
    CodecBackend backend = choose_backend(state, fixture_matches(state) != NULL);
    if (backend == CODEC_BACKEND_NATIVE)
        return TAI_CONTINUE(int, seek_reference, state, subsound, frame, timeunit);
    if (backend != CODEC_BACKEND_MEDIA) {
        ++direct_failures;
        return FMOD_ERR_INTERNAL;
    }
    int result;
    DirectStream *direct = acquire_stream(state, 1, &result);
    if (!direct) {
        ++direct_failures;
        return FMOD_ERR_INTERNAL;
    }
    result = open_direct(direct, state);
    if (!result && codec_prefetch_pause(direct->stream))
        result = FMOD_ERR_INTERNAL;
    if (!result) {
        if (frame > state->waveformat[5]) {
            codec_diagnostic_record(state, CODEC_DIAG_SEEK, -1, frame, timeunit, 0);
            result = FMOD_ERR_INTERNAL;
        } else {
            direct->frame = frame;
            direct->tail_remaining = direct->tail_bytes;
            ++direct_seeks;
            /* Leave the source paused until its first actual PCM request.
             * Native seek housekeeping must not race speculative file reads. */
            direct->started = 0;
        }
    }
    if (release_stream(direct, 0))
        result = FMOD_ERR_INTERNAL;
    if (result)
        ++direct_failures;
    return result;
}

static int retire_source(CodecState *state)
{
    int result;
    DirectStream *direct = acquire_stream(state, 0, &result);
    if (result) {
        ++direct_failures;
        return result;
    }
    if (direct) {
        if (direct->stream) {
            int closed = codec_prefetch_close(direct->stream);
            if (closed < 0) {
                codec_diagnostic_record(state, CODEC_DIAG_CLOSE, closed, 0, 0, 0);
                /* Keep the index alive when joining the producer fails. */
                ++direct_failures;
                return FMOD_ERR_INTERNAL;
            }
            /* Positive means the failed stream was nevertheless joined and freed. */
            if (closed > 0)
                ++direct_failures;
            direct->stream = NULL;
            free(direct->seekpoints);
            live_points -= direct->seekpoint_count;
            ++direct_closes;
        }
        /* A failed open may own a descriptor even without a producer. */
        if (codec_files_close(&direct->file_descriptor)) {
            ++direct_failures;
            return FMOD_ERR_INTERNAL;
        }
        if (release_stream(direct, 1))
            ++direct_failures;
    }
    if (release_backend(state)) {
        ++direct_failures;
        return FMOD_ERR_INTERNAL;
    }
    return FMOD_OK;
}

static int observe_close(CodecState *state)
{
    int result = retire_source(state);
    return result ? result : TAI_CONTINUE(int, close_reference, state);
}

static int observe_assign(CodecState *state, unsigned channels, unsigned rate,
                           unsigned crc, void *index)
{
    /* FMOD reuses resident codec slots without calling their close callback.
     * Join the previous producer before native initialization replaces it. */
    ++reassignments;
    int result = retire_source(state);
    return result ? result : TAI_CONTINUE(int, assign_reference,
                                         state, channels, rate, crc, index);
}

static int observe_read(void *state, void *buffer, unsigned frames, unsigned *received)
{
    atomic_fetch_add_explicit(&calls, 1, memory_order_relaxed);
    unsigned timing_phase = codec_timing_phase();
    uint64_t begin = sceKernelGetSystemTimeWide();
    int eligible = fixture_matches(state) != NULL;
    CodecBackend backend = observing == 0 ? CODEC_BACKEND_NATIVE :
        choose_backend(state, eligible);
    int result;
    if (backend == CODEC_BACKEND_MEDIA) {
        result = direct_read(state, buffer, frames, received);
    } else if (backend == CODEC_BACKEND_NATIVE) {
        ++fallback_reads;
        result = TAI_CONTINUE(int, read_reference, state, buffer, frames, received);
    } else {
        *received = 0;
        ++direct_failures;
        result = FMOD_ERR_INTERNAL;
    }
    uint64_t end = sceKernelGetSystemTimeWide();
    uint64_t duration = end - begin;
    callback_audit_record((uintptr_t) state, backend, eligible, frames,
                          result ? 0 : *received, result, begin, end,
                          timing_phase == CODEC_TIME_CAPTURE);
    if (backend == CODEC_BACKEND_NATIVE)
        codec_timing_record(eligible ? CODEC_TIME_NATIVE_SUPPORTED :
                            CODEC_TIME_NATIVE_OTHER, timing_phase, duration);
    codec_timing_record(CODEC_TIME_READ, timing_phase, duration);
    if (backend == CODEC_BACKEND_NATIVE || backend == CODEC_BACKEND_MEDIA)
        codec_timing_record(backend == CODEC_BACKEND_NATIVE ?
            CODEC_TIME_NATIVE_READ : CODEC_TIME_REPLACEMENT_READ, timing_phase, duration);
    unsigned elapsed = duration > UINT32_MAX ? UINT32_MAX : (unsigned) duration;
    unsigned maximum = atomic_load_explicit(&maximum_read_us, memory_order_relaxed);
    while (elapsed > maximum && !atomic_compare_exchange_weak_explicit(
               &maximum_read_us, &maximum, elapsed, memory_order_relaxed, memory_order_relaxed))
        ;
    return result;
}

static int prefetch_ready, mailbox_ready, jobs_ready;
static SceUID cache_memory = -1;
static unsigned fail_after;

static int startup_clean(void)
{
    return hook_id < 0 && seek_hook < 0 && close_hook < 0 && assign_hook < 0 &&
        registry_gate < 0 && decoder_gate < 0 && !prefetch_ready &&
        !mailbox_ready && !jobs_ready && cache_memory < 0 && !active_streams &&
        !admission.media_live && !admission.native_live;
}

static int startup_unwind(FILE *log)
{
    /* Called before FMOD can create a source. No callback may retain an owner. */
    if (active_streams)
        return -1;
    if (hook_id >= 0) {
        if (taiHookRelease(hook_id, read_reference))
            return -1;
        hook_id = -1;
    }
    if (assign_hook >= 0) {
        if (taiHookRelease(assign_hook, assign_reference))
            return -1;
        assign_hook = -1;
    }
    if (close_hook >= 0) {
        if (taiHookRelease(close_hook, close_reference))
            return -1;
        close_hook = -1;
    }
    if (seek_hook >= 0) {
        if (taiHookRelease(seek_hook, seek_reference))
            return -1;
        seek_hook = -1;
    }
    if (prefetch_ready) {
        if (codec_prefetch_stop(log))
            return -1;
        prefetch_ready = 0;
    }
    if (cache_memory >= 0) {
        if (sceKernelFreeMemBlock(cache_memory))
            return -1;
        cache_memory = -1;
    }
    if (jobs_ready) {
        vv_jobs_clear(&jobs);
        jobs_ready = 0;
    }
    if (mailbox_ready) {
        if (cv_audio_worker_stop())
            return -1;
        mailbox_ready = 0;
    }
    if (decoder_gate >= 0) {
        if (sceKernelDeleteSema(decoder_gate))
            return -1;
        decoder_gate = -1;
    }
    if (registry_gate >= 0) {
        if (sceKernelDeleteSema(registry_gate))
            return -1;
        registry_gate = -1;
    }
    return startup_clean() ? 0 : -1;
}

int codec_observer_start(SceUID module, int enabled, unsigned selected, FILE *log)
{
    if ((enabled != 0 && enabled != 2 && enabled != 3) || selected != 0 || !startup_clean())
        return -1;
    SceKernelModuleInfo info = {.size = sizeof(info)};
    tai_module_info_t tai = {.size = sizeof(tai)};
    if (sceKernelGetModuleInfo(module, &info) || taiGetModuleInfo("FMODStudio", &tai) ||
        tai.module_nid != 0x48f6cba8 || info.segments[0].memsz != 0x229ed4 ||
        info.segments[1].memsz != 0x481d0)
        return -1;
    const unsigned char *text = info.segments[0].vaddr;
    module_text = (uintptr_t) text;
    fprintf(log, "CODEC OBSERVER module=%08x text=%p data=%p enabled=%d\n",
            tai.module_nid, text, info.segments[1].vaddr, enabled);
    static const unsigned char prologue[] = {
        0x2d, 0xe9, 0xf0, 0x4f, 0x8b, 0xb0, 0xad, 0xf5, 0xc0, 0x5d
    };
    if (memcmp(text + READ_OFFSET, prologue, sizeof(prologue)) ||
        strcmp((const char *) text + 0x215354, "FMOD Vorbis Codec"))
        return -1;
    static const unsigned char tell_prologue[] = {
        0x10, 0xb5, 0x09, 0xb9, 0x1f, 0x20, 0x0a, 0xe0
    };
    if (memcmp(text + 0x3042, tell_prologue, sizeof(tell_prologue)))
        return -1;
    native_file_tell = (NativeFileTell) (text + 0x3043);
    observing = enabled;
    if (enabled >= 2) {
        if (codec_admission_init(&admission, MAX_STREAMS))
            return -1;
        static const unsigned char seek_prologue[] = {0x2d, 0xe9, 0xf0, 0x4f, 0x91, 0xb0};
        static const unsigned char close_prologue[] = {0x10, 0xb5, 0x04, 0x1c, 0xd4, 0xf8};
        static const unsigned char assign_prologue[] = {
            0x2d, 0xe9, 0xf0, 0x47, 0x08, 0x9c, 0x80, 0x46
        };
        if (memcmp(text + ASSIGN_OFFSET, assign_prologue, sizeof(assign_prologue)) ||
            memcmp(text + SEEK_OFFSET, seek_prologue, sizeof(seek_prologue)) ||
            memcmp(text + CLOSE_OFFSET, close_prologue, sizeof(close_prologue)) ||
            vv_vita_setups_init(&setups, module))
            return -1;
        for (unsigned i = 0; i < CODEC_FORMAT_COUNT; ++i) {
            PreparedFixture *format = &prepared[i];
            format->identity = &codec_formats[i];
            vv_fsb_source source = {
                .channels = format->identity->channels, .rate = 48000, .block_sizes = 0xb8
            };
            if (vv_vita_setups_lookup(&setups, format->identity->crc,
                                     &format->packet, &format->bytes) ||
                vv_fsb_read_packet_modes(&source, format->packet, format->bytes, &format->modes))
                return -1;
        }
        source_calls = 0;
        source_total_us = source_max_us = 0;
        vv_jobs_init(&jobs);
        jobs_ready = 1;
        registry_gate = sceKernelCreateSema("VvCodecOwners", 0, 1, 1, NULL);
        if (registry_gate < 0 || fail_after == 1)
            goto failed;
        decoder_gate = sceKernelCreateSema("VvCodecArm", 0, 1, 1, NULL);
        if (decoder_gate < 0 || fail_after == 2)
            goto failed;
        if (enabled == 3 && !borrowed_worker) {
            if (cv_audio_worker_start(log))
                goto failed;
            mailbox_ready = 1;
        }
        fprintf(log, "CODEC DIRECT backend=%s\n", enabled == 3 ? "mep" : "arm");
        /* Prepare each format before the mixer begins; decoder state stays per voice. */
        uint64_t warm_begin = sceKernelGetSystemTimeWide();
        for (unsigned i = 0; i < CODEC_FORMAT_COUNT; ++i) {
            const PreparedFixture *format = &prepared[i];
            const CodecFormat *fixture = format->identity;
            vv_fsb_source warm_source = {
                .read_at = source_read, .bytes = 3, .frames = 1,
                .channels = fixture->channels, .rate = 48000, .block_sizes = 0xb8,
                .packet_modes = &format->modes
            };
            vv_fsb_stream *warm = vv_fsb_stream_open(&warm_source, format->packet,
                                                    format->bytes, execute, NULL);
            if (!warm || vv_fsb_stream_close(warm))
                goto failed;
        }
        fprintf(log, "CODEC DIRECT prepared_us=%llu window_bytes=%u formats=%u\n",
                (unsigned long long) (sceKernelGetSystemTimeWide() - warm_begin),
                (unsigned) VV_FSB_PCM_BYTES, (unsigned) CODEC_FORMAT_COUNT);
        /* Keep the fixed cache outside newlib's 24 MiB heap. Decoder windows
         * need that heap during overlapping sound lifetimes. */
        cache_memory = sceKernelAllocMemBlock("VvPcmCache",
            SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
            (CODEC_PREFETCH_CACHE_BYTES + 4095u) & ~4095u, NULL);
        void *cache_storage = NULL;
        if (cache_memory < 0 || sceKernelGetMemBlockBase(cache_memory, &cache_storage))
            goto failed;
        if (fail_after == 3 || codec_prefetch_start(execute, cache_storage,
                                                   CODEC_PREFETCH_CACHE_BYTES))
            goto failed;
        prefetch_ready = 1;
        if (fail_after == 4)
            goto failed;
        assign_hook = taiHookFunctionOffset(&assign_reference, module, 0,
                                            ASSIGN_OFFSET, 1, observe_assign);
        if (assign_hook < 0)
            goto failed;
        seek_hook = taiHookFunctionOffset(&seek_reference, module, 0, SEEK_OFFSET, 1, observe_seek);
        if (seek_hook < 0 || fail_after == 5)
            goto failed;
        close_hook = taiHookFunctionOffset(&close_reference, module, 0, CLOSE_OFFSET, 1, observe_close);
        fprintf(log, "CODEC DIRECT seek_hook=%08x close_hook=%08x\n",
                seek_hook, close_hook);
        if (close_hook < 0 || fail_after == 6)
            goto failed;
    }
    hook_id = taiHookFunctionOffset(&read_reference, module, 0, READ_OFFSET, 1, observe_read);
    fprintf(log, "CODEC OBSERVER hook=%08x offset=%08x\n", hook_id, READ_OFFSET);
    if (hook_id < 0 || fail_after == 7)
        goto failed;
    return 0;

failed:
    fprintf(log, "CODEC STARTUP unwind=%d\n", startup_unwind(log));
    return -1;
}

int codec_observer_finish(FILE *log)
{
    fprintf(log, "CODEC REASSIGN calls=%u\n", (unsigned) reassignments);
    fprintf(log, "CODEC SOURCE CURSOR seeks=%u consecutive=%u\n",
            (unsigned) source_seeks, (unsigned) source_contiguous);
    unsigned mappings = atomic_load_explicit(&file_mapping_count, memory_order_relaxed);
    fprintf(log, "CODEC FILE MAPPING failures=%u\n", mappings);
    for (unsigned i = 0; i < mappings && i < 32; ++i) {
        const FileMapping *mapping = &file_mappings[i];
        fprintf(log, "CODEC FILE MAPPING owner=%08x file=%08x origin=%u bytes=%u fd=%d path=%.*s\n",
                (unsigned) mapping->owner, (unsigned) mapping->file, mapping->origin,
                mapping->file_bytes, mapping->descriptor, 256, mapping->path);
    }
    callback_audit_dump(log);
    diagnostic_dump(log);
    open_trace_dump(log);
    int invalid = 0;
    /* The caller has already released FMOD and joined its decoding threads. */
    if (observing >= 2) {
        fprintf(log, "CODEC DIRECT opens=%u closes=%u reads=%u frames=%u seeks=%u "
                "failures=%u fallback=%u active=%d max_read_us=%llu\n",
                direct_opens, direct_closes, direct_reads, direct_frames, direct_seeks,
                direct_failures, fallback_reads, active_streams != 0,
                (unsigned long long) maximum_read_us);
        fprintf(log, "CODEC MULTI peak_contexts=%u active_contexts=%u\n",
                peak_streams, active_streams);
        if (active_streams || direct_failures ||
            direct_opens != direct_closes || peak_streams > MAX_STREAMS)
            invalid = 1;
        fprintf(log, "CODEC ADMISSION media_peak=%u native_peak=%u media_live=%u "
                "native_live=%u overflow=%u\n", admission.media_peak, admission.native_peak,
                admission.media_live, admission.native_live, admission.overflowed);
        if (admission.media_peak > MAX_STREAMS ||
            admission.media_live || admission.native_live)
            invalid = 1;
        fprintf(log, "CODEC SEEK INDEX copies=%u points=%u live_points=%u\n",
                index_copies, copied_points, live_points);
        if (live_points)
            invalid = 1;
        if (codec_prefetch_stop(log))
            return -1;
        prefetch_ready = 0;
        if (sceKernelFreeMemBlock(cache_memory))
            return -1;
        cache_memory = -1;
        vv_jobs_clear(&jobs);
        jobs_ready = 0;
        if (taiHookRelease(assign_hook, assign_reference) ||
            taiHookRelease(seek_hook, seek_reference) ||
            taiHookRelease(close_hook, close_reference))
            return -1;
        assign_hook = seek_hook = close_hook = -1;
        if (sceKernelDeleteSema(registry_gate) || sceKernelDeleteSema(decoder_gate))
            return -1;
        registry_gate = decoder_gate = -1;
        fprintf(log, "CODEC DIRECT seek_close_unhook=0\n");
    }
    if (hook_id >= 0) {
        int result = taiHookRelease(hook_id, read_reference);
        fprintf(log, "CODEC OBSERVER unhook=%08x\n", result);
        if (result)
            return -1;
        hook_id = -1;
    }
    if (observing == 3 && !borrowed_worker && cv_audio_worker_stop())
        return -1;
    mailbox_ready = 0;
    fprintf(log, "GAME CODEC COUNTERS calls=%u source_reads=%u source_us=%llu source_max_us=%llu\n",
            (unsigned) calls, source_calls, (unsigned long long) source_total_us,
            (unsigned long long) source_max_us);
    return invalid ? -1 : 0;
}
