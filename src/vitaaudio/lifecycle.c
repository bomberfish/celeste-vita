/* Reserve the media arena before SDL allocates graphics memory. */
#include "audio.h"
#include "paths.h"
#include "../common/audio_format.h"
#include <vitasdk.h>
#include <stdlib.h>
#include <string.h>

extern int __real_SDL_Init(uint32_t flags);
extern int __real_sceKernelExitProcess(int status);

static FILE *log_file;
static int checked, original_banks, started, initialized;

static void record_memory(const char *phase)
{
    SceKernelFreeMemorySizeInfo memory = {.size = sizeof(memory)};
    int result = sceKernelGetFreeMemorySize(&memory);
    fprintf(log_file, "GAME RESERVE MEMORY phase=%s result=%08x user=%u cdram=%u\n",
            phase, result, memory.size_user, memory.size_cdram);
}

int cv_audio_uses_original_banks(void)
{
    if (checked)
        return original_banks;
    checked = 1;
#ifdef CV_VENEZIA_TEST_APP
    original_banks = 1;
#else
    FILE *file = fopen("ux0:data/Celeste/.assetprep/complete", "rb");
    if (file) {
        char stamp[CV_SETUP_STAMP_BYTES];
        original_banks = fread(stamp, 1, sizeof(stamp), file) == sizeof(stamp) &&
            !memcmp(stamp, CV_SETUP_ORIGINAL, sizeof(stamp)) && fgetc(file) == EOF;
        fclose(file);
    }
#endif
    return original_banks;
}

void cv_audio_abort(const char *operation, int result)
{
    if (log_file) {
        fprintf(log_file, "AUDIO FATAL operation=%s result=%08x\n", operation, result);
        fflush(log_file);
    }
    fprintf(stderr, "Venezia audio failed during %s (0x%08x).\n", operation, result);
    /* Terminate all user threads together. Do not run heap destructors while
     * callbacks may still own memory; the kernel provider reclaims its lease. */
    __real_sceKernelExitProcess(1);
    for (;;)
        sceKernelDelayThread(1000000);
}

static void close_audio(void)
{
    if (!started)
        return;
    cv_audio_shutdown();
    if (cv_audio_worker_stop())
        cv_audio_abort("worker shutdown", -1);
    started = 0;
    if (log_file) {
        record_memory("closed");
        fputs("GAME RESERVE CLOSED\n", log_file);
        fclose(log_file);
        log_file = NULL;
    }
}

int __wrap_SDL_Init(uint32_t flags)
{
    if (!initialized && cv_audio_uses_original_banks()) {
        initialized = 1;
        log_file = fopen(CV_AUDIO_WORKER_LOG_PATH, "w");
        if (!log_file)
            return -1;
        setvbuf(log_file, NULL, _IOLBF, 4096);
        fputs("GAME RESERVE START enabled=1\n", log_file);
        record_memory("before");
        if (cv_audio_worker_start(log_file))
            cv_audio_abort("worker startup", -1);
        started = 1;
        record_memory("reserved");
        if (atexit(close_audio))
            cv_audio_abort("exit handler registration", -1);
    }
    int result = __real_SDL_Init(flags);
    if (log_file)
        fprintf(log_file, "GAME RESERVE SDL result=%d\n", result);
    if (result)
        close_audio();
    return result;
}

int __wrap_sceKernelExitProcess(int status)
{
    if (log_file)
        fprintf(log_file, "GAME RESERVE EXIT status=%d\n", status);
    close_audio();
    return __real_sceKernelExitProcess(status);
}
