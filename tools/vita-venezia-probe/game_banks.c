/* Optional link wrappers route the isolated game's audio to original banks. */
#include "../venezia-vorbis/bank_files.h"
#include "fmod_studio.h"
#include "mailbox_client.h"
#include "setups.h"
#include <SDL_events.h>
#include <vitasdk.h>
#include <stdio.h>
#include <string.h>
#ifdef VV_GAME_STREAM_TRACE
#include "game_stream_trace.h"
#endif

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define BANK_ROOT ROOT "virtual/original-banks/"

#ifdef VV_GAME_AUDIO_CAPTURE
void vnz_probe_game_audio_update(FMOD_STUDIO_SYSTEM *system);
void vnz_probe_game_audio_released(void);
#endif

extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_Initialize(
    FMOD_STUDIO_SYSTEM *, int, FMOD_STUDIO_INITFLAGS, FMOD_INITFLAGS, void *);
extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_Release(FMOD_STUDIO_SYSTEM *);
extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_Update(FMOD_STUDIO_SYSTEM *);
extern FMOD_RESULT __real_fmodreal_FMOD_Studio_System_LoadBankFile(
    FMOD_STUDIO_SYSTEM *, const char *, FMOD_STUDIO_LOAD_BANK_FLAGS, void **);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetLowLevelSystem(FMOD_STUDIO_SYSTEM *, void **);
extern FMOD_RESULT fmodreal_FMOD_System_SetFileSystem(
    FMOD_SYSTEM *, FMOD_FILE_OPENCALLBACK, FMOD_FILE_CLOSECALLBACK,
    FMOD_FILE_READCALLBACK, FMOD_FILE_SEEKCALLBACK, FMOD_FILE_ASYNCREADCALLBACK,
    FMOD_FILE_ASYNCCANCELCALLBACK, int);
extern FMOD_RESULT fmodreal_FMOD_System_GetAdvancedSettings(FMOD_SYSTEM *, FMOD_ADVANCEDSETTINGS *);
extern FMOD_RESULT fmodreal_FMOD_System_SetAdvancedSettings(FMOD_SYSTEM *, FMOD_ADVANCEDSETTINGS *);
extern FMOD_RESULT fmodreal_FMOD_System_GetSoftwareFormat(FMOD_SYSTEM *, int *, FMOD_SPEAKERMODE *, int *);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetAdvancedSettings(FMOD_STUDIO_SYSTEM *, FMOD_STUDIO_ADVANCEDSETTINGS *);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_SetAdvancedSettings(FMOD_STUDIO_SYSTEM *, FMOD_STUDIO_ADVANCEDSETTINGS *);
extern int __real_vnz_probe_mailbox_stop(void);

static const vv_probe_bank_path paths[] = {
    {BANK_ROOT "Master Bank.bank", 1, 0},
    {BANK_ROOT "Master Bank.strings.bank", 0, 0},
    {BANK_ROOT "music.bank", 1, 1},
    {BANK_ROOT "sfx.bank", 1, 0},
    {BANK_ROOT "ui.bank", 1, 0},
    {BANK_ROOT "dlc_music.bank", 1, 1},
    {BANK_ROOT "dlc_sfx.bank", 1, 0}
};

static FILE *log_file;
static vv_probe_bank_files *files;
static vv_vita_setups setups;
static FMOD_STUDIO_SYSTEM *owner;
static FMOD_STUDIO_SYSTEM *running_system;
static SceUInt64 next_poll;
static int quit_queued;

static void retain(const char *operation, int result)
{
    fprintf(log_file, "GAME BANKS RECOVERY REQUIRED operation=%s result=%d\n", operation, result);
    for (;;) {
        sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
        sceKernelDelayThread(1000000);
    }
}

static int execute(void *context, const void *request, size_t bytes,
                     int16_t *pcm, size_t capacity, vv_job_reply *reply)
{
    (void) context;
    return vnz_probe_mailbox_job(request, bytes, pcm, capacity, reply);
}

