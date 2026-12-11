/* Isolated launcher experiment: reserve decoder memory before SDL/GXM starts.
 * Game audio keeps its existing banks and FMOD callbacks. */
#include "mailbox_client.h"
#include <vitasdk.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"

extern int __real_SDL_Init(uint32_t flags);
extern int __real_sceKernelExitProcess(int status);

static FILE *log_file;
static int started, initialized;

static void record_memory(const char *phase)
{
    SceKernelFreeMemorySizeInfo memory = {.size = sizeof(memory)};
    int result = sceKernelGetFreeMemorySize(&memory);
    fprintf(log_file, "GAME RESERVE MEMORY phase=%s result=%08x user=%u cdram=%u\n",
            phase, result, memory.size_user, memory.size_cdram);
}

static void close_probe(void)
{
    if (!log_file)
        return;
    if (started) {
        vnz_probe_mailbox_stop();
        started = 0;
        record_memory("closed");
    }
    fprintf(log_file, "GAME RESERVE CLOSED\n");
    fclose(log_file);
    log_file = NULL;
}

int __wrap_SDL_Init(uint32_t flags)
{
    if (!initialized) {
        initialized = 1;
        log_file = fopen(ROOT "game-reserve.log", "w");
        if (!log_file)
            return -1;
        setvbuf(log_file, NULL, _IONBF, 0);
        FILE *config = fopen(ROOT "game-reserve-enable.txt", "r");
        unsigned enabled = 0;
        int parsed = config ? fscanf(config, "%u", &enabled) : 0;
        if (config)
            fclose(config);
        if (parsed != 1 || enabled > 1) {
            fprintf(log_file, "GAME RESERVE FAILED configuration\n");
            close_probe();
            return -1;
        }
        fprintf(log_file, "GAME RESERVE START enabled=%u\n", enabled);
        record_memory("before");
        if (enabled) {
            if (vnz_probe_mailbox_start(log_file)) {
                close_probe();
                return -1;
            }
            started = 1;
            record_memory("reserved");
        }
        if (atexit(close_probe)) {
            close_probe();
            return -1;
        }
    }
    int result = __real_SDL_Init(flags);
    if (log_file) {
        record_memory("SDL");
        fprintf(log_file, "GAME RESERVE SDL result=%d\n", result);
    }
    if (result)
        close_probe();
    return result;
}

int __wrap_sceKernelExitProcess(int status)
{
    // Normal shutdown stops FMOD first; early launcher failures precede game
    // audio. Forced closure uses the worker's independent owner callback.
    if (log_file)
        fprintf(log_file, "GAME RESERVE EXIT status=%d\n", status);
    close_probe();
    return __real_sceKernelExitProcess(status);
}
