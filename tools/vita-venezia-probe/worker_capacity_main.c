/* Measure complete resident-worker decode windows, including transport waits.
 * Fixture I/O and reference comparisons stay outside the measured windows. */
#include "client.h"
#include "../venezia-vorbis/bounded_fixture.h"
#include <vitasdk.h>
#include <taihen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef VV_CAPACITY_GRAPHICS
#include "worker_graphics.h"
#endif

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define MAX_WINDOWS 16384u
#ifndef VV_CAPACITY_WAIT_US
#define VV_CAPACITY_WAIT_US 1000
#endif

int _newlib_heap_size_user = 12 * 1024 * 1024;

typedef struct {
    uint32_t offset, bytes, elapsed_us;
} decode_window;

static FILE *log_file;
static vv_vita_client client;
static decode_window windows[MAX_WINDOWS];
static unsigned times[MAX_WINDOWS];
static unsigned operations[5];
#ifdef VV_CAPACITY_WAIT_PROFILE
static unsigned wait_calls;
static SceUID main_thread;
static uint64_t decode_run_clocks;
#endif

static void retain(const char *phase, int result)
{
    fprintf(log_file, "CAPACITY RECOVERY REQUIRED phase=%s result=%08x\n", phase, result);
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
    }
}

static int wait_once(void *context)
{
    (void) context;
#ifdef VV_CAPACITY_WAIT_PROFILE
    ++wait_calls;
#endif
    int result = sceKernelDelayThread(VV_CAPACITY_WAIT_US);
    return (unsigned) result == 0x8002802d ? 0 : result;
}

#ifdef VV_CAPACITY_WAIT_PROFILE
static uint64_t thread_run_clocks(void)
{
    SceKernelThreadInfo info = {.size = sizeof(info)};
    int result = sceKernelGetThreadInfo(main_thread, &info);
    if (result)
        retain("thread clocks", result);
    return info.runClocks;
}
#endif

static int execute_job(const void *request, size_t bytes, int16_t *pcm,
                       size_t capacity, vv_job_reply *reply)
{
    uint32_t operation;
    memcpy(&operation, request, sizeof(operation));
    int result = vv_vita_client_job(&client, request, bytes, pcm, capacity, reply);
    if (result || reply->status || operation < VV_JOB_OPEN || operation > VV_JOB_CLOSE)
        retain("job", result ? result : reply->status);
    ++operations[operation];
    return 0;
}

static int compare_time(const void *left, const void *right)
{
    unsigned a = *(const unsigned *) left;
    unsigned b = *(const unsigned *) right;
    return (a > b) - (a < b);
}

static unsigned read32(const unsigned char *data)
{
    return data[0] | (unsigned) data[1] << 8 |
           (unsigned) data[2] << 16 | (unsigned) data[3] << 24;
}