static FMOD_RESULT file_open(const char *name, unsigned *bytes, void **handle, void *user)
{
    (void) user;
#ifdef VV_GAME_STREAM_TRACE
    unsigned index = vnz_game_trace_begin(VV_GAME_TRACE_OPEN, NULL, 0);
    FMOD_RESULT result = vv_probe_bank_open(files, name, bytes, handle);
    vnz_game_trace_end(index, result, bytes ? *bytes : 0, handle ? *handle : NULL);
    return result;
#else
    return vv_probe_bank_open(files, name, bytes, handle);
#endif
}

static FMOD_RESULT file_close(void *handle, void *user)
{
    (void) user;
#ifdef VV_GAME_STREAM_TRACE
    unsigned index = vnz_game_trace_begin(VV_GAME_TRACE_CLOSE, handle, 0);
    FMOD_RESULT result = vv_probe_bank_close(handle);
    vnz_game_trace_end(index, result, 0, NULL);
    return result;
#else
    return vv_probe_bank_close(handle);
#endif
}

static FMOD_RESULT file_read(void *handle, void *output, unsigned requested,
                             unsigned *received, void *user)
{
    (void) user;
#ifdef VV_GAME_STREAM_TRACE
    unsigned index = vnz_game_trace_begin(VV_GAME_TRACE_READ, handle, requested);
    FMOD_RESULT result = vv_probe_bank_read(handle, output, requested, received);
    vnz_game_trace_end(index, result, received ? *received : 0, NULL);
    return result;
#else
    return vv_probe_bank_read(handle, output, requested, received);
#endif
}

static FMOD_RESULT file_seek(void *handle, unsigned position, void *user)
{
    (void) user;
#ifdef VV_GAME_STREAM_TRACE
    unsigned index = vnz_game_trace_begin(VV_GAME_TRACE_SEEK, handle, position);
    FMOD_RESULT result = vv_probe_bank_seek(handle, position);
    vnz_game_trace_end(index, result, 0, NULL);
    return result;
#else
    return vv_probe_bank_seek(handle, position);
#endif
}

static int prepare_setups(void)
{
    SceUID modules[128];
    SceSize count = sizeof(modules) / sizeof(modules[0]);
    if (sceKernelGetModuleList(0xff, modules, &count) < 0 || count > 128)
        return -1;
    for (SceSize i = 0; i < count; ++i) {
        SceKernelModuleInfo info = {.size = sizeof(info)};
        if (sceKernelGetModuleInfo(modules[i], &info) >= 0 &&
            !strcmp(info.module_name, "FMODStudio"))
            return vv_vita_setups_init(&setups, modules[i]);
    }
    return -1;
}

static FMOD_RESULT configure_stream_lead(FMOD_STUDIO_SYSTEM *system)
{
    FILE *config = fopen(ROOT "game-stream-lead-ms.txt", "r");
    if (!config)
        return FMOD_OK;
    unsigned milliseconds = 0;
    int parsed = fscanf(config, "%u", &milliseconds);
    fclose(config);
    if (parsed != 1 || milliseconds < 50 || milliseconds > 2000)
        return FMOD_ERR_INVALID_PARAM;

    void *core = NULL;
    int rate = 0, speakers = 0;
    FMOD_SPEAKERMODE mode;
    FMOD_STUDIO_ADVANCEDSETTINGS settings = {.cbsize = sizeof(settings)};
    FMOD_RESULT result = fmodreal_FMOD_Studio_System_GetLowLevelSystem(system, &core);
    if (!result)
        result = fmodreal_FMOD_System_GetSoftwareFormat(core, &rate, &mode, &speakers);
    if (!result)
        result = fmodreal_FMOD_Studio_System_GetAdvancedSettings(system, &settings);
    if (result)
        return result;
    if (rate < 8000 || rate > 48000)
        return FMOD_ERR_INVALID_PARAM;

    // FMOD measures this lead in mixer frames. Its game rate is not the probe rate.
    int before = settings.streamingscheduledelay;
    int frames = rate * milliseconds / 1000;
    settings.streamingscheduledelay = frames;
    result = fmodreal_FMOD_Studio_System_SetAdvancedSettings(system, &settings);
    if (!result)
        result = fmodreal_FMOD_Studio_System_GetAdvancedSettings(system, &settings);
    fprintf(log_file, "GAME BANKS SCHEDULE requested_ms=%u rate=%d before=%d applied=%d result=%d\n",
            milliseconds, rate, before, settings.streamingscheduledelay, result);
    if (!result && settings.streamingscheduledelay != frames)
        return FMOD_ERR_INVALID_PARAM;
    return result;
}

