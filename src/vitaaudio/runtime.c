#include "codec_timing.h"
/* Original-bank FMOD integration. Preserve the validated scheduling and buffers. */
#include "fmod_studio.h"
#include "audio.h"
#include "codec_files.h"
#include <vitasdk.h>
#include <stdio.h>
#include <string.h>

#include "paths.h"

extern FMOD_RESULT __real_fmodreal_FMOD_Memory_Initialize(
    void *, int, FMOD_MEMORY_ALLOC_CALLBACK, FMOD_MEMORY_REALLOC_CALLBACK,
    FMOD_MEMORY_FREE_CALLBACK, FMOD_MEMORY_TYPE);
extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_Initialize(
    FMOD_STUDIO_SYSTEM *, int, FMOD_STUDIO_INITFLAGS, FMOD_INITFLAGS, void *);
extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_Release(FMOD_STUDIO_SYSTEM *);
extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_Update(FMOD_STUDIO_SYSTEM *);
extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_LoadBankFile(
    FMOD_STUDIO_SYSTEM *, const char *, FMOD_STUDIO_LOAD_BANK_FLAGS, void **);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetLowLevelSystem(FMOD_STUDIO_SYSTEM *, void **);
extern FMOD_RESULT fmodreal_FMOD_System_SetStreamBufferSize(FMOD_SYSTEM *, unsigned, FMOD_TIMEUNIT);
extern FMOD_RESULT fmodreal_FMOD_System_GetStreamBufferSize(FMOD_SYSTEM *, unsigned *, FMOD_TIMEUNIT *);

void codec_observer_pool(void *base, size_t bytes);
void codec_observer_borrow_worker(int borrowed);
int codec_observer_start(SceUID module, int enabled, unsigned selected, FILE *log);
int codec_observer_finish(FILE *log);
#ifdef CV_AUDIO_CAPTURE
void vnz_probe_game_audio_update(FMOD_STUDIO_SYSTEM *system);
void vnz_probe_game_audio_released(void);
void cv_audio_test_update(FMOD_STUDIO_SYSTEM *system, FILE *log);
#endif

static FILE *log_file;
static FMOD_STUDIO_SYSTEM *owner, *running_system;
static unsigned mode = 3;
static int pool_ready, adapter_ready, files_ready;

static const char *bank_names[] = {
    "Master Bank.bank", "Master Bank.strings.bank", "music.bank", "sfx.bank",
    "ui.bank", "dlc_music.bank", "dlc_sfx.bank"
};

static SceUID find_fmod(void)
{
    SceUID modules[128];
    SceSize count = sizeof(modules) / sizeof(modules[0]);
    if (sceKernelGetModuleList(0xff, modules, &count) < 0 || count > 128)
        return -1;
    for (SceSize i = 0; i < count; ++i) {
        SceKernelModuleInfo info = {.size = sizeof(info)};
        if (sceKernelGetModuleInfo(modules[i], &info) >= 0 &&
            !strcmp(info.module_name, "FMODStudio"))
            return modules[i];
    }
    return -1;
}

FMOD_RESULT __wrap_fmodreal_FMOD_Memory_Initialize(
    void *pool, int bytes, FMOD_MEMORY_ALLOC_CALLBACK alloc,
    FMOD_MEMORY_REALLOC_CALLBACK realloc, FMOD_MEMORY_FREE_CALLBACK free,
    FMOD_MEMORY_TYPE types)
{
    FMOD_RESULT result = __real_fmodreal_FMOD_Memory_Initialize(
        pool, bytes, alloc, realloc, free, types);
    if (!result) {
        pool_ready = pool && bytes > 0;
        codec_observer_pool(pool, pool_ready ? (size_t) bytes : 0);
    }
    return result;
}

/* Allow layered streams to fill before Studio starts their shared timeline. */
extern FMOD_RESULT fmodreal_FMOD_System_GetSoftwareFormat(
    FMOD_SYSTEM *, int *, FMOD_SPEAKERMODE *, int *);
extern FMOD_RESULT fmodreal_FMOD_System_GetAdvancedSettings(
    FMOD_SYSTEM *, FMOD_ADVANCEDSETTINGS *);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetAdvancedSettings(
    FMOD_STUDIO_SYSTEM *, FMOD_STUDIO_ADVANCEDSETTINGS *);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_SetAdvancedSettings(
    FMOD_STUDIO_SYSTEM *, FMOD_STUDIO_ADVANCEDSETTINGS *);