int main(void)
{
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
    log_file = fopen(ROOT "capacity-user.log", "w");
    if (!log_file)
        return 1;
    setvbuf(log_file, NULL, _IONBF, 0);

    unsigned voices = 0;
    FILE *file = fopen(ROOT "capacity-config.txt", "r");
    if (!file)
        retain("config open", -1);
    int parsed = fscanf(file, "%u", &voices);
    fclose(file);
    if (parsed != 1 || !voices || voices > VV_JOB_STREAMS)
        retain("config", -1);

    file = fopen(ROOT "decoder.vvp", "rb");
    struct stat info;
    if (!file || fstat(fileno(file), &info) || info.st_size < 42 || info.st_size > 0x800000)
        retain("fixture size", -1);
    unsigned bytes = info.st_size;
    unsigned char *fixture = malloc(bytes);
    if (!fixture || fread(fixture, bytes, 1, file) != 1 || fclose(file) ||
        memcmp(fixture, "VVP1", 4))
        retain("fixture", -1);
    unsigned frames = read32(fixture + 4);
    unsigned channels = fixture[23];
    unsigned rate = read32(fixture + 24);
    if (channels < 1 || channels > 2 || !frames || frames > 48000 * 300 ||
        rate < 8000 || rate > 48000)
        retain("fixture format", -1);

    int result = scePowerSetArmClockFrequency(444);
    fprintf(log_file, "CAPACITY START voices=%u frames=%u channels=%u rate=%u "
            "window_bytes=%u arm_result=%08x arm_clock=%d\n", voices, frames,
            channels, rate, VV_FIXTURE_WINDOW_BYTES, result, scePowerGetArmClockFrequency());
    if (result || scePowerGetArmClockFrequency() != 444)
        retain("ARM clock", result);
#ifdef VV_CAPACITY_WAIT_PROFILE
    main_thread = sceKernelGetThreadId();
#endif

    SceUID provider = taiLoadStartKernelModule(ROOT "worker-provider.skprx", 0, NULL, 0);
    if (provider < 0)
        retain("provider", provider);
    vv_vita_worker_call call = NULL;
    void *target = &call;
    int status = 0;
    SceUID shim = sceKernelLoadStartModule(ROOT "worker-client.suprx",
        sizeof(target), &target, 0, NULL, &status);
    if (shim < 0 || status || !call)
        retain("shim", shim < 0 ? shim : status);
    result = vv_vita_client_open(&client, call, wait_once, NULL,
        sceKernelGetSystemTimeWide() + 1);
    if (result)
        retain("worker open", result);

#ifdef VV_CAPACITY_GRAPHICS
    result = vv_probe_graphics_start();
    if (result)
        retain("graphics start", result);
#endif

    vv_bounded_fixture *streams[VV_JOB_STREAMS] = {0};
    SceInt64 open_started = sceKernelGetSystemTimeWide();
    for (unsigned voice = 0; voice < voices; ++voice) {
        streams[voice] = vv_bounded_fixture_open(fixture, bytes, frames, channels, execute_job);
        if (!streams[voice])
            retain("stream open", voice);
    }
    unsigned open_us = sceKernelGetSystemTimeWide() - open_started;

    FILE *output = fopen(ROOT "capacity-decoded.pcm", "wb");
    if (!output)
        retain("output", -1);
    unsigned total = frames * channels * 2;
    unsigned batches = 0, late = 0, hash = 2166136261u;
    uint64_t decode_us = 0;
    SceInt64 next_tick = 0;
#ifdef VV_CAPACITY_GRAPHICS
    vv_probe_graphics_phase(1);
#endif
    for (unsigned offset = 0; offset < total;) {
        if (batches == MAX_WINDOWS)
            retain("window count", batches);
        if (sceKernelGetSystemTimeWide() >= next_tick) {
            if (sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT))
                retain("power tick", -1);
            next_tick = sceKernelGetSystemTimeWide() + 1000000;
        }
        const unsigned char *data[VV_JOB_STREAMS];
        unsigned available[VV_JOB_STREAMS];
#ifdef VV_CAPACITY_WAIT_PROFILE
        uint64_t clocks_before = thread_run_clocks();
#endif
        SceInt64 started = sceKernelGetSystemTimeWide();
        for (unsigned voice = 0; voice < voices; ++voice) {
            if (vv_bounded_fixture_window(streams[voice], offset, &data[voice], &available[voice]) ||
                !available[voice] || available[voice] > total - offset)
                retain("decode window", voice);
        }
        unsigned elapsed = sceKernelGetSystemTimeWide() - started;
#ifdef VV_CAPACITY_WAIT_PROFILE
        uint64_t clocks_after = thread_run_clocks();
        if (clocks_after < clocks_before)
            retain("nonmonotonic thread clocks", -1);
        decode_run_clocks += clocks_after - clocks_before;
#endif
        times[batches] = elapsed;
        windows[batches++] = (decode_window) {offset, available[0], elapsed};
        decode_us += elapsed;
        if ((uint64_t) elapsed * rate >
            (uint64_t) (available[0] / (channels * 2)) * 1000000)
            ++late;

        // Validate every voice, but write only one reference-sized capture.
        for (unsigned voice = 1; voice < voices; ++voice) {
            if (available[voice] != available[0] || memcmp(data[voice], data[0], available[0]))
                retain("voice mismatch", voice);
        }
        if (fwrite(data[0], available[0], 1, output) != 1)
            retain("PCM write", -1);
        for (unsigned i = 0; i < available[0]; ++i)
            hash = (hash ^ data[0][i]) * 16777619u;
        offset += available[0];
    }
    if (fclose(output))
        retain("PCM close", -1);
    for (unsigned voice = 0; voice < voices; ++voice) {
        if (vv_bounded_fixture_close(streams[voice]))
            retain("stream close", voice);
    }
    result = vv_vita_client_close(&client);
    if (result)
        retain("worker close", result);
#ifdef VV_CAPACITY_GRAPHICS
    // Keep drawing after the decoder resets firmware and releases its arena.
    vv_probe_graphics_phase(2);
    result = vv_probe_graphics_stop();
    if (result)
        retain("graphics stop", result);
#endif
    result = sceKernelStopUnloadModule(shim, 0, NULL, 0, NULL, &status);
    if (result || status)
        retain("shim unload", result ? result : status);
    free(fixture);

    file = fopen(ROOT "capacity-windows.bin", "wb");
    if (!file || fwrite(windows, sizeof(*windows), batches, file) != batches || fclose(file))
        retain("timing write", -1);
    qsort(times, batches, sizeof(*times), compare_time);
#ifdef VV_CAPACITY_WAIT_PROFILE
    // These are raw scheduler counters for this client thread only. They do
    // not include the kernel worker, FMOD, other threads or MeP execution.
    fprintf(log_file, "CAPACITY WAIT wait_us=%u waits=%u client_run_clocks=%llu\n",
        VV_CAPACITY_WAIT_US, wait_calls, (unsigned long long) decode_run_clocks);
#endif
    fprintf(log_file, "CAPACITY PASSED voices=%u batches=%u open_us=%u decode_us=%llu "
            "p50_us=%u p95_us=%u max_us=%u late=%u bytes=%u pcm_fnv=%08x "
            "jobs=%u opens=%u decodes=%u restarts=%u closes=%u quiescent=1\n",
            voices, batches, open_us, (unsigned long long) decode_us,
            times[batches / 2], times[(batches - 1) * 95 / 100], times[batches - 1],
            late, total, hash, client.jobs, operations[1], operations[2], operations[3], operations[4]);
    fclose(log_file);
    return 0;
}
