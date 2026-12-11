#include "codec_timing.h"
/* One producer fills bounded per-source queues ahead of the FMOD mixer.
 * Decoder and file calls run outside the registry semaphore. Pausing/closing
 * joins the producer before the caller changes or releases a source. */
#include "codec_prefetch.h"
#include "vnz_vorbis_pcm_cache.h"
#include "codec_diagnostics.h"
#include <vitasdk.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define STREAMS 32u
#define WINDOWS 3u
#define STARTUP_BYTES 4096u

typedef struct {
    unsigned frame, frames;
    unsigned char pcm[VV_FSB_PCM_BYTES];
} Window;

struct CodecPrefetch {
    vv_fsb_source source;
    const unsigned char *setup;
    size_t setup_bytes;
    vv_fsb_stream *decoder;
    vv_pcm_prefix_entry *cached_prefix;
    const unsigned char *resident_pcm;
    int cache_checked;
    SceUID changed;
    unsigned head, count, cursor, read_frame;
    int paused, running, closing, closed, failed;
    int reader_waiting, short_fill;
    unsigned fill_count, lifetime;
    Window *windows;
};

static CodecPrefetch *streams[STREAMS];
static vv_fsb_job_fn execute_job;
static SceUID gate = -1, wake = -1, thread = -1;
static SceUID cache_gate = -1;
static unsigned resident_opens, resident_closes, resident_reads;
static uint64_t resident_bytes, warm_bytes;
static unsigned warm_starts;
static unsigned next_stream, fills, misses, opened, closed;
static unsigned urgent_fills, urgent_closes, startup_requests;
static unsigned startup_handoffs;
static uint64_t wait_us, longest_wait_us;
static int stopping;
static uint64_t open_total_us, first_total_us, later_total_us;
static uint64_t open_max_us, first_max_us, later_max_us;

static unsigned first_fills, later_fills;

#define PCM_CACHE_ENTRIES 128u
#define PCM_CACHE_ENCODED 65536u
#define PCM_CACHE_PREFIX 131072u
/* Metadata and variable-sized payloads share the unchanged storage budget. */
#define PCM_CACHE_BYTES CODEC_PREFETCH_CACHE_BYTES
static vv_pcm_prefix_cache *pcm_cache;


#include "codec_queue_audit.h"

static void add_time(uint64_t elapsed, uint64_t *total, uint64_t *maximum)
{
    *total += elapsed;
    if (elapsed > *maximum)
        *maximum = elapsed;
}

static int lock(void)
{
    if (gate < 0)
        return -1;
    int result;
    do {
        result = sceKernelWaitSema(gate, 1, NULL);
    } while ((unsigned) result == 0x8002802d);
    return result;
}

static void unlock(void)
{
    sceKernelSignalSema(gate, 1);
}

/* Never take the queue gate while holding this lock. A producer releases it
 * before decoding or publishing, so resident readers cannot wait on a job. */
static int cache_lock(void)
{
    if (cache_gate < 0)
        return -1;
    int result;
    do {
        result = sceKernelWaitSema(cache_gate, 1, NULL);
    } while ((unsigned) result == 0x8002802d);
    return result;
}

static void cache_unlock(void)
{
    sceKernelSignalSema(cache_gate, 1);
}

static int wait_changed(SceUID event)
{
    int result;
    do {
        result = sceKernelWaitEventFlag(event, 1, SCE_EVENT_WAITCLEAR, NULL, NULL);
    } while ((unsigned) result == 0x8002802d);
    return result;
}

static int needs_fill(const CodecPrefetch *stream)
{
    unsigned window_frames = VV_FSB_PCM_BYTES / (stream->source.channels * 2);
    /* Keep two decoded windows ready so storage stalls consume decode lead,
     * without adding latency to FMOD's output buffers. */
    return !stream->resident_pcm && stream->count < WINDOWS &&
        stream->cursor - stream->read_frame < window_frames * (WINDOWS - 1);
}

