#include "game_output_audit.h"
#include "game_cpu.h"
#include "codec_timing.h"
/* Isolated music-bus capture. The mixer only copies into preallocated memory;
 * the game thread writes evidence after all requested samples have arrived. */
#include "fmod_studio.h"
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ROOT "ux0:data/Celeste/venezia-probe/"
#define MAX_CALLBACKS 16384u

extern void monovita_logf(const char *format, ...);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetLowLevelSystem(FMOD_STUDIO_SYSTEM *, void **);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_GetBus(FMOD_STUDIO_SYSTEM *, const char *, void **);
extern FMOD_RESULT fmodreal_FMOD_Studio_System_FlushCommands(FMOD_STUDIO_SYSTEM *);
extern FMOD_RESULT fmodreal_FMOD_Studio_Bus_LockChannelGroup(FMOD_STUDIO_BUS *);
extern FMOD_RESULT fmodreal_FMOD_Studio_Bus_UnlockChannelGroup(FMOD_STUDIO_BUS *);
extern FMOD_RESULT fmodreal_FMOD_Studio_Bus_GetChannelGroup(FMOD_STUDIO_BUS *, void **);
extern FMOD_RESULT fmodreal_FMOD_System_GetSoftwareFormat(FMOD_SYSTEM *, int *, FMOD_SPEAKERMODE *, int *);
extern FMOD_RESULT fmodreal_FMOD_System_GetDSPBufferSize(FMOD_SYSTEM *, unsigned *, int *);
extern FMOD_RESULT fmodreal_FMOD_System_CreateDSP(FMOD_SYSTEM *, FMOD_DSP_DESCRIPTION *, void **);
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_AddDSP(FMOD_CHANNELGROUP *, int, void *);
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_RemoveDSP(FMOD_CHANNELGROUP *, void *);
extern FMOD_RESULT fmodreal_FMOD_DSP_Release(FMOD_DSP *);

typedef struct {
    uint64_t time_us;
    uint32_t first_frame, frames;
} AudioCallback;

static struct {
    void *bus, *group, *dsp;
    int16_t *pcm;
    AudioCallback *callbacks;
    unsigned capacity, calls;
    _Atomic unsigned frames, failed;
    int attempted, active, saved, rate;
    SceUID memory;
} capture = {.memory = -1};

static FMOD_RESULT capture_read(void *state, float *input, float *output,
                                unsigned frames, int channels, int *out_channels)
{
    (void) state;
    if (channels < 1 || channels > 2 || *out_channels != channels) {
        atomic_store_explicit(&capture.failed, 1, memory_order_release);
        return FMOD_ERR_DSP_DONTPROCESS;
    }
    memcpy(output, input, (size_t) frames * channels * sizeof(float));
    unsigned first = atomic_load_explicit(&capture.frames, memory_order_relaxed);
    if (first == capture.capacity || atomic_load_explicit(&capture.failed, memory_order_relaxed))
        return FMOD_OK;
    game_cpu_sample(first, capture.rate);
    if (!first)
        codec_timing_advance(CODEC_TIME_CAPTURE);
    if (capture.calls == MAX_CALLBACKS) {
        atomic_store_explicit(&capture.failed, 1, memory_order_release);
        return FMOD_OK;
    }
    if (frames > capture.capacity - first)
        frames = capture.capacity - first;
    capture.callbacks[capture.calls++] = (AudioCallback) {
        sceKernelGetSystemTimeWide(), first, frames
    };
    for (unsigned i = 0; i < frames * 2; ++i) {
        float sample = input[channels == 1 ? i / 2 : i] * 32768.0f;
        if (sample > 32767.0f)
            sample = 32767.0f;
        if (sample < -32768.0f)
            sample = -32768.0f;
        capture.pcm[first * 2 + i] = (int16_t) sample;
    }
    // Publishing the final frame also publishes every sample and timestamp.
    if (first + frames == capture.capacity)
        codec_timing_advance(CODEC_TIME_AFTER_CAPTURE);
    atomic_store_explicit(&capture.frames, first + frames, memory_order_release);
    return FMOD_OK;
}

static int write_file(const char *path, const void *data, size_t bytes)
{
    FILE *file = fopen(path, "wb");
    if (!file)
        return -1;
    int failed = fwrite(data, 1, bytes, file) != bytes;
    if (fclose(file))
        failed = 1;
    return failed ? -1 : 0;
}

static int check_fmod(const char *operation, FMOD_RESULT result)
{
    if (result)
        monovita_logf("GAME AUDIO ERROR operation=%s result=%d", operation, result);
    return result != FMOD_OK;
}