extern FMOD_RESULT fmodreal_FMOD_System_SetDSPBufferSize(FMOD_SYSTEM *, unsigned, int);
extern FMOD_RESULT fmodreal_FMOD_System_GetDSPBufferSize(FMOD_SYSTEM *, unsigned *, int *);

static FMOD_RESULT configure_output_buffers(FMOD_SYSTEM *core)
{
    unsigned before_frames = 0, frames = 0;
    int before_count = 0, count = 0;
    FMOD_RESULT result = fmodreal_FMOD_System_GetDSPBufferSize(
        core, &before_frames, &before_count);

    /* Extra output lead can absorb short stalls, at the cost of latency. */
    if (!result)
        result = fmodreal_FMOD_System_SetDSPBufferSize(core, 512, 8);
    if (!result)
        result = fmodreal_FMOD_System_GetDSPBufferSize(core, &frames, &count);
    fprintf(log_file, "GAME CODEC DSP before_frames=%u before_count=%d "
            "frames=%u count=%d result=%d\n", before_frames, before_count,
            frames, count, result);
    if (!result && (frames != 512 || count != 8))
        return FMOD_ERR_INVALID_PARAM;
    return result;
}

static FMOD_RESULT configure_stream_lead(FMOD_STUDIO_SYSTEM *system, FMOD_SYSTEM *core)
{
    int rate = 0, speakers = 0;
    FMOD_SPEAKERMODE speaker_mode;
    FMOD_ADVANCEDSETTINGS low = {.cbSize = sizeof(low)};
    FMOD_STUDIO_ADVANCEDSETTINGS settings = {.cbsize = sizeof(settings)};
    FMOD_RESULT result = fmodreal_FMOD_System_GetSoftwareFormat(
        core, &rate, &speaker_mode, &speakers);
    if (!result)
        result = fmodreal_FMOD_System_GetAdvancedSettings(core, &low);
    if (!result)
        result = fmodreal_FMOD_Studio_System_GetAdvancedSettings(system, &settings);
    if (result)
        return result;
    if (rate < 8000 || rate > 48000)
        return FMOD_ERR_INVALID_PARAM;

    int before = settings.streamingscheduledelay;
    /* This field uses mixer frames. Keep decoder and output buffers unchanged. */
    settings.streamingscheduledelay = rate * 2;
    result = fmodreal_FMOD_Studio_System_SetAdvancedSettings(system, &settings);
    if (!result)
        result = fmodreal_FMOD_Studio_System_GetAdvancedSettings(system, &settings);
    fprintf(log_file, "GAME CODEC SCHEDULE requested_ms=2000 rate=%d before=%d "
            "applied=%d decode_ms=%u result=%d\n", rate, before,
            settings.streamingscheduledelay, low.defaultDecodeBufferSize, result);
    if (!result && settings.streamingscheduledelay != rate * 2)
        return FMOD_ERR_INVALID_PARAM;
    return result;
}