static int producer(unsigned arguments, void *argument)
{
    (void) arguments;
    (void) argument;
    for (;;) {
        if (lock())
            return -1;
        CodecPrefetch *stream = NULL;
        unsigned index = 0;
        /* A blocked reader or closer can stall FMOD's whole mixer. Finish
         * those requests before speculative refills. Equal priorities retain
         * rotation; the current decode is never interrupted. */
        for (unsigned priority = 0; priority < 3 && !stream; ++priority) {
            for (unsigned scanned = 0; scanned < STREAMS; ++scanned) {
                unsigned candidate_index = (next_stream + scanned) % STREAMS;
                CodecPrefetch *candidate = streams[candidate_index];
                if (!candidate)
                    continue;
                int ready = !candidate->paused && !candidate->failed &&
                    needs_fill(candidate) && candidate->cursor < candidate->source.frames;
                if ((priority == 0 && candidate->closing) ||
                    (priority == 1 && ready && candidate->reader_waiting) ||
                    (priority == 2 && ready)) {
                    if (priority == 2 && stream) {
                        /* Refill the shortest buffered duration first. Cross
                         * products avoid division; equal leads retain rotation. */
                        uint64_t ahead = candidate->cursor - candidate->read_frame;
                        uint64_t selected = stream->cursor - stream->read_frame;
                        if (ahead * stream->source.rate >= selected * candidate->source.rate)
                            continue;
                    }
                    stream = candidate;
                    index = candidate_index;
                    if (priority == 0)
                        ++urgent_closes;
                    else if (priority == 1)
                        ++urgent_fills;
                    if (priority < 2)
                        break;
                }
            }
        }
        if (stream)
            next_stream = (index + 1) % STREAMS;
        if (!stream) {
            int done = stopping;
            unlock();
            if (done)
                return 0;
            if (wait_changed(wake))
                return -1;
            continue;
        }

        unsigned audit_phase = codec_timing_phase();
        QueueAudit audit = {
            .begin_us = sceKernelGetSystemTimeWide(),
            .owner = (uintptr_t) stream->source.context,
            .lifetime = stream->lifetime,
            .kind = stream->closing ? 1 : 0,
            .offset = stream->source.offset,
            .frame = stream->cursor,
            .lead = stream->cursor - stream->read_frame,
            .requested = stream->short_fill ? STARTUP_BYTES : VV_FSB_PCM_BYTES,
            .channels = stream->source.channels,
            .source_frames = stream->source.frames,
            .flags = (stream->reader_waiting ? 1u : 0u) |
                (stream->short_fill ? 2u : 0u) | (!stream->decoder ? 4u : 0u)
        };
        stream->running = 1;
        int close = stream->closing;
        unsigned frame = stream->cursor;
        unsigned window_bytes = stream->short_fill ? STARTUP_BYTES : VV_FSB_PCM_BYTES;
        if (!close && stream->short_fill)
            ++startup_requests;
        unlock();

        int failed = 0;
        const unsigned char *pcm = NULL;
        unsigned available = 0;
        if (close) {
            if (cache_lock())
                return -1;
            vv_pcm_prefix_release(pcm_cache, stream->cached_prefix);
            stream->cached_prefix = NULL;
            cache_unlock();
            failed = vv_fsb_stream_close(stream->decoder);
            stream->decoder = NULL;
        } else {

            if (cache_lock())
                return -1;
            if (!stream->cache_checked) {
                stream->cached_prefix = vv_pcm_prefix_acquire(pcm_cache, &stream->source,
                    stream->setup, stream->setup_bytes);
                stream->cache_checked = 1;
            }
            unsigned offset = frame * stream->source.channels * 2;
            available = vv_pcm_prefix_view(pcm_cache, stream->cached_prefix,
                offset, window_bytes, &pcm);
            cache_unlock();
            if (available)
                audit.flags |= 16u;
            if (!available && !stream->decoder) {
                unsigned timing_phase = codec_timing_phase();
                uint64_t begin = sceKernelGetSystemTimeWide();
                stream->decoder = vv_fsb_stream_open(&stream->source, stream->setup,
                    stream->setup_bytes, execute_job, NULL);
                uint64_t elapsed = sceKernelGetSystemTimeWide() - begin;
                codec_timing_record(CODEC_TIME_OPEN, timing_phase, elapsed);
                add_time(elapsed, &open_total_us, &open_max_us);
            }
            unsigned timing_phase = codec_timing_phase();
            uint64_t begin = sceKernelGetSystemTimeWide();

            int decoded = 0;
            if (!available) {
                decoded = stream->decoder ? vv_fsb_stream_window_limit(stream->decoder,
                    offset, window_bytes, &pcm, &available) : -1;
                if (!decoded) {
                    if (cache_lock())
                        return -1;
                    vv_pcm_prefix_store(pcm_cache, stream->cached_prefix, offset, pcm, available);
                    cache_unlock();
                }
            }
            failed = decoded != 0;
            if (failed)
                codec_diagnostic_record(stream->source.context, stream->decoder ?
                    CODEC_DIAG_PRODUCER_WINDOW : CODEC_DIAG_PRODUCER_OPEN,
                    decoded, frame, VV_FSB_PCM_BYTES, available);
            uint64_t elapsed = sceKernelGetSystemTimeWide() - begin;
            codec_timing_record(stream->fill_count ? CODEC_TIME_LATER_FILL :
                CODEC_TIME_FIRST_FILL, timing_phase, elapsed);
            if (stream->fill_count++ == 0) {
                ++first_fills;
                add_time(elapsed, &first_total_us, &first_max_us);
            } else {
                ++later_fills;
                add_time(elapsed, &later_total_us, &later_max_us);
            }
        }

        if (lock())
            return -1;
        audit.end_us = sceKernelGetSystemTimeWide();
        audit.received = available;
        audit.flags |= failed ? 8u : 0u;
        queue_audit_record(&audit, audit_phase);
        if (failed)
            stream->failed = 1;
        if (close) {
            stream->closed = 1;
            streams[index] = NULL;
            ++closed;
        } else if (!failed) {
            unsigned stride = stream->source.channels * 2;
            if (!available || available > VV_FSB_PCM_BYTES || available % stride ||
                available / stride > stream->source.frames - frame) {
                stream->failed = 1;
            } else {
                Window *window = &stream->windows[(stream->head + stream->count) % WINDOWS];
                window->frame = frame;
                window->frames = available / stride;
                memcpy(window->pcm, pcm, available);
                stream->cursor += window->frames;
                stream->short_fill = 0;
                ++stream->count;
                ++fills;
            }
        }
        int handoff = !close && !failed && window_bytes == STARTUP_BYTES &&
            stream->reader_waiting;
        stream->running = 0;
        /* Publish completion while the object is still protected. A closer
         * may free it immediately after observing closed and taking the gate. */
        sceKernelSetEventFlag(stream->changed, 1);
        unlock();
        /* Let the awakened reader submit the next sound before a long
         * background fill starts. No source is accessed after yielding. */
        if (handoff) {
            ++startup_handoffs;
            sceKernelDelayThread(1000);
        }
    }
}