static FMOD_RESULT configure_decode_buffer(FMOD_STUDIO_SYSTEM *system, unsigned fallback)
{
    unsigned milliseconds = fallback;
    FILE *config = fopen(ROOT "game-decode-buffer-ms.txt", "r");
    if (config) {
        int parsed = fscanf(config, "%u", &milliseconds);
        fclose(config);
        if (parsed != 1 || milliseconds < 50 || milliseconds > 2000)
            return FMOD_ERR_INVALID_PARAM;
    }
    if (!milliseconds)
        return FMOD_OK;

    void *core = NULL;
    FMOD_ADVANCEDSETTINGS settings = {.cbSize = sizeof(settings)};
    FMOD_RESULT result = fmodreal_FMOD_Studio_System_GetLowLevelSystem(system, &core);
    if (!result)
        result = fmodreal_FMOD_System_GetAdvancedSettings(core, &settings);
    if (result)
        return result;

    // Decode buffering also controls the initial PCM read for each music layer.
    unsigned before = settings.defaultDecodeBufferSize;
    settings.defaultDecodeBufferSize = milliseconds;
    result = fmodreal_FMOD_System_SetAdvancedSettings(core, &settings);
    if (!result)
        result = fmodreal_FMOD_System_GetAdvancedSettings(core, &settings);
    fprintf(log_file, "GAME BANKS DECODE requested_ms=%u before=%u applied=%u result=%d\n",
            milliseconds, before, settings.defaultDecodeBufferSize, result);
    if (!result && settings.defaultDecodeBufferSize != milliseconds)
        return FMOD_ERR_INVALID_PARAM;
    return result;
}

FMOD_RESULT __wrap_fmodreal_FMOD_Studio_System_Initialize(
    FMOD_STUDIO_SYSTEM *system, int maxchannels, FMOD_STUDIO_INITFLAGS studio_flags,
    FMOD_INITFLAGS flags, void *driver_data)
{
    if (owner || files)
        return FMOD_ERR_INITIALIZED;
    if (!log_file) {
        log_file = fopen(ROOT "game-banks.log", "w");
        if (!log_file)
            return FMOD_ERR_FILE_BAD;
        setvbuf(log_file, NULL, _IONBF, 0);
    }
    unsigned enabled = 0;
    FILE *config = fopen(ROOT "game-banks-enable.txt", "r");
    int parsed = config ? fscanf(config, "%u", &enabled) : 0;
    if (config)
        fclose(config);
    if (parsed != 1 || enabled > 1)
        return FMOD_ERR_FILE_BAD;
    fprintf(log_file, "GAME BANKS START enabled=%u\n", enabled);
    FMOD_RESULT schedule = configure_stream_lead(system);
    if (!schedule)
        schedule = configure_decode_buffer(system, enabled ? 100 : 0);
    if (schedule) {
        fprintf(log_file, "GAME BANKS FAILED schedule_result=%d\n", schedule);
        return schedule;
    }
    if (!enabled) {
        FMOD_RESULT result = __real_fmodreal_FMOD_Studio_System_Initialize(
            system, maxchannels, studio_flags, flags, driver_data);
        if (!result)
            running_system = system;
        return result;
    }

    unsigned reserved = 0;
    config = fopen(ROOT "game-reserve-enable.txt", "r");
    parsed = config ? fscanf(config, "%u", &reserved) : 0;
    if (config)
        fclose(config);
    if (parsed != 1 || reserved != 1) {
        fprintf(log_file, "GAME BANKS FAILED missing_worker_reservation\n");
        return FMOD_ERR_INITIALIZATION;
    }

    void *core = NULL;
    FMOD_RESULT result = fmodreal_FMOD_Studio_System_GetLowLevelSystem(system, &core);
    if (result || !core || prepare_setups())
        return FMOD_ERR_INITIALIZATION;
    vv_fsb_layout_options options = {2048, 131072, 0, 0};
    files = vv_probe_bank_files_open(paths, sizeof(paths) / sizeof(paths[0]), &options,
                                      vv_vita_setups_lookup, &setups, execute, NULL);
    if (!files)
        return FMOD_ERR_FILE_BAD;
    result = fmodreal_FMOD_System_SetFileSystem(core, file_open, file_close,
                                               file_read, file_seek, NULL, NULL, 2048);
    if (result) {
        vv_probe_bank_files_close(files, log_file);
        files = NULL;
        return result;
    }
    /* The wrapper also handles failed initialization: release must join any
     * callbacks before the reservation wrapper closes the decoder worker. */
    owner = system;
    result = __real_fmodreal_FMOD_Studio_System_Initialize(
        system, maxchannels, studio_flags, flags, driver_data);
    if (!result)
        running_system = system;
    fprintf(log_file, "GAME BANKS READY result=%d setups=%u\n", result, setups.packet_count);
    return result;
}