static int start_capture(FMOD_STUDIO_SYSTEM *system, unsigned seconds)
{
    void *core = NULL;
    FMOD_SPEAKERMODE mode;
    int speakers = 0, buffers = 0;
    unsigned block_frames = 0;
    if (check_fmod("get_core", fmodreal_FMOD_Studio_System_GetLowLevelSystem(system, &core)))
        return -1;
    if (check_fmod("get_bus", fmodreal_FMOD_Studio_System_GetBus(system, "bus:/music", &capture.bus)))
        return -1;
    // Studio creates bus groups lazily. Keep this one alive until capture ends.
    if (check_fmod("lock_group", fmodreal_FMOD_Studio_Bus_LockChannelGroup(capture.bus)))
        return -1;
    if (check_fmod("flush_commands", fmodreal_FMOD_Studio_System_FlushCommands(system)))
        return -1;
    if (check_fmod("get_group", fmodreal_FMOD_Studio_Bus_GetChannelGroup(capture.bus, &capture.group)))
        return -1;
    if (check_fmod("get_format", fmodreal_FMOD_System_GetSoftwareFormat(core, &capture.rate, &mode, &speakers)))
        return -1;
    if (check_fmod("get_buffer_size", fmodreal_FMOD_System_GetDSPBufferSize(core, &block_frames, &buffers)))
        return -1;
    monovita_logf("GAME AUDIO FORMAT rate=%d mode=%d speakers=%d block=%u buffers=%d",
                 capture.rate, mode, speakers, block_frames, buffers);
    if (capture.rate < 8000 || capture.rate > 48000 || !block_frames || buffers < 1)
        return -1;
    capture.capacity = seconds * (unsigned) capture.rate;
    /* The recorder must not consume the main-RAM headroom being measured.
     * Cached contiguous memory has its own budget and a 1 MiB allocation grain. */
    unsigned pcm_bytes = capture.capacity * 4;
    unsigned memory_bytes = (pcm_bytes + MAX_CALLBACKS * sizeof(*capture.callbacks) +
        1048575u) & ~1048575u;
    capture.memory = sceKernelAllocMemBlock("VvMusicCapture", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW,
        memory_bytes, NULL);
    void *base = NULL;
    int memory_result = capture.memory < 0 ? capture.memory : sceKernelGetMemBlockBase(capture.memory, &base);
    if (memory_result < 0 || !base) {
        monovita_logf("GAME AUDIO ERROR operation=allocate result=%08x bytes=%u", memory_result, memory_bytes);
        return -1;
    }
    capture.pcm = base;
    capture.callbacks = (void *) ((unsigned char *) base + pcm_bytes);
    if (game_output_audit_start(core, capture.rate)) {
        monovita_logf("GAME OUTPUT FAILED operation=start");
        return -1;
    }
    FMOD_DSP_DESCRIPTION description = {0};
    description.pluginsdkversion = 110;
    memcpy(description.name, "Game music capture", sizeof("Game music capture"));
    description.version = 1;
    description.numinputbuffers = description.numoutputbuffers = 1;
    description.read = capture_read;
    if (check_fmod("create_dsp", fmodreal_FMOD_System_CreateDSP(core, &description, &capture.dsp)))
        return -1;
    if (check_fmod("add_dsp", fmodreal_FMOD_ChannelGroup_AddDSP(capture.group, FMOD_CHANNELCONTROL_DSP_HEAD, capture.dsp)))
        return -1;
    capture.active = 1;
    monovita_logf("GAME AUDIO START seconds=%u rate=%d block=%u buffers=%d bytes=%u memory=%u pool=phycont-cached",
                 seconds, capture.rate, block_frames, buffers, pcm_bytes, memory_bytes);
    return 0;
}

void vnz_probe_game_audio_update(FMOD_STUDIO_SYSTEM *system)
{
    if (!capture.attempted) {
        FILE *config = fopen(ROOT "game-audio-seconds.txt", "r");
        if (!config)
            return;
        unsigned seconds = 0;
        int parsed = fscanf(config, "%u", &seconds);
        fclose(config);
        capture.attempted = 1;
        if (parsed != 1 || seconds < 5 || seconds > 30 || start_capture(system, seconds))
            monovita_logf("GAME AUDIO FAILED operation=start");
        return;
    }
    if (!capture.active || capture.saved)
        return;
    unsigned frames = atomic_load_explicit(&capture.frames, memory_order_acquire);
    if (atomic_load_explicit(&capture.failed, memory_order_acquire)) {
        monovita_logf("GAME AUDIO FAILED operation=capture frames=%u", frames);
        capture.saved = 1;
        return;
    }
    if (frames != capture.capacity)
        return;
    int output_ready = game_output_audit_ready();
    if (!output_ready)
        return;
    if (output_ready < 0) {
        monovita_logf("GAME OUTPUT FAILED operation=capture");
        capture.saved = 1;
        return;
    }
    capture.saved = 1;
    if (fmodreal_FMOD_ChannelGroup_RemoveDSP(capture.group, capture.dsp) ||
        fmodreal_FMOD_DSP_Release(capture.dsp)) {
        monovita_logf("GAME AUDIO FAILED operation=detach");
        return;
    }
    capture.active = 0;
    capture.dsp = NULL;
    if (check_fmod("unlock_group", fmodreal_FMOD_Studio_Bus_UnlockChannelGroup(capture.bus))) {
        monovita_logf("GAME AUDIO FAILED operation=unlock");
        return;
    }
    if (game_output_audit_detach()) {
        monovita_logf("GAME OUTPUT FAILED operation=detach");
        return;
    }
    game_cpu_dump();
    if (write_file(ROOT "game-audio.pcm", capture.pcm, (size_t) frames * 4) ||
        write_file(ROOT "game-audio-callbacks.bin", capture.callbacks,
                   capture.calls * sizeof(*capture.callbacks))) {
        monovita_logf("GAME AUDIO FAILED operation=write");
        return;
    }
    monovita_logf("GAME AUDIO SAVED rate=%d frames=%u calls=%u", capture.rate, frames, capture.calls);
}

void vnz_probe_game_audio_released(void)
{
    // Called only after Studio release has joined the mixer and file callbacks.
    if (game_output_audit_finish())
        monovita_logf("GAME OUTPUT FAILED operation=finish");
    if (capture.memory >= 0 && sceKernelFreeMemBlock(capture.memory) < 0) {
        monovita_logf("GAME AUDIO FAILED operation=free");
        return;
    }
    if (capture.attempted)
        monovita_logf("GAME AUDIO RELEASE memory_result=00000000");
    memset(&capture, 0, sizeof(capture));
    capture.memory = -1;
}