static int release_resources(void)
{
    int failed = 0;
    if (thread >= 0) {
        if (sceKernelDeleteThread(thread))
            failed = 1;
        else
            thread = -1;
    }
    if (wake >= 0) {
        if (sceKernelDeleteEventFlag(wake))
            failed = 1;
        else
            wake = -1;
    }
    if (gate >= 0) {
        if (sceKernelDeleteSema(gate))
            failed = 1;
        else
            gate = -1;
    }
    if (cache_gate >= 0) {
        if (sceKernelDeleteSema(cache_gate))
            failed = 1;
        else
            cache_gate = -1;
    }
    if (!failed) {
        pcm_cache = NULL;
    }
    return failed ? -1 : 0;
}

int codec_prefetch_start(vv_fsb_job_fn execute, void *storage, size_t bytes)
{
    if (!execute || !storage || bytes < PCM_CACHE_BYTES ||
        gate >= 0 || wake >= 0 || thread >= 0 || cache_gate >= 0)
        return -1;
    /* Start/stop are serialized by the caller. Reset session state before
     * publishing the new producer; a prior shutdown must not stop it. */

    pcm_cache = vv_pcm_prefix_init_packed(storage, PCM_CACHE_BYTES,
        PCM_CACHE_ENTRIES, PCM_CACHE_ENCODED, PCM_CACHE_PREFIX);
    if (!pcm_cache)
        return -1;
    stopping = 0;
    next_stream = fills = misses = opened = closed = 0;
    urgent_fills = urgent_closes = startup_requests = 0;
    startup_handoffs = 0;
    resident_opens = resident_closes = resident_reads = 0;
    resident_bytes = warm_bytes = 0;
    warm_starts = 0;
    queue_audit_seen = 0;
    wait_us = longest_wait_us = 0;
    open_total_us = first_total_us = later_total_us = 0;
    open_max_us = first_max_us = later_max_us = 0;
    first_fills = later_fills = 0;
    execute_job = execute;
    gate = sceKernelCreateSema("VvPrefetchGate", 0, 1, 1, NULL);
    if (gate < 0)
        goto failed;
    cache_gate = sceKernelCreateSema("VvCacheGate", 0, 1, 1, NULL);
    if (cache_gate < 0)
        goto failed;
    wake = sceKernelCreateEventFlag("VvPrefetchWake", 0, 0, NULL);
    if (wake < 0)
        goto failed;
    thread = sceKernelCreateThread("VvPrefetch", producer, 0x60, 65536, 0, 0, NULL);
    if (thread < 0 || sceKernelStartThread(thread, 0, NULL))
        goto failed;
    return 0;

failed:
    /* No producer is running when creation or thread startup fails. */
    release_resources();
    execute_job = NULL;
    return -1;
}

