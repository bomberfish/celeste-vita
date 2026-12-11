/* Decode a known fixture beside the real game without replacing its audio.
 * The host starts replay only after the copied debug session has settled. */
#include "game_replay.h"
#include "mailbox_client.h"
#include "../venezia-vorbis/bounded_fixture.h"
#include <vitasdk.h>
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define MAX_COPIES 4u
#define MAX_PASSES 8u

static SceUID replay_thread = -1;
static unsigned stop_requested;

static unsigned read32(const unsigned char *data)
{
    return data[0] | (unsigned) data[1] << 8 |
           (unsigned) data[2] << 16 | (unsigned) data[3] << 24;
}

static int execute_job(const void *request, size_t bytes, int16_t *pcm,
                       size_t capacity, vv_job_reply *reply)
{
    int result = vnz_probe_mailbox_job(request, bytes, pcm, capacity, reply);
    return result ? result : reply->status;
}

static int cancelled(void)
{
    return __atomic_load_n(&stop_requested, __ATOMIC_ACQUIRE) != 0;
}

static int replay(unsigned argument_bytes, void *argument)
{
    (void) argument_bytes;
    (void) argument;
    FILE *log = fopen(ROOT "game-replay.log", "w");
    if (!log)
        return -1;
    setvbuf(log, NULL, _IONBF, 0);
    fprintf(log, "GAME REPLAY WAITING\n");

    // No decoder jobs run during startup. A missing trigger is cancellable.
    for (;;) {
        if (cancelled()) {
            fprintf(log, "GAME REPLAY CANCELLED before_start\n");
            fclose(log);
            return 0;
        }
        FILE *trigger = fopen(ROOT "game-replay-start.txt", "r");
        if (trigger) {
            fclose(trigger);
            break;
        }
        sceKernelDelayThread(100000);
    }

    int result = -1;
    unsigned char *fixture = NULL;
    FILE *input = fopen(ROOT "game-replay.vvp", "rb");
    FILE *output = NULL;
    vv_bounded_fixture *streams[MAX_COPIES] = {0};
    struct stat info;
    if (!input || fstat(fileno(input), &info) || info.st_size < 42 || info.st_size > 1024 * 1024)
        goto finished;
    unsigned bytes = (unsigned) info.st_size;
    fixture = malloc(bytes);
    if (!fixture || fread(fixture, bytes, 1, input) != 1 || memcmp(fixture, "VVP1", 4))
        goto finished;
    unsigned frames = read32(fixture + 4);
    unsigned channels = fixture[23];
    unsigned rate = read32(fixture + 24);
    if (!frames || frames > 48000 * 10 || channels < 1 || channels > 2 || rate < 8000 || rate > 48000)
        goto finished;
    fclose(input);
    input = NULL;
    output = fopen(ROOT "game-replay.pcm", "wb");
    if (!output)
        goto finished;

    unsigned total = frames * channels * 2;
    unsigned windows = 0, late = 0, maximum_us = 0;
    uint64_t decode_us = 0;
    fprintf(log, "GAME REPLAY START copies=%u passes=%u frames=%u channels=%u rate=%u\n",
            MAX_COPIES, MAX_PASSES, frames, channels, rate);
    for (unsigned pass = 0; pass < MAX_PASSES; ++pass) {
        for (unsigned copy = 0; copy < MAX_COPIES; ++copy) {
            streams[copy] = vv_bounded_fixture_open(fixture, bytes, frames, channels, execute_job);
            if (!streams[copy])
                goto finished;
        }
        unsigned hash = 2166136261u;
        for (unsigned offset = 0; offset < total;) {
            if (cancelled()) {
                fprintf(log, "GAME REPLAY CANCELLED pass=%u offset=%u\n", pass, offset);
                goto finished;
            }
            const unsigned char *data[MAX_COPIES];
            unsigned available[MAX_COPIES];
            uint64_t started = sceKernelGetSystemTimeWide();
            for (unsigned copy = 0; copy < MAX_COPIES; ++copy) {
                if (vv_bounded_fixture_window(streams[copy], offset, &data[copy], &available[copy]) ||
                        !available[copy] || available[copy] > total - offset)
                    goto finished;
            }
            unsigned elapsed = (unsigned) (sceKernelGetSystemTimeWide() - started);
            decode_us += elapsed;
            if (elapsed > maximum_us)
                maximum_us = elapsed;
            if ((uint64_t) elapsed * rate > (uint64_t) (available[0] / (channels * 2)) * 1000000)
                ++late;
            ++windows;

            // Comparison and diagnostic writes are outside the decode timer.
            for (unsigned copy = 1; copy < MAX_COPIES; ++copy) {
                if (available[copy] != available[0] || memcmp(data[0], data[copy], available[0]))
                    goto finished;
            }
            if (fwrite(data[0], available[0], 1, output) != 1)
                goto finished;
            for (unsigned i = 0; i < available[0]; ++i)
                hash = (hash ^ data[0][i]) * 16777619u;
            offset += available[0];
        }
        for (unsigned copy = 0; copy < MAX_COPIES; ++copy) {
            int closed = vv_bounded_fixture_close(streams[copy]);
            streams[copy] = NULL;
            if (closed)
                goto finished;
        }
        fprintf(log, "GAME REPLAY PASS index=%u bytes=%u pcm_fnv=%08x\n", pass, total, hash);
    }
    result = fclose(output);
    output = NULL;
    if (!result) {
        fprintf(log, "GAME REPLAY FINISHED windows=%u late=%u decode_us=%llu max_us=%u\n",
                windows, late, (unsigned long long) decode_us, maximum_us);
    }

finished:
    for (unsigned copy = 0; copy < MAX_COPIES; ++copy) {
        if (vv_bounded_fixture_close(streams[copy]))
            result = -1;
    }
    if (input)
        fclose(input);
    if (output && fclose(output))
        result = -1;
    free(fixture);
    fprintf(log, "GAME REPLAY CLOSED result=%d\n", result);
    if (!result) {
        // Let the game thread perform its normal save/audio/renderer shutdown.
        SDL_Event event = {.type = SDL_QUIT};
        int queued = SDL_PushEvent(&event);
        fprintf(log, "GAME REPLAY EXIT queued=%d\n", queued);
        if (queued != 1)
            result = -1;
    }
    fclose(log);
    return result;
}

int vv_probe_game_replay_start(void)
{
    if (replay_thread >= 0)
        return -1;
    __atomic_store_n(&stop_requested, 0, __ATOMIC_RELEASE);
    replay_thread = sceKernelCreateThread("VvGameReplay", replay, 0x10000100,
        128 * 1024, 0, 0, NULL);
    if (replay_thread < 0)
        return replay_thread;
    int result = sceKernelStartThread(replay_thread, 0, NULL);
    if (result) {
        sceKernelDeleteThread(replay_thread);
        replay_thread = -1;
    }
    return result;
}

int vv_probe_game_replay_stop(void)
{
    if (replay_thread < 0)
        return 0;
    __atomic_store_n(&stop_requested, 1, __ATOMIC_RELEASE);
    SceUInt timeout = 10000000;
    int status = 0;
    int result = sceKernelWaitThreadEnd(replay_thread, &status, &timeout);
    if (result)
        return result;
    result = sceKernelDeleteThread(replay_thread);
    if (!result)
        replay_thread = -1;
    return result ? result : status;
}
