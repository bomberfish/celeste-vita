/* Pthread model of the synchronization primitives used by the private scheduler. */
#include "vitasdk.h"
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    pthread_t thread;
    int count, status;
    unsigned waiting;
    int (*entry)(unsigned, void *);
} Object;
static Object *objects[1024];
static int next_id = 1;
static pthread_mutex_t allocation = PTHREAD_MUTEX_INITIALIZER;

static int create(int count)
{
    Object *object = calloc(1, sizeof(*object));
    assert(object);
    pthread_mutex_init(&object->mutex, NULL);
    pthread_cond_init(&object->condition, NULL);
    object->count = count;
    pthread_mutex_lock(&allocation);
    int id = next_id++;
    assert(id < 1024);
    objects[id] = object;
    pthread_mutex_unlock(&allocation);
    return id;
}
static Object *lookup(int id)
{
    pthread_mutex_lock(&allocation);
    assert(id > 0 && id < next_id && objects[id]);
    Object *object = objects[id];
    pthread_mutex_unlock(&allocation);
    return object;
}
static int remove_object(int id)
{
    Object *object = lookup(id);
    pthread_mutex_lock(&allocation);
    objects[id] = NULL;
    pthread_mutex_unlock(&allocation);
    pthread_mutex_destroy(&object->mutex);
    pthread_cond_destroy(&object->condition);
    free(object);
    return 0;
}
int sceKernelCreateSema(const char *n, int a, int count, int max, void *p)
{
    (void)n; (void)a; (void)max; (void)p;
    return create(count);
}
int sceKernelWaitSema(int id, int count, void *timeout)
{
    (void)timeout;
    Object *object = lookup(id);
    pthread_mutex_lock(&object->mutex);
    while (object->count < count)
        pthread_cond_wait(&object->condition, &object->mutex);
    object->count -= count;
    pthread_mutex_unlock(&object->mutex);
    return 0;
}
int sceKernelSignalSema(int id, int count)
{
    Object *object = lookup(id);
    pthread_mutex_lock(&object->mutex);
    object->count += count;
    assert(object->count <= 1);
    pthread_cond_broadcast(&object->condition);
    pthread_mutex_unlock(&object->mutex);
    return 0;
}
int sceKernelDeleteSema(int id) { return remove_object(id); }
int sceKernelCreateEventFlag(const char *n, int a, int bits, void *p)
{
    (void)n; (void)a; (void)p;
    return create(bits);
}
int sceKernelWaitEventFlag(int id, unsigned bits, unsigned mode, unsigned *out, void *timeout)
{
    (void)out; (void)timeout;
    assert(bits == 1 && mode == SCE_EVENT_WAITCLEAR);
    Object *object = lookup(id);
    pthread_mutex_lock(&object->mutex);
    ++object->waiting;
    while (!object->count)
        pthread_cond_wait(&object->condition, &object->mutex);
    --object->waiting;
    object->count = 0;
    pthread_mutex_unlock(&object->mutex);
    return 0;
}
int sceKernelSetEventFlag(int id, unsigned bits)
{
    assert(bits == 1);
    Object *object = lookup(id);
    pthread_mutex_lock(&object->mutex);
    object->count = 1;
    pthread_cond_broadcast(&object->condition);
    pthread_mutex_unlock(&object->mutex);
    return 0;
}
int sceKernelDeleteEventFlag(int id) { return remove_object(id); }
static void *thread_main(void *argument)
{
    Object *object = argument;
    object->status = object->entry(0, NULL);
    return NULL;
}
int sceKernelCreateThread(const char *n, int (*entry)(unsigned, void *), int priority,
                          int stack, int attributes, int affinity, void *p)
{
    (void)n; (void)priority; (void)stack; (void)attributes; (void)affinity; (void)p;
    int id = create(0);
    lookup(id)->entry = entry;
    return id;
}
int sceKernelStartThread(int id, unsigned bytes, void *argument)
{
    assert(!bytes && !argument);
    Object *object = lookup(id);
    return pthread_create(&object->thread, NULL, thread_main, object);
}
int sceKernelWaitThreadEnd(int id, int *status, void *timeout)
{
    (void)timeout;
    Object *object = lookup(id);
    int result = pthread_join(object->thread, NULL);
    *status = object->status;
    return result;
}
int sceKernelDeleteThread(int id) { return remove_object(id); }
uint64_t sceKernelGetSystemTimeWide(void)
{
    struct timespec now;
    assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
}

unsigned host_event_waiting(int id)
{
    Object *object = lookup(id);
    pthread_mutex_lock(&object->mutex);
    unsigned waiting = object->waiting;
    pthread_mutex_unlock(&object->mutex);
    return waiting;
}


void (*host_delay_hook)(unsigned);

int sceKernelDelayThread(unsigned microseconds)
{
    if (host_delay_hook) {
        host_delay_hook(microseconds);
    } else {
        struct timespec delay = {microseconds / 1000000, (microseconds % 1000000) * 1000};
        nanosleep(&delay, NULL);
    }
    return 0;
}