CodecPrefetch *codec_prefetch_open(const vv_fsb_source *source,
                                  const unsigned char *setup, size_t setup_bytes)
{
    if (gate < 0 || thread < 0 || !source || !setup || !setup_bytes || source->channels < 1 ||
        source->channels > 2 || !source->frames)
        return NULL;
    CodecPrefetch *stream = calloc(1, sizeof(*stream));
    if (!stream)
        return NULL;
    stream->source = *source;
    stream->setup = setup;
    stream->setup_bytes = setup_bytes;
    stream->paused = 1;
    stream->changed = sceKernelCreateEventFlag("VvPrefetchReady", 0, 0, NULL);
    if (stream->changed < 0 || lock()) {
        if (stream->changed >= 0)
            sceKernelDeleteEventFlag(stream->changed);
        free(stream->windows);
        free(stream);
        return NULL;
    }
    for (unsigned i = 0; i < STREAMS; ++i) {
        if (!streams[i]) {
            if (cache_lock()) {
                unlock();
                sceKernelDeleteEventFlag(stream->changed);
                free(stream->windows);
                free(stream);
                return NULL;
            }
            const unsigned char *ready_pcm = NULL;
            unsigned ready_bytes = 0;
            stream->cached_prefix = vv_pcm_prefix_acquire_ready(pcm_cache, source,
                setup, setup_bytes, &ready_pcm, &ready_bytes);
            if (stream->cached_prefix) {
                stream->cache_checked = 1;
                if (ready_bytes == source->frames * source->channels * 2) {
                    stream->resident_pcm = ready_pcm;
                    ++resident_opens;
                }
            }
            /* Complete cached clips read pinned PCM directly; only queued
             * playback needs the three windows. Unwind the pin if allocation fails. */
            if (!stream->resident_pcm) {
                stream->windows = calloc(WINDOWS, sizeof(*stream->windows));
                if (!stream->windows) {
                    vv_pcm_prefix_release(pcm_cache, stream->cached_prefix);
                    cache_unlock();
                    unlock();
                    sceKernelDeleteEventFlag(stream->changed);
                    free(stream->windows);
                    free(stream);
                    return NULL;
                }
            }
            cache_unlock();
            streams[i] = stream;
            stream->lifetime = ++opened;
            unlock();
            return stream;
        }
    }
    unlock();
    sceKernelDeleteEventFlag(stream->changed);
    free(stream->windows);
    free(stream);
    return NULL;
}

int codec_prefetch_pause(CodecPrefetch *stream)
{
    if (!stream)
        return -1;
    for (;;) {
        if (lock())
            return -1;
        stream->paused = 1;
        int running = stream->running;
        int failed = stream->failed || stream->closing;
        unlock();
        if (!running)
            return failed ? -1 : 0;
        if (wait_changed(stream->changed))
            return -1;
    }
}

