/* Capture the failing open in RAM; publish only a complete record. */
#include <errno.h>
#include <malloc.h>

#define OPEN_TRACE_SLOTS 16u

typedef struct {
    _Atomic unsigned ready;
    unsigned reason, detail, allocation_bytes, owner;
    uint64_t time_us, source_offset;
    unsigned source_bytes, frames, channels, rate, seekpoints;
    int allocation_errno, transport, codec_status;
    unsigned handle, heap_arena, heap_used, heap_free, heap_top;
} OpenTrace;

static OpenTrace open_traces[OPEN_TRACE_SLOTS];
static _Atomic unsigned open_trace_count;

void vv_fsb_open_failure(const vv_fsb_source *source, unsigned reason,
                        unsigned detail, unsigned allocation_bytes,
                        int transport, const vv_job_reply *reply)
{
    int saved_errno = errno;
    unsigned index = atomic_fetch_add_explicit(&open_trace_count, 1, memory_order_relaxed);
    if (index >= OPEN_TRACE_SLOTS)
        return;
    OpenTrace *trace = &open_traces[index];
    struct mallinfo heap = mallinfo();
    trace->reason = reason;
    trace->detail = detail;
    trace->allocation_bytes = allocation_bytes;
    trace->time_us = sceKernelGetSystemTimeWide();
    trace->allocation_errno = saved_errno;
    trace->transport = transport;
    trace->codec_status = reply ? reply->status : 0;
    trace->handle = reply ? reply->handle : 0;
    trace->heap_arena = heap.arena;
    trace->heap_used = heap.uordblks;
    trace->heap_free = heap.fordblks;
    trace->heap_top = heap.keepcost;
    if (source) {
        trace->owner = (uintptr_t) source->context;
        trace->source_offset = source->offset;
        trace->source_bytes = source->bytes;
        trace->frames = source->frames;
        trace->channels = source->channels;
        trace->rate = source->rate;
        trace->seekpoints = source->seekpoint_count;
    }
    atomic_store_explicit(&trace->ready, 1, memory_order_release);
}

static void open_trace_dump(FILE *log)
{
    fprintf(log, "CODEC OPEN TRACE seen=%u capacity=%u\n",
            (unsigned) atomic_load_explicit(&open_trace_count, memory_order_relaxed),
            OPEN_TRACE_SLOTS);
    for (unsigned i = 0; i < OPEN_TRACE_SLOTS; ++i) {
        const OpenTrace *trace = &open_traces[i];
        if (!atomic_load_explicit(&trace->ready, memory_order_acquire))
            break;
        fprintf(log, "CODEC OPEN FAILURE index=%u reason=%u detail=%u owner=%08x "
                "time_us=%llu allocation=%u errno=%d transport=%d status=%d handle=%08x "
                "offset=%llu bytes=%u frames=%u channels=%u rate=%u seekpoints=%u "
                "heap_arena=%u heap_used=%u heap_free=%u heap_top=%u\n",
                i, trace->reason, trace->detail, trace->owner,
                (unsigned long long) trace->time_us, trace->allocation_bytes,
                trace->allocation_errno, trace->transport, trace->codec_status, trace->handle,
                (unsigned long long) trace->source_offset, trace->source_bytes, trace->frames,
                trace->channels, trace->rate, trace->seekpoints, trace->heap_arena,
                trace->heap_used, trace->heap_free, trace->heap_top);
    }
}
