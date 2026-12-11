/* Observe process events without touching the codec, firmware or user memory. */
#include <psp2kern/io/fcntl.h>
#include <psp2kern/kernel/modulemgr.h>
#include <psp2kern/kernel/proc_event.h>
#include <psp2kern/kernel/processmgr.h>
#include <psp2kern/kernel/sysclib.h>
#include <psp2kern/kernel/threadmgr.h>
#include <stdarg.h>
#ifdef VV_PROBE_WAKE_TICK
#include <psp2kern/kernel/suspend.h>
#endif

#ifndef VV_PROBE_EVENT_CAPACITY
#define VV_PROBE_EVENT_CAPACITY 256
#endif
#define EVENT_CAPACITY VV_PROBE_EVENT_CAPACITY
#define LOG_PATH "ux0:data/Celeste/venezia-probe/lifecycle-kernel.log"

typedef struct {
    unsigned ready;
    SceInt64 time;
    SceUID thread;
    unsigned kind;
    int type;
} Event;

static Event events[EVENT_CAPACITY];
static unsigned event_count;
static SceUID owner = -1, handler = -1, log_fd = -1;

#ifdef VV_PROBE_CAPTURE_DISPLAY
void vnz_capture_display(SceUID log);
#endif

#if defined(VV_PROBE_WAKE_TICK) || defined(VV_PROBE_EVENT_WATCH)
static SceUID wake_thread = -1;
static unsigned wake_stop;

static int refresh_wake_timers(SceSize size, void *argument)
{
    (void) size;
    (void) argument;
#ifdef VV_PROBE_EVENT_WATCH
    const char *path = "ux0:data/Celeste/venezia-probe/lifecycle-watch.log";
    unsigned next_event = 0;
    const unsigned duration = 320;
#else
    const char *path = "ux0:data/Celeste/venezia-probe/lifecycle-wake.log";
    const unsigned duration = 110;
#endif
    SceUID file = ksceIoOpen(path,
                            SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    // Leave the initial suspension untouched, then refresh both idle timers
    // around the host's screen-on request. This thread is independently bounded.
    for (unsigned second = 0; second < duration; ++second) {
        if (__atomic_load_n(&wake_stop, __ATOMIC_ACQUIRE))
            break;
#ifdef VV_PROBE_CAPTURE_DISPLAY
        if (second == 55)
            vnz_capture_display(file);
#endif
#ifdef VV_PROBE_EVENT_WATCH
        int status = 0;
        int queried = ksceKernelGetProcessStatus(owner, &status);
        char line[192];
        int bytes = snprintf(line, sizeof(line),
                             "time_us=%llu query=%08x status=%08x\n",
                             (unsigned long long) ksceKernelGetSystemTimeWide(), queried, status);
        if (file >= 0 && bytes > 0 && (unsigned) bytes < sizeof(line))
            ksceIoWrite(file, line, bytes);
        // Read only published records; the callbacks still perform no I/O.
        unsigned count = __atomic_load_n(&event_count, __ATOMIC_ACQUIRE);
        while (next_event < count && next_event < EVENT_CAPACITY) {
            Event *event = &events[next_event];
            if (!__atomic_load_n(&event->ready, __ATOMIC_ACQUIRE))
                break;
            bytes = snprintf(line, sizeof(line),
                             "event=%u type=%08x thread=%08x time_us=%llu\n",
                             event->kind, event->type, event->thread,
                             (unsigned long long) event->time);
            if (file >= 0 && bytes > 0 && (unsigned) bytes < sizeof(line))
                ksceIoWrite(file, line, bytes);
            ++next_event;
        }
#endif
#ifdef VV_PROBE_WAKE_TICK
        if (second >= 40) {
            int ticked = ksceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
            char line[128];
            int bytes = snprintf(line, sizeof(line), "time_us=%llu tick=%08x pid=%08x\n",
                                 (unsigned long long) ksceKernelGetSystemTimeWide(),
                                 ticked, ksceKernelGetProcessId());
            if (file >= 0 && bytes > 0 && (unsigned) bytes < sizeof(line))
                ksceIoWrite(file, line, bytes);
        }
#endif
        ksceKernelDelayThread(1000000);
    }
    if (file >= 0) {
#ifdef VV_PROBE_EVENT_WATCH
        static const char finished[] = "EVENT WATCH FINISHED\n";
#else
        static const char finished[] = "WAKE TICK FINISHED\n";
#endif
        ksceIoWrite(file, finished, sizeof(finished) - 1);
        ksceIoClose(file);
    }
    return 0;
}
#endif

static void note(const char *format, ...)
{
    char line[256];
    va_list arguments;
    va_start(arguments, format);
    int length = vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    if (length <= 0)
        return;
    if ((unsigned) length >= sizeof(line))
        length = sizeof(line) - 1;
    ksceIoWrite(log_fd, line, length);
    ksceIoWrite(log_fd, "\n", 1);
}

static int record(SceUID pid, unsigned kind, int type)
{
    if (pid != owner)
        return 0;
    /* Callbacks only append. File I/O happens after unregistering the handler. */
    unsigned index = __atomic_fetch_add(&event_count, 1, __ATOMIC_RELAXED);
    if (index < EVENT_CAPACITY) {
        Event *event = &events[index];
        event->time = ksceKernelGetSystemTimeWide();
        event->thread = ksceKernelGetThreadId();
        event->kind = kind;
        event->type = type;
        __atomic_store_n(&event->ready, 1, __ATOMIC_RELEASE);
    }
    return 0;
}

static int on_exit(SceUID pid, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 2, 0);
}

