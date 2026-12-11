/* Validate the user/kernel mailbox before involving FMOD callback threads. */
#include <vitasdk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "mailbox_client.h"
#include "../venezia-vorbis/bounded_fixture.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 12 * 1024 * 1024;

static unsigned batch_times[16384];

static int compare_time(const void *left, const void *right)
{
    unsigned a = *(const unsigned *) left, b = *(const unsigned *) right;
    return (a > b) - (a < b);
}

static int run_pass(FILE *log)
{
    int result = 1, started = 0;
    unsigned char *fixture = NULL;
    vv_bounded_fixture *streams[VV_JOB_STREAMS] = {0};
    FILE *pcm = NULL;
    FILE *file = fopen(ROOT "decoder.vvp", "rb");
    struct stat info;
    if (!file || fstat(fileno(file), &info) || info.st_size < 42 || info.st_size > 0x800000) {
        if (file)
            fclose(file);
        goto finished;
    }
    fixture = malloc((size_t) info.st_size);
    if (!fixture) {
        fclose(file);
        goto finished;
    }
    unsigned bytes = fread(fixture, 1, (size_t) info.st_size, file);
    int extra = fgetc(file);
    fclose(file);
    if (bytes != (unsigned) info.st_size || extra != EOF || memcmp(fixture, "VVP1", 4))
        goto finished;
    unsigned frames = fixture[4] | (unsigned) fixture[5] << 8 |
                      (unsigned) fixture[6] << 16 | (unsigned) fixture[7] << 24;
    unsigned channels = fixture[23];
    unsigned rate = fixture[24] | (unsigned) fixture[25] << 8 |
                    (unsigned) fixture[26] << 16 | (unsigned) fixture[27] << 24;
    if (channels < 1 || channels > 2 || !frames || frames > 48000 * 300)
        goto finished;
    unsigned voices = 1;
    file = fopen(ROOT "mailbox-voices.txt", "r");
    if (file) {
        int parsed = fscanf(file, "%u", &voices);
        fclose(file);
        if (parsed != 1 || !voices || voices > VV_JOB_STREAMS || !rate)
            goto finished;
    }
    unsigned tick_all = 0;
    file = fopen(ROOT "mailbox-power-tick.txt", "r");
    if (file) {
        int parsed = fscanf(file, "%u", &tick_all);
        fclose(file);
        if (parsed != 1 || tick_all > 1)
            goto finished;
    }
    fprintf(log, "mailbox tick_all=%u\n", tick_all);
    if (tick_all && sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT) < 0)
        goto finished;
    if (vnz_probe_mailbox_start(log))
        goto finished;
    started = 1;
    SceInt64 open_started = sceKernelGetSystemTimeWide();
    for (unsigned voice = 0; voice < voices; ++voice) {
        streams[voice] = vv_bounded_fixture_open(fixture, bytes, frames, channels, vnz_probe_mailbox_job);
        if (!streams[voice])
            goto finished;
    }
    unsigned open_us = (unsigned) (sceKernelGetSystemTimeWide() - open_started);
    pcm = fopen(ROOT "decoded.pcm", "wb");
    if (!pcm)
        goto finished;
    unsigned hash = 2166136261u, total = frames * channels * 2;
    unsigned batches = 0, late = 0;
    uint64_t decode_us = 0;
    SceInt64 next_tick = sceKernelGetSystemTimeWide() + 1000000;
    for (unsigned offset = 0; offset < total;) {
        const unsigned char *data[VV_JOB_STREAMS];
        unsigned available[VV_JOB_STREAMS];
        if (batches >= sizeof(batch_times) / sizeof(batch_times[0]))
            goto finished;
        /* Keep benchmark idle timers separate from the timed decode window. */
        if (tick_all && sceKernelGetSystemTimeWide() >= next_tick) {
            if (sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT) < 0)
                goto finished;
            next_tick = sceKernelGetSystemTimeWide() + 1000000;
        }
        SceInt64 batch_started = sceKernelGetSystemTimeWide();
        for (unsigned voice = 0; voice < voices; ++voice) {
            if (vv_bounded_fixture_window(streams[voice], offset, &data[voice], &available[voice]) ||
                !available[voice] || available[voice] > total - offset)
                goto finished;
        }
        unsigned elapsed = (unsigned) (sceKernelGetSystemTimeWide() - batch_started);
        batch_times[batches++] = elapsed;
        decode_us += elapsed;
        if ((uint64_t) elapsed * rate > (uint64_t) (available[0] / (channels * 2)) * 1000000)
            ++late;
        /* Disk output, hashes and cross-voice comparison stay outside timing. */
        for (unsigned voice = 1; voice < voices; ++voice) {
            if (available[voice] != available[0] || memcmp(data[voice], data[0], available[0]))
                goto finished;
        }
        if (fwrite(data[0], 1, available[0], pcm) != available[0])
            goto finished;
        for (unsigned i = 0; i < available[0]; ++i)
            hash = (hash ^ data[0][i]) * 16777619u;
        offset += available[0];
    }
    fprintf(log, "MAILBOX PCM PASSED frames=%u channels=%u bytes=%u pcm_fnv=%08x\n",
            frames, channels, total, hash);
    qsort(batch_times, batches, sizeof(batch_times[0]), compare_time);
    fprintf(log, "MAILBOX VOICES PASSED voices=%u batches=%u open_us=%u decode_us=%llu "
                 "batch_p50_us=%u batch_p95_us=%u batch_max_us=%u late=%u\n",
            voices, batches, open_us, (unsigned long long) decode_us,
            batch_times[batches / 2], batch_times[(batches - 1) * 95 / 100],
            batch_times[batches - 1], late);
    file = fopen(ROOT "mailbox-idle.txt", "r");
    if (file) {
        unsigned seconds = 0;
        int parsed = fscanf(file, "%u", &seconds);
        fclose(file);
        if (parsed != 1 || seconds > 60)
            goto finished;
        fprintf(log, "mailbox idle seconds=%u\n", seconds);
        for (unsigned second = 0; second < seconds; ++second) {
            if (tick_all && sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT) < 0)
                goto finished;
            if (sceKernelDelayThread(1000000) < 0)
                goto finished;
        }
    }
    result = 0;
finished:
    if (pcm && fclose(pcm))
        result = 1;
    for (unsigned voice = 0; voice < VV_JOB_STREAMS; ++voice) {
        if (vv_bounded_fixture_close(streams[voice]))
            result = 1;
    }
    if (started && vnz_probe_mailbox_stop())
        result = 1;
    free(fixture);
    return result;
}

int main(void)
{
    FILE *log = fopen(ROOT "probe.log", "w");
    if (!log)
        return 1;
    setvbuf(log, NULL, _IONBF, 0);
    unsigned sessions = 1;
    FILE *file = fopen(ROOT "mailbox-sessions.txt", "r");
    if (file) {
        int parsed = fscanf(file, "%u", &sessions);
        fclose(file);
        if (parsed != 1 || !sessions || sessions > 8) {
            fclose(log);
            return 1;
        }
    }
    int result = 0;
    for (unsigned pass = 0; pass < sessions; ++pass) {
        fprintf(log, "SESSION BEGIN pass=%u\n", pass + 1);
        result = run_pass(log);
        fprintf(log, "SESSION END pass=%u result=%d\n", pass + 1, result);
        if (result)
            break;
    }
    fprintf(log, "PROBE FINISHED result=%d\n", result);
    fclose(log);
    return result;
}