int codec_prefetch_reposition(CodecPrefetch *stream, unsigned frame)
{
    if (!stream || lock())
        return -1;
    if (!stream->paused || stream->running || stream->closing ||
        stream->failed || frame > stream->source.frames) {
        unlock();
        return -1;
    }
    stream->head = stream->count = 0;
    stream->reader_waiting = 0;
    /* A seek or new sound needs a quick first answer. Following fills
     * retain the larger batches needed for sustained throughput. */
    stream->short_fill = 1;
    stream->cursor = stream->read_frame = frame;
    if (stream->resident_pcm) {
        stream->cursor = stream->source.frames;
        stream->short_fill = 0;
    } else if (stream->cached_prefix) {
        if (cache_lock()) {
            unlock();
            return -1;
        }
        unsigned stride = stream->source.channels * 2;
        const unsigned char *pcm = NULL;
        unsigned available = vv_pcm_prefix_view(pcm_cache, stream->cached_prefix,
            frame * stride, VV_FSB_PCM_BYTES, &pcm);
        if (available) {
            /* Start from published PCM while the producer handles other jobs.
             * Subsequent fills continue from this window's exact end. */
            Window *window = &stream->windows[0];
            window->frame = frame;
            window->frames = available / stride;
            memcpy(window->pcm, pcm, available);
            stream->count = 1;
            stream->cursor += window->frames;
            stream->short_fill = 0;
            ++warm_starts;
            warm_bytes += available;
        }
        cache_unlock();
    }
    stream->paused = 0;
    sceKernelSetEventFlag(wake, 1);
    unlock();
    return 0;
}

int codec_prefetch_read(CodecPrefetch *stream, unsigned frame, void *output,
                        unsigned frames)
{
    if (!stream || (!output && frames))
        return -1;
    unsigned stride = stream->source.channels * 2;
    unsigned char *destination = output;
    while (frames) {
        if (lock())
            return -1;
        if (stream->failed || stream->closing || stream->paused ||
            frame != stream->read_frame || frames > stream->source.frames - frame) {
            unlock();
            return -1;
        }
        if (stream->resident_pcm) {
            /* A complete pinned clip is immutable. No producer or media job
             * is needed for reading, seeking or closing this lifetime. */
            size_t bytes = (size_t) frames * stride;
            memcpy(destination, stream->resident_pcm + (size_t) frame * stride, bytes);
            stream->read_frame += frames;
            ++resident_reads;
            resident_bytes += bytes;
            unlock();
            return 0;
        }
        if (!stream->count) {

            unsigned audit_phase = codec_timing_phase();
            QueueAudit audit = {
                .begin_us = sceKernelGetSystemTimeWide(),
                .owner = (uintptr_t) stream->source.context,
                .lifetime = stream->lifetime,
                .kind = 2,
                .offset = stream->source.offset,
                .frame = stream->read_frame,
                .lead = stream->cursor - stream->read_frame,
                .requested = frames,
                .channels = stream->source.channels,
                .source_frames = stream->source.frames,
                .flags = (stream->running ? 1u : 0u) | (stream->short_fill ? 2u : 0u)
            };
            ++misses;
            stream->reader_waiting = 1;
            sceKernelSetEventFlag(wake, 1);
            unlock();
            uint64_t begin = sceKernelGetSystemTimeWide();
            if (wait_changed(stream->changed) || lock())
                return -1;
            uint64_t elapsed = sceKernelGetSystemTimeWide() - begin;
            audit.end_us = sceKernelGetSystemTimeWide();
            queue_audit_record(&audit, audit_phase);
            wait_us += elapsed;
            if (elapsed > longest_wait_us)
                longest_wait_us = elapsed;
            unlock();
            continue;
        }
        stream->reader_waiting = 0;
        Window *window = &stream->windows[stream->head];
        unsigned within = frame - window->frame;
        if (frame < window->frame || within >= window->frames) {
            unlock();
            return -1;
        }
        unsigned count = window->frames - within;
        if (count > frames)
            count = frames;
        memcpy(destination, window->pcm + within * stride, count * stride);
        stream->read_frame += count;
        if (within + count == window->frames) {
            stream->head = (stream->head + 1) % WINDOWS;
            --stream->count;
        }
        if (!stream->running && needs_fill(stream))
            sceKernelSetEventFlag(wake, 1);
        unlock();
        destination += count * stride;
        frame += count;
        frames -= count;
    }
    return 0;
}