FMOD_RESULT __wrap_fmodreal_FMOD_Studio_System_Update(FMOD_STUDIO_SYSTEM *system)
{
    FMOD_RESULT result = __real_fmodreal_FMOD_Studio_System_Update(system);
    SceUInt64 now = sceKernelGetProcessTimeWide();
    if (system != running_system || now < next_poll)
        return result;
    next_poll = now + 1000000;
    sceKernelPowerTick(SCE_KERNEL_POWER_TICK_DEFAULT);
#ifdef VV_GAME_AUDIO_CAPTURE
    vnz_probe_game_audio_update(system);
#endif
    if (quit_queued)
        return result;

    // Long debug routes need the same cooperative exit as the short fixture.
    // This private marker is read only by the isolated game probe.
    FILE *request = fopen(ROOT "game-banks-stop.txt", "r");
    if (!request)
        return result;
    char action[16] = {0};
    size_t bytes = fread(action, 1, sizeof(action) - 1, request);
    fclose(request);
    if (bytes != 5 || memcmp(action, "exit\n", 5))
        return result;
    SDL_Event event = {.type = SDL_QUIT};
    int queued = SDL_PushEvent(&event);
    fprintf(log_file, "GAME BANKS QUIT queued=%d\n", queued);
    quit_queued = queued == 1;
    return result;
}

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
    for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        const char *registered = strrchr(paths[i].path, '/') + 1;
        if (!strcmp(name, registered)) {
            FMOD_RESULT result = __real_fmodreal_FMOD_Studio_System_LoadBankFile(
                system, paths[i].path, flags, bank);
            fprintf(log_file, "GAME BANKS LOAD name=%s result=%d\n", name, result);
            return result;
        }
    }
    return FMOD_ERR_FILE_NOTFOUND;
}

FMOD_RESULT __wrap_fmodreal_FMOD_Studio_System_Release(FMOD_STUDIO_SYSTEM *system)
{
    FMOD_RESULT result = __real_fmodreal_FMOD_Studio_System_Release(system);
    if (!result && system == running_system) {
#ifdef VV_GAME_AUDIO_CAPTURE
        vnz_probe_game_audio_released();
#endif
#ifdef VV_GAME_STREAM_TRACE
        vnz_game_trace_close(log_file);
#endif
        running_system = NULL;
    }
    if (system == owner) {
        if (result)
            retain("FMOD release", result);
        result = vv_probe_bank_files_close(files, log_file);
        files = NULL;
        owner = NULL;
        if (result)
            retain("file cleanup", result);
        fprintf(log_file, "GAME BANKS CLOSED callbacks_joined=1\n");
    }
    return result;
}

int __wrap_vnz_probe_mailbox_stop(void)
{
    // Early managed failures can bypass Audio.Unload. Stop its readers first.
    if (owner)
        __wrap_fmodreal_FMOD_Studio_System_Release(owner);
    return __real_vnz_probe_mailbox_stop();
}
