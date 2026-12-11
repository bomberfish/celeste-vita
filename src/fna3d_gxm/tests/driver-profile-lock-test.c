/* Exercise the driver's actual lock macros with and without timing enabled. */
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    pthread_mutex_t *contextLock;
    unsigned profLockDepth;
    uint64_t profEntryUs, profDriverUs;
    const char *profEntryName;
    unsigned writes;
    void *context;
    unsigned frameIndex;
    int notedInPlaceRename;
    uint64_t profFinishUs, profUploadUs;
    unsigned profFinishCount, profUploadBytes, profUploadCalls;
} GXM_Renderer;

static int profiling;
static unsigned clock_reads, charges;
static uint64_t clock_value;

static int GXM_INTERNAL_ProfileWanted(void) { return profiling; }
static uint64_t sceKernelGetProcessTimeWide(void)
{
    clock_reads++;
    return clock_value += 10;
}
static void GXM_INTERNAL_ProfCharge(const char *name, uint64_t elapsed)
{
    assert(name != NULL && elapsed == 10);
    charges++;
}
static void SDL_LockMutex(pthread_mutex_t *mutex) { assert(pthread_mutex_lock(mutex) == 0); }
static void SDL_UnlockMutex(pthread_mutex_t *mutex) { assert(pthread_mutex_unlock(mutex) == 0); }

#include "driver-profile-lock.inc"

#define GXM_DISPLAY_MAX_PENDING 2
#define SDL_memcpy memcpy
#define FNA3D_LogInfo(...) ((void) 0)

typedef enum {
    FNA3D_SETDATAOPTIONS_NONE,
    FNA3D_SETDATAOPTIONS_DISCARD,
    FNA3D_SETDATAOPTIONS_NOOVERWRITE
} FNA3D_SetDataOptions;

typedef struct {
    int dynamic, slotIndex, size;
    uint32_t slotFrame[2];
    void *slotData[2];
} GXM_Buffer;

static unsigned finishes, renames;

static void sceGxmFinish(void *context)
{
    assert(context != NULL);
    finishes++;
}

static void GXM_INTERNAL_RenameBuffer(GXM_Renderer *renderer, GXM_Buffer *buffer)
{
    (void) renderer;
    renames++;
    buffer->slotIndex ^= 1;
}

#include "driver-profile-upload.inc"

static void check_uploads(void)
{
    unsigned char slots[2][16];
    memset(slots, 0xa5, sizeof(slots));
    GXM_Renderer renderer = {0};
    renderer.frameIndex = 8;
    renderer.context = &renderer;
    GXM_Buffer buffer = {0};
    buffer.dynamic = 1;
    buffer.size = 16;
    buffer.slotData[0] = slots[0];
    buffer.slotData[1] = slots[1];
    const unsigned char data[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    clock_reads = finishes = renames = 0;
    clock_value = 0;

    GXM_INTERNAL_SetBufferData(&renderer, &buffer, 4, (void *) data, 4,
        FNA3D_SETDATAOPTIONS_DISCARD);
    assert(buffer.slotIndex == 1 && renames == 1);
    assert(slots[1][3] == 0xa5 && slots[1][8] == 0xa5);
    assert(memcmp(slots[1] + 4, data, 4) == 0);

    GXM_INTERNAL_SetBufferData(&renderer, &buffer, 8, (void *) data, 4,
        FNA3D_SETDATAOPTIONS_NOOVERWRITE);
    assert(renames == 1 && memcmp(slots[1] + 8, data, 4) == 0);

    /* An in-flight partial update must retain the bytes outside its range. */
    GXM_INTERNAL_SetBufferData(&renderer, &buffer, 0, (void *) data, 2,
        FNA3D_SETDATAOPTIONS_NONE);
    assert(buffer.slotIndex == 0 && renames == 2);
    assert(memcmp(slots[0], data, 2) == 0);
    assert(memcmp(slots[0] + 2, slots[1] + 2, 14) == 0);
    assert(buffer.slotFrame[0] == renderer.frameIndex);

    renderer.frameIndex += GXM_DISPLAY_MAX_PENDING + 1;
    GXM_INTERNAL_SetBufferData(&renderer, &buffer, 0, (void *) data, 4,
        FNA3D_SETDATAOPTIONS_NONE);
    assert(renames == 2 && memcmp(slots[0], data, 4) == 0);

    GXM_INTERNAL_SetBufferData(&renderer, &buffer, 0, (void *) data, 16,
        FNA3D_SETDATAOPTIONS_NONE);
    assert(buffer.slotIndex == 1 && renames == 3);
    assert(memcmp(slots[1], data, 16) == 0);
    assert(finishes == 0);

    GXM_INTERNAL_Finish(&renderer);
    assert(finishes == 1);
    assert(clock_reads == (profiling ? 12u : 0u));
    assert(renderer.profUploadCalls == (profiling ? 5u : 0u));
    assert(renderer.profUploadBytes == (profiling ? 30u : 0u));
    assert(renderer.profUploadUs == (profiling ? 50u : 0u));
    assert(renderer.profFinishCount == (profiling ? 1u : 0u));
    assert(renderer.profFinishUs == (profiling ? 10u : 0u));
}

static void *write_values(void *argument)
{
    GXM_Renderer *renderer = argument;
    for (unsigned i = 0; i < 20000; i++) {
        GXM_LOCK(renderer);
        unsigned value = renderer->writes;
        GXM_LOCK(renderer);
        renderer->writes = value + 1;
        GXM_UNLOCK(renderer);
        GXM_UNLOCK(renderer);
    }
    return NULL;
}

int main(void)
{
    pthread_mutexattr_t attributes;
    pthread_mutex_t mutex;
    assert(pthread_mutexattr_init(&attributes) == 0);
    assert(pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE) == 0);
    assert(pthread_mutex_init(&mutex, &attributes) == 0);
    assert(pthread_mutexattr_destroy(&attributes) == 0);

    for (profiling = 0; profiling <= 1; profiling++) {
        GXM_Renderer renderer = {0};
        renderer.contextLock = &mutex;
        clock_reads = charges = 0;
        clock_value = 0;
        pthread_t first, second;
        assert(pthread_create(&first, NULL, write_values, &renderer) == 0);
        assert(pthread_create(&second, NULL, write_values, &renderer) == 0);
        assert(pthread_join(first, NULL) == 0);
        assert(pthread_join(second, NULL) == 0);
        assert(renderer.writes == 40000);
        assert(renderer.profLockDepth == 0);
        assert(clock_reads == (profiling ? 80000u : 0u));
        assert(charges == (profiling ? 40000u : 0u));
        assert(renderer.profDriverUs == (profiling ? 400000u : 0u));
        check_uploads();
    }
    assert(pthread_mutex_destroy(&mutex) == 0);
    puts("PASS: driver locks, uploads and GPU waits preserve behavior with profiling on/off");
    puts("PASS: disabled entry/upload/wait profiling reads no clocks");
    return 0;
}