int codec_prefetch_close(CodecPrefetch *stream)
{
    if (!stream)
        return 0;
    for (;;) {
        if (lock())
            return -1;
        stream->closing = 1;
        if (stream->resident_pcm) {
            if (cache_lock()) {
                unlock();
                return -1;
            }
            vv_pcm_prefix_release(pcm_cache, stream->cached_prefix);
            cache_unlock();
            stream->cached_prefix = NULL;
            stream->resident_pcm = NULL;
            for (unsigned i = 0; i < STREAMS; ++i) {
                if (streams[i] == stream) {
                    streams[i] = NULL;
                    break;
                }
            }
            stream->closed = 1;
            ++closed;
            ++resident_closes;
        }
        if (stream->closed) {
            int failed = stream->failed;
            unlock();
            sceKernelDeleteEventFlag(stream->changed);
            free(stream->windows);
            free(stream);
            return failed ? 1 : 0;
        }
        sceKernelSetEventFlag(wake, 1);
        unlock();
        if (wait_changed(stream->changed))
            return -1;
    }
}

int codec_prefetch_stop(FILE *log)
{
    if (!log || lock())
        return -1;
    for (unsigned i = 0; i < STREAMS; ++i) {
        if (streams[i]) {
            unlock();
            return -1;
        }
    }
    stopping = 1;
    sceKernelSetEventFlag(wake, 1);
    unlock();
    int status = -1;
    if (sceKernelWaitThreadEnd(thread, &status, NULL) || status)
        return -1;

    vv_pcm_prefix_stats cache_stats;
    vv_pcm_prefix_get_stats(pcm_cache, &cache_stats);
    fprintf(log, "CODEC PCM CACHE acquisitions=%llu matches=%llu inserts=%llu full=%llu "
            "ineligible=%llu read_failures=%llu hit_bytes=%llu stored_bytes=%llu "
            "references=%u peak_references=%u entries=%u encoded=%u prefix=%u storage=%u\n",
            (unsigned long long) cache_stats.acquisitions,
            (unsigned long long) cache_stats.matches,
            (unsigned long long) cache_stats.inserts,
            (unsigned long long) cache_stats.full,
            (unsigned long long) cache_stats.ineligible,
            (unsigned long long) cache_stats.read_failures,
            (unsigned long long) cache_stats.hit_bytes,
            (unsigned long long) cache_stats.stored_bytes,
            cache_stats.references, cache_stats.peak_references, PCM_CACHE_ENTRIES,
            PCM_CACHE_ENCODED, PCM_CACHE_PREFIX, PCM_CACHE_BYTES);
    if (vv_pcm_prefix_reset(pcm_cache))
        return -1;
    pcm_cache = NULL;
    fprintf(log, "CODEC RESIDENT opens=%u closes=%u reads=%u bytes=%llu\n",
            resident_opens, resident_closes, resident_reads,
            (unsigned long long) resident_bytes);
    if (resident_opens != resident_closes)
        return -1;
    fprintf(log, "CODEC PREFETCH WARM starts=%u bytes=%llu\n",
            warm_starts, (unsigned long long) warm_bytes);
    queue_audit_dump(log);
    fprintf(log, "CODEC PREFETCH opens=%u closes=%u fills=%u misses=%u "
            "wait_us=%llu longest_wait_us=%llu windows=%u window_bytes=%u joined=1 refill_fraction=2/1\n",
            opened, closed, fills, misses, (unsigned long long) wait_us,
            (unsigned long long) longest_wait_us, WINDOWS, (unsigned) VV_FSB_PCM_BYTES);
    fprintf(log, "CODEC PREFETCH PRIORITY urgent_fills=%u urgent_closes=%u policy=close-reader-shortest-lead\n",
            urgent_fills, urgent_closes);
    fprintf(log, "CODEC PREFETCH STARTUP short_requests=%u initial_bytes=%u steady_bytes=%u\n",
            startup_requests, STARTUP_BYTES, (unsigned) VV_FSB_PCM_BYTES);
    fprintf(log, "CODEC PREFETCH HANDOFF count=%u delay_us=1000\n", startup_handoffs);
    fprintf(log, "CODEC PRODUCER PROFILE opens=%u open_us=%llu open_max_us=%llu "
            "first=%u first_us=%llu first_max_us=%llu later=%u later_us=%llu later_max_us=%llu\n",
            opened, (unsigned long long) open_total_us, (unsigned long long) open_max_us,
            first_fills, (unsigned long long) first_total_us, (unsigned long long) first_max_us,
            later_fills, (unsigned long long) later_total_us, (unsigned long long) later_max_us);
    if (release_resources())
        return -1;
    execute_job = NULL;
    return opened != closed;
}