FMOD_RESULT __wrap_fmodreal_FMOD_Studio_System_Initialize(
    FMOD_STUDIO_SYSTEM *system, int channels, FMOD_STUDIO_INITFLAGS studio_flags,
    FMOD_INITFLAGS flags, void *driver_data)
{
    if (!cv_audio_uses_original_banks())
        return __real_fmodreal_FMOD_Studio_System_Initialize(
            system, channels, studio_flags, flags, driver_data);
    if (owner || adapter_ready)
        return FMOD_ERR_INITIALIZED;
    log_file = fopen(CV_AUDIO_LOG_PATH, "w");
    if (!log_file)
        return FMOD_ERR_FILE_BAD;
    setvbuf(log_file, NULL, _IOLBF, 4096);
    codec_timing_reset();
    fprintf(log_file, "GAME CODEC START mode=%u pool_ready=%d\n", mode, pool_ready);
    void *core = NULL;
    FMOD_RESULT result = fmodreal_FMOD_Studio_System_GetLowLevelSystem(system, &core);
    if (!result)
        result = configure_output_buffers(core);
    if (!result)
        result = configure_stream_lead(system, core);
    if (!result) {
        result = codec_files_start(core);
        files_ready = !result;
    }
    if (!result)
        result = fmodreal_FMOD_System_SetStreamBufferSize(core, 32768, FMOD_TIMEUNIT_RAWBYTES);
    unsigned buffer = 0;
    FMOD_TIMEUNIT unit = 0;
    if (!result)
        result = fmodreal_FMOD_System_GetStreamBufferSize(core, &buffer, &unit);
    fprintf(log_file, "GAME CODEC FILEBUFFER bytes=%u unit=%u result=%d\n", buffer, unit, result);
    if (result || buffer != 32768 || unit != FMOD_TIMEUNIT_RAWBYTES)
        cv_audio_abort("FMOD buffer configuration", result);

    if (!pool_ready)
        cv_audio_abort("FMOD audio pool", -1);
    /* SDL initialization reserved the worker before any GPU allocations. */
    codec_observer_borrow_worker(1);
    SceUID module = find_fmod();
    if (module < 0 || codec_observer_start(module, mode, 0, log_file))
        cv_audio_abort("FMOD decoder installation", -1);
    adapter_ready = 1;
    /* Even failed initialization can leave callbacks that release must join. */
    owner = system;
    result = __real_fmodreal_FMOD_Studio_System_Initialize(
        system, channels, studio_flags, flags, driver_data);
    if (!result)
        running_system = system;
    fprintf(log_file, "GAME CODEC READY mode=%u result=%d\n", mode, result);
    return result;
}

#ifdef CV_VENEZIA_TEST_APP
FMOD_RESULT __wrap_fmodreal_FMOD_Studio_System_LoadBankFile(
    FMOD_STUDIO_SYSTEM *system, const char *filename,
    FMOD_STUDIO_LOAD_BANK_FLAGS flags, void **bank)
{
    if (system != owner)
        return __real_fmodreal_FMOD_Studio_System_LoadBankFile(system, filename, flags, bank);
    if (!filename)
        return FMOD_ERR_INVALID_PARAM;
    const char *name = strrchr(filename, '/');
    name = name ? name + 1 : filename;
    for (unsigned i = 0; i < sizeof(bank_names) / sizeof(bank_names[0]); ++i) {
        if (!strcmp(name, bank_names[i])) {
            char path[192];
            int length = snprintf(path, sizeof(path), "%s%s", CV_AUDIO_TEST_BANK_ROOT, name);
            if (length < 0 || (unsigned) length >= sizeof(path))
                return FMOD_ERR_INVALID_PARAM;
            FMOD_RESULT result = __real_fmodreal_FMOD_Studio_System_LoadBankFile(
                system, path, flags, bank);
            fprintf(log_file, "GAME CODEC LOAD name=%s result=%d\n", name, result);
            return result;
        }
    }
    return FMOD_ERR_FILE_NOTFOUND;
}

#endif

#ifdef CV_AUDIO_CAPTURE
FMOD_RESULT __wrap_fmodreal_FMOD_Studio_System_Update(FMOD_STUDIO_SYSTEM *system)
{
    FMOD_RESULT result = __real_fmodreal_FMOD_Studio_System_Update(system);
    if (system == running_system)
        cv_audio_test_update(system, log_file);
    return result;
}
#endif

FMOD_RESULT __wrap_fmodreal_FMOD_Studio_System_Release(FMOD_STUDIO_SYSTEM *system)
{
    FMOD_RESULT result = __real_fmodreal_FMOD_Studio_System_Release(system);
    if (system != owner)
        return result;
    if (result)
        cv_audio_abort("FMOD release", result);
    running_system = NULL;
#ifdef CV_AUDIO_CAPTURE
    vnz_probe_game_audio_released();
#endif
    int decoder_result = adapter_ready ? codec_observer_finish(log_file) : 0;
    int file_result = files_ready ? codec_files_finish(log_file) : 0;
    files_ready = 0;
    codec_timing_dump(log_file);
    if (decoder_result || file_result)
        cv_audio_abort(decoder_result ? "decoder cleanup" : "file cleanup", -1);
    adapter_ready = 0;
    owner = NULL;
    fprintf(log_file, "GAME CODEC CLOSED callbacks_joined=1\n");
    fclose(log_file);
    log_file = NULL;
    return result;
}

void cv_audio_shutdown(void)
{
    /* Managed startup failures may bypass Audio.Unload. Join FMOD first. */
    if (owner)
        __wrap_fmodreal_FMOD_Studio_System_Release(owner);
}
