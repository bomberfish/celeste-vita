/* Exercise the real startup wrapper with an in-memory installation stamp. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

static const char *installation;
static int worker_opens, worker_closes, fmod_closes, sdl_calls, kernel_exits;
static int fail_worker, fail_sdl;
static jmp_buf fatal_exit;

static FILE *test_fopen(const char *path, const char *mode)
{
    (void) mode;
    if (strstr(path, "/complete")) {
        if (!installation)
            return NULL;
        FILE *file = tmpfile();
        assert(file);
        assert(fwrite(installation, 1, strlen(installation), file) == strlen(installation));
        rewind(file);
        return file;
    }
    return tmpfile();
}

#define fopen test_fopen
#include "../lifecycle.c"
#undef fopen

int __real_SDL_Init(uint32_t flags)
{
    assert(flags == 7);
    ++sdl_calls;
    return fail_sdl;
}

int __real_sceKernelExitProcess(int status)
{
    ++kernel_exits;
    if (fail_worker) {
        assert(status == 1);
        longjmp(fatal_exit, 1);
    }
    return status;
}

int cv_audio_worker_start(FILE *log)
{
    assert(log);
    ++worker_opens;
    return fail_worker;
}

int cv_audio_worker_stop(void)
{
    assert(fmod_closes == worker_closes + 1);
    ++worker_closes;
    return 0;
}

void cv_audio_shutdown(void) { ++fmod_closes; }
int sceKernelDelayThread(unsigned delay) { (void) delay; return 0; }
int sceKernelGetFreeMemorySize(SceKernelFreeMemorySizeInfo *memory)
{
    memory->size_user = 32 * 1024 * 1024;
    memory->size_cdram = (started ? 12 : 16) * 1024 * 1024;
    return 0;
}

static void reset(const char *stamp)
{
    if (log_file)
        fclose(log_file);
    log_file = NULL;
    checked = original_banks = started = initialized = 0;
    worker_opens = worker_closes = fmod_closes = sdl_calls = kernel_exits = 0;
    fail_worker = fail_sdl = 0;
    installation = stamp;
}

int main(void)
{
    const char *legacy[] = {NULL, "CVSETUP1\n", "", "CVVNZ", "CVVNZ001\nextra"};
    for (unsigned i = 0; i < sizeof(legacy) / sizeof(legacy[0]); ++i) {
        reset(legacy[i]);
        assert(__wrap_SDL_Init(7) == 0);
        assert(sdl_calls == 1 && worker_opens == 0);
        assert(__wrap_sceKernelExitProcess(0) == 0);
        assert(worker_closes == 0 && fmod_closes == 0 && kernel_exits == 1);
    }

    reset("CVVNZ001\n");
    assert(__wrap_SDL_Init(7) == 0);
    assert(__wrap_SDL_Init(7) == 0);
    assert(worker_opens == 1 && sdl_calls == 2);
    assert(__wrap_sceKernelExitProcess(0) == 0);
    close_audio();
    assert(worker_closes == 1 && fmod_closes == 1);

    reset("CVVNZ001\n");
    fail_sdl = -1;
    assert(__wrap_SDL_Init(7) == -1);
    assert(worker_closes == 1 && fmod_closes == 1 && !started);

    reset("CVVNZ001\n");
    fail_worker = -1;
    if (!setjmp(fatal_exit)) {
        __wrap_SDL_Init(7);
        assert(!"ambiguous startup must terminate the process");
    }
    assert(kernel_exits == 1 && worker_closes == 0 && fmod_closes == 0);
    reset(NULL);
    puts("Lifecycle: legacy bypass, one reservation, ordered shutdown and failed startup passed");
    return 0;
}
