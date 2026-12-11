/* Probe-only callback timing. No allocation or file I/O occurs in a file read. */
#include "game_stream_trace.h"
#include "../venezia-vorbis/bank_files.h"
#include "fmod_studio.h"
#include <vitasdk.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

#define TRACE_CAPACITY 16384u
#define EVENT_CAPACITY 128u
#define ROOT "ux0:data/Celeste/venezia-probe/"

typedef struct {
    uint64_t begin_us, end_us;
    uint32_t operation, handle, value, received;
    int32_t result;
    uint32_t thread, bank, position, sample, reserved;
} StreamRecord;

typedef struct {
    uint32_t record;
    int32_t result;
    char path[120];
} EventRecord;

_Static_assert(sizeof(StreamRecord) == 56, "Trace wire size");
_Static_assert(sizeof(EventRecord) == 128, "Event wire size");

static StreamRecord records[TRACE_CAPACITY];
static EventRecord events[EVENT_CAPACITY];
static _Atomic unsigned record_count, event_count;

unsigned vnz_game_trace_begin(unsigned operation, void *handle, unsigned value)
{
    unsigned index = atomic_fetch_add_explicit(&record_count, 1, memory_order_relaxed);
    if (index >= TRACE_CAPACITY)
        return index;
    StreamRecord *row = &records[index];
    row->begin_us = sceKernelGetSystemTimeWide();
    row->operation = operation;
    row->handle = (uint32_t) (uintptr_t) handle;
    row->value = value;
    row->thread = (uint32_t) sceKernelGetThreadId();
    row->bank = row->position = row->sample = UINT32_MAX;
    if (handle && operation != VV_GAME_TRACE_START)
        vv_probe_bank_location(handle, &row->bank, &row->position, &row->sample);
    return index;
}

void vnz_game_trace_end(unsigned index, int result, unsigned received, void *handle)
{
    if (index >= TRACE_CAPACITY)
        return;
    StreamRecord *row = &records[index];
    row->end_us = sceKernelGetSystemTimeWide();
    row->result = result;
    row->received = received;
    if (row->operation == VV_GAME_TRACE_OPEN && !result) {
        row->handle = (uint32_t) (uintptr_t) handle;
        vv_probe_bank_location(handle, &row->bank, &row->position, &row->sample);
    }
}

extern FMOD_RESULT __real_fmodreal_FMOD_Studio_EventInstance_Start(FMOD_STUDIO_EVENTINSTANCE *);
extern FMOD_RESULT fmodreal_FMOD_Studio_EventInstance_GetDescription(FMOD_STUDIO_EVENTINSTANCE *, void **);
extern FMOD_RESULT fmodreal_FMOD_Studio_EventDescription_GetPath(FMOD_STUDIO_EVENTDESCRIPTION *, char *, int, int *);

FMOD_RESULT __wrap_fmodreal_FMOD_Studio_EventInstance_Start(FMOD_STUDIO_EVENTINSTANCE *event)
{
    unsigned entry = atomic_fetch_add_explicit(&event_count, 1, memory_order_relaxed);
    EventRecord *name = entry < EVENT_CAPACITY ? &events[entry] : NULL;
    if (name) {
        void *description = NULL;
        name->result = fmodreal_FMOD_Studio_EventInstance_GetDescription(event, &description);
        if (!name->result)
            name->result = fmodreal_FMOD_Studio_EventDescription_GetPath(
                description, name->path, sizeof(name->path), NULL);
        name->path[sizeof(name->path) - 1] = 0;
    }
    unsigned index = vnz_game_trace_begin(VV_GAME_TRACE_START, event, entry);
    if (name)
        name->record = index;
    FMOD_RESULT result = __real_fmodreal_FMOD_Studio_EventInstance_Start(event);
    vnz_game_trace_end(index, result, 0, NULL);
    return result;
}

static int write_trace(const char *path, const void *data, unsigned bytes)
{
    FILE *file = fopen(path, "wb");
    if (!file)
        return -1;
    int failed = fwrite(data, 1, bytes, file) != bytes;
    if (fclose(file))
        failed = 1;
    return failed ? -1 : 0;
}

void vnz_game_trace_close(FILE *log)
{
    // FMOD release has joined every producer before these buffers are read.
    unsigned count = atomic_load_explicit(&record_count, memory_order_relaxed);
    unsigned names = atomic_load_explicit(&event_count, memory_order_relaxed);
    int result = count > TRACE_CAPACITY || names > EVENT_CAPACITY;
    for (unsigned i = 0; i < count && i < TRACE_CAPACITY; ++i) {
        if (!records[i].end_us)
            result = 1;
    }
    if (!result) {
        result = write_trace(ROOT "game-stream-trace.bin", records, count * sizeof(*records));
        if (!result)
            result = write_trace(ROOT "game-event-trace.bin", events, names * sizeof(*events));
    }
    fprintf(log, "GAME STREAM TRACE result=%d records=%u events=%u row_bytes=%u event_bytes=%u\n",
            result, count, names, (unsigned) sizeof(*records), (unsigned) sizeof(*events));
}