static int on_kill(SceUID pid, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 3, 0);
}

static int on_stop(SceUID pid, int type, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 4, type);
}

static int on_start(SceUID pid, int type, SceProcEventInvokeParam1 *parameter, int extra)
{
    (void) parameter;
    (void) extra;
    return record(pid, 5, type);
}

static int on_switch(int event, int type, SceProcEventInvokeParam2 *parameter, int extra)
{
    (void) extra;
    if (parameter && parameter->size >= sizeof(*parameter))
        return record(parameter->pid, (unsigned) event, type);
    return 0;
}

static const SceProcEventHandler callbacks = {
    .size = sizeof(callbacks),
    .exit = on_exit,
    .kill = on_kill,
    .stop = on_stop,
    .start = on_start,
    .switch_process = on_switch
};

int module_start(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    owner = ksceKernelGetProcessId();
    log_fd = ksceIoOpen(LOG_PATH, SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (log_fd < 0)
        return SCE_KERNEL_START_FAILED;
    int status = 0;
    int queried = ksceKernelGetProcessStatus(owner, &status);
    note("OBSERVER START owner=%08x query=%08x status=%08x time_us=%llu",
         owner, queried, status, (unsigned long long) ksceKernelGetSystemTimeWide());
    handler = ksceKernelRegisterProcEventHandler("VnzLifecycle", &callbacks, 0);
    note("handler=%08x; no media access", handler);
    if (handler < 0) {
        ksceIoClose(log_fd);
        log_fd = -1;
        return SCE_KERNEL_START_FAILED;
    }
    int synced = 0;
    ksceIoSyncByFd(log_fd, &synced);
#if defined(VV_PROBE_WAKE_TICK) || defined(VV_PROBE_EVENT_WATCH)
    wake_thread = ksceKernelCreateThread("VnzWakeTick", refresh_wake_timers,
                                         0x10000100, 0x4000, 0, 0, NULL);
    if (wake_thread < 0 || ksceKernelStartThread(wake_thread, 0, NULL) < 0) {
        int deleted = wake_thread < 0 ? 0 : ksceKernelDeleteThread(wake_thread);
        if (deleted < 0) {
            note("wake startup failed; thread delete=%08x; module retained", deleted);
            return SCE_KERNEL_START_SUCCESS;
        }
        wake_thread = -1;
        int removed = ksceKernelUnregisterProcEventHandler(handler);
        if (removed < 0) {
            note("wake startup failed; unregister=%08x; module retained", removed);
            return SCE_KERNEL_START_SUCCESS;
        }
        ksceIoClose(log_fd);
        return SCE_KERNEL_START_FAILED;
    }
#endif
    return SCE_KERNEL_START_SUCCESS;
}

int module_stop(SceSize size, const void *arguments)
{
    (void) size;
    (void) arguments;
    int result = ksceKernelUnregisterProcEventHandler(handler);
    if (result < 0)
        return SCE_KERNEL_STOP_CANCEL;
    handler = -1;
#if defined(VV_PROBE_WAKE_TICK) || defined(VV_PROBE_EVENT_WATCH)
    __atomic_store_n(&wake_stop, 1, __ATOMIC_RELEASE);
    int joined = wake_thread < 0 ? 0 : ksceKernelWaitThreadEnd(wake_thread, NULL, NULL);
    int deleted = joined < 0 || wake_thread < 0 ? joined : ksceKernelDeleteThread(wake_thread);
    note("wake thread join=%08x delete=%08x", joined, deleted);
    if (joined < 0 || deleted < 0)
        return SCE_KERNEL_STOP_CANCEL;
#endif
    unsigned count = __atomic_load_n(&event_count, __ATOMIC_ACQUIRE);
    for (unsigned i = 0; i < count && i < EVENT_CAPACITY; ++i) {
        Event *event = &events[i];
        if (__atomic_load_n(&event->ready, __ATOMIC_ACQUIRE))
            note("event=%u type=%08x thread=%08x time_us=%llu",
                 event->kind, event->type, event->thread,
                 (unsigned long long) event->time);
        else
            note("incomplete event=%u", i);
    }
    int status = 0;
    int queried = ksceKernelGetProcessStatus(owner, &status);
    note("OBSERVER FINISHED unregister=%08x events=%u overflow=%u query=%08x status=%08x",
         result, count, count > EVENT_CAPACITY ? count - EVENT_CAPACITY : 0, queried, status);
    ksceIoClose(log_fd);
    log_fd = -1;
    return SCE_KERNEL_STOP_SUCCESS;
}
