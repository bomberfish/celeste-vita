/* System-wide idle counters include the decoder producer and kernel worker.
 * Samples are collected in memory; logging happens after the recording ends. */
#include "game_cpu.h"
#include <vitasdk.h>
#include <stdint.h>

#define CPU_SAMPLES 32u

extern void monovita_logf(const char *format, ...);

typedef struct {
    uint64_t before_us, after_us, mixer_clocks;
    SceKernelSystemInfo system;
    int system_result, thread_result;
    unsigned first_frame;
} CpuSample;

static CpuSample samples[CPU_SAMPLES];
static unsigned sample_count, next_frame;

void game_cpu_sample(unsigned first_frame, unsigned rate)
{
    if (first_frame < next_frame || sample_count == CPU_SAMPLES)
        return;
    CpuSample *sample = &samples[sample_count++];
    sample->first_frame = first_frame;
    sample->system.size = sizeof(sample->system);
    SceKernelThreadInfo thread = {.size = sizeof(thread)};
    sample->before_us = sceKernelGetSystemTimeWide();
    sample->system_result = sceKernelGetSystemInfo(&sample->system);
    sample->thread_result = sceKernelGetThreadInfo(sceKernelGetThreadId(), &thread);
    sample->after_us = sceKernelGetSystemTimeWide();
    sample->mixer_clocks = thread.runClocks;
    next_frame = first_frame + rate;
}

void game_cpu_dump(void)
{
    for (unsigned i = 0; i < sample_count; ++i) {
        const CpuSample *sample = &samples[i];
        monovita_logf("GAME CPU index=%u frame=%u before_us=%llu after_us=%llu "
            "system_result=%08x thread_result=%08x active=%x mixer_clocks=%llu "
            "idle=%llu,%llu,%llu,%llu",
            i, sample->first_frame, (unsigned long long) sample->before_us,
            (unsigned long long) sample->after_us, sample->system_result,
            sample->thread_result, sample->system.activeCpuMask,
            (unsigned long long) sample->mixer_clocks,
            (unsigned long long) sample->system.cpuInfo[0].idleClock,
            (unsigned long long) sample->system.cpuInfo[1].idleClock,
            (unsigned long long) sample->system.cpuInfo[2].idleClock,
            (unsigned long long) sample->system.cpuInfo[3].idleClock);
    }
}
