/* Low-rate thread snapshots use raw I/O so a stdio stall remains observable.
 * This diagnostic never invokes the decoder, changes priorities or frees it. */
#include "media_observer.h"
#include <vitasdk.h>

static unsigned phases[2], indices[2], stopped;
static SceUID observed[2], descriptor = -1, observer = -1;

typedef struct {
    uint32_t magic, bytes;
    uint64_t time_us;
    uint32_t phase[2], index[2];
    int32_t result[2];
    SceKernelThreadInfo threads[2];
} Snapshot;

void media_observer_phase(unsigned lane, unsigned phase, unsigned index)
{
    if (lane > 1)
        return;
    __atomic_store_n(indices + lane, index, __ATOMIC_RELAXED);
    __atomic_store_n(phases + lane, phase, __ATOMIC_RELEASE);
}

static int observe(SceSize size, void *arguments)
{
    (void) size;
    (void) arguments;
    while (!__atomic_load_n(&stopped, __ATOMIC_ACQUIRE)) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        Snapshot snapshot = {.magic = 0x31534d56, .bytes = sizeof(snapshot)};
        snapshot.time_us = sceKernelGetSystemTimeWide();
        for (unsigned lane = 0; lane < 2; ++lane) {
            snapshot.phase[lane] = __atomic_load_n(phases + lane, __ATOMIC_ACQUIRE);
            snapshot.index[lane] = __atomic_load_n(indices + lane, __ATOMIC_RELAXED);
            snapshot.threads[lane].size = sizeof(SceKernelThreadInfo);
            snapshot.result[lane] = sceKernelGetThreadInfo(observed[lane], snapshot.threads + lane);
        }
        if (sceIoWrite(descriptor, &snapshot, sizeof(snapshot)) != sizeof(snapshot))
            return -1;
        sceKernelDelayThread(1000000);
    }
    return 0;
}

int media_observer_start(int jpeg_thread)
{
    observed[0] = sceKernelGetThreadId();
    observed[1] = jpeg_thread;
    descriptor = sceIoOpen("ux0:data/Celeste/venezia-probe/media-observer.bin",
        SCE_O_WRONLY | SCE_O_CREAT | SCE_O_TRUNC, 0666);
    if (descriptor < 0)
        return descriptor;
    observer = sceKernelCreateThread("VvMediaObserver", observe,
        0x10000100, 0x10000, 0, 0, NULL);
    if (observer < 0)
        return observer;
    return sceKernelStartThread(observer, 0, NULL);
}

int media_observer_stop(void)
{
    if (observer < 0)
        return 0;
    __atomic_store_n(&stopped, 1, __ATOMIC_RELEASE);
    int status = -1;
    if (sceKernelWaitThreadEnd(observer, &status, NULL) || status ||
        sceKernelDeleteThread(observer) || sceIoClose(descriptor))
        return -1;
    observer = descriptor = -1;
    return 0;
}
