/* Compare the final mixer bus with buffers crossing the SceAudio boundary.
 * Capture is bounded and memory-only. Shutdown joins FMOD before writing files
 * or removing the output hook. This is diagnostic code for the isolated app. */
#include "game_output_audit.h"
#ifdef VV_OUTPUT_AUDIT_HOST
#include "output_audit_host.h"
#else
#include <vitasdk.h>
#include <taihen.h>
#endif
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef VV_OUTPUT_ROOT
#define VV_OUTPUT_ROOT "ux0:data/Celeste/venezia-probe/"
#endif
#define MASTER_SECONDS 30u
#define OUTPUT_FRAMES (48000u * 32u)
#define BEFORE_FRAMES 8192u
#define OUTPUT_CALLS 4096u
#define MASTER_CALLS 2048u

extern void monovita_logf(const char *format, ...);
extern FMOD_RESULT fmodreal_FMOD_System_GetMasterChannelGroup(FMOD_SYSTEM *, void **);
extern FMOD_RESULT fmodreal_FMOD_System_CreateDSP(FMOD_SYSTEM *, FMOD_DSP_DESCRIPTION *, void **);
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_AddDSP(FMOD_CHANNELGROUP *, int, void *);
extern FMOD_RESULT fmodreal_FMOD_ChannelGroup_RemoveDSP(FMOD_CHANNELGROUP *, void *);
extern FMOD_RESULT fmodreal_FMOD_DSP_Release(FMOD_DSP *);

typedef struct {
    uint64_t begin_us, end_us;
    uint32_t first_frame, copied_frames;
    int32_t port, result, frames, rate, mode, queued_before, queued_after;
    uint32_t thread, changed;
} OutputRecord;

typedef struct {
    uint64_t time_us;
    uint32_t first_frame, frames;
} MasterRecord;

static struct {
    SceUID memory, hook;
    _Atomic(tai_hook_ref_t) reference;
    void *group, *dsp;
    int16_t *master, *before, *after;
    OutputRecord *output_records;
    MasterRecord *master_records;
    unsigned master_capacity, master_frames, output_frames;
    unsigned master_calls, output_calls;
    unsigned rate, memory_bytes;
    _Atomic unsigned armed, master_done, output_done, failures;
    atomic_flag output_busy;
} audit = {.memory = -1, .hook = -1, .output_busy = ATOMIC_FLAG_INIT};

static FMOD_RESULT capture_master(void *state, float *input, float *output,
                                  unsigned frames, int channels, int *out_channels)
{
    (void) state;
    if (channels < 1 || channels > 2 || *out_channels != channels) {
        atomic_fetch_add_explicit(&audit.failures, 1, memory_order_relaxed);
        return FMOD_ERR_DSP_DONTPROCESS;
    }
    if (output != input)
        memcpy(output, input, (size_t) frames * channels * sizeof(float));
    if (!atomic_load_explicit(&audit.armed, memory_order_acquire) ||
            audit.master_frames == audit.master_capacity)
        return FMOD_OK;
    if (audit.master_calls == MASTER_CALLS) {
        atomic_fetch_add_explicit(&audit.failures, 1, memory_order_relaxed);
        return FMOD_OK;
    }
    unsigned first = audit.master_frames;
    if (frames > audit.master_capacity - first)
        frames = audit.master_capacity - first;
    audit.master_records[audit.master_calls++] = (MasterRecord) {
        sceKernelGetSystemTimeWide(), first, frames
    };
    for (unsigned i = 0; i < frames * 2; ++i) {
        float sample = input[channels == 1 ? i / 2 : i] * 32768.0f;
        if (sample > 32767.0f)
            sample = 32767.0f;
        if (sample < -32768.0f)
            sample = -32768.0f;
        audit.master[first * 2 + i] = (int16_t) sample;
    }
    audit.master_frames += frames;
    if (audit.master_frames == audit.master_capacity)
        atomic_store_explicit(&audit.master_done, 1, memory_order_release);
    return FMOD_OK;
}

static int capture_output(int port, const void *buffer)
{
    tai_hook_ref_t reference = atomic_load_explicit(&audit.reference, memory_order_acquire);
    /* FMOD's import can call us before installation publishes its reference.
     * This application's separate SceAudio import is not the hooked import. */
    if (!reference)
        return sceAudioOutOutput(port, buffer);
    if (!atomic_load_explicit(&audit.armed, memory_order_acquire) || !buffer ||
            atomic_load_explicit(&audit.output_done, memory_order_acquire))
        return TAI_CONTINUE(int, reference, port, buffer);
    if (atomic_flag_test_and_set_explicit(&audit.output_busy, memory_order_acquire)) {
        atomic_fetch_add_explicit(&audit.failures, 1, memory_order_relaxed);
        return TAI_CONTINUE(int, reference, port, buffer);
    }
    if (audit.output_calls == OUTPUT_CALLS) {
        atomic_fetch_add_explicit(&audit.failures, 1, memory_order_relaxed);
        atomic_flag_clear_explicit(&audit.output_busy, memory_order_release);
        return TAI_CONTINUE(int, reference, port, buffer);
    }
    OutputRecord *record = &audit.output_records[audit.output_calls++];
    record->port = port;
    record->thread = sceKernelGetThreadId();
    record->frames = sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_LEN);
    record->rate = sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_FREQ);
    record->mode = sceAudioOutGetConfig(port, SCE_AUDIO_OUT_CONFIG_TYPE_MODE);
    record->queued_before = sceAudioOutGetRestSample(port);
    if (record->frames < 1 || record->frames > 8192 ||
            record->rate < 8000 || record->rate > 48000 ||
            record->mode != SCE_AUDIO_OUT_MODE_STEREO || record->queued_before < 0) {
        atomic_fetch_add_explicit(&audit.failures, 1, memory_order_relaxed);
    } else {
        record->first_frame = audit.output_frames;
        unsigned count = (unsigned) record->frames;
        if (count > OUTPUT_FRAMES - audit.output_frames)
            count = OUTPUT_FRAMES - audit.output_frames;
        record->copied_frames = count;
        memcpy(audit.before, buffer, (size_t) count * 4);
    }
    record->begin_us = sceKernelGetSystemTimeWide();
    int result = TAI_CONTINUE(int, reference, port, buffer);
    record->end_us = sceKernelGetSystemTimeWide();
    record->result = result;
    if (record->copied_frames) {
        size_t bytes = (size_t) record->copied_frames * 4;
        int16_t *before = audit.before;
        int16_t *after = audit.after + record->first_frame * 2;
        /* FMOD can change this buffer while the blocking call waits. Retain
         * both observations, as in the previously validated native probe. */
        memcpy(after, buffer, bytes);
        record->changed = memcmp(before, after, bytes) != 0;
        audit.output_frames += record->copied_frames;
    }
    record->queued_after = sceAudioOutGetRestSample(port);
    if (result < 0 || record->queued_after < 0)
        atomic_fetch_add_explicit(&audit.failures, 1, memory_order_relaxed);
    if (audit.output_frames == OUTPUT_FRAMES)
        atomic_store_explicit(&audit.output_done, 1, memory_order_release);
    atomic_flag_clear_explicit(&audit.output_busy, memory_order_release);
    return result;
}

int game_output_audit_start(FMOD_SYSTEM *core, int mixer_rate)
{
    if (audit.memory >= 0 || audit.hook >= 0 || mixer_rate < 8000 || mixer_rate > 48000)
        return -1;
    audit.rate = mixer_rate;
    audit.master_capacity = (unsigned) mixer_rate * MASTER_SECONDS;
    /* Retain all returned PCM; one scratch buffer detects in-call changes. */
    unsigned pcm_bytes = audit.master_capacity * 4 +
                         (OUTPUT_FRAMES + BEFORE_FRAMES) * 4;
    unsigned bytes = pcm_bytes + OUTPUT_CALLS * sizeof(OutputRecord) +
                     MASTER_CALLS * sizeof(MasterRecord);
    /* Keep test-only PCM storage out of the game's main-RAM budget. */
    audit.memory_bytes = (bytes + 1048575u) & ~1048575u;
    audit.memory = sceKernelAllocMemBlock("VvOutputAudit", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_RW,
                                        audit.memory_bytes, NULL);
    void *base = NULL;
    if (audit.memory < 0) {
        monovita_logf("GAME OUTPUT ERROR operation=allocate result=%08x bytes=%u",
                     audit.memory, audit.memory_bytes);
        return -1;
    }
    if (sceKernelGetMemBlockBase(audit.memory, &base) < 0 || !base) {
        if (sceKernelFreeMemBlock(audit.memory) >= 0)
            audit.memory = -1;
        return -1;
    }
    memset(base, 0, audit.memory_bytes);
    audit.master = base;
    audit.before = audit.master + audit.master_capacity * 2;
    audit.after = audit.before + BEFORE_FRAMES * 2;
    audit.output_records = (void *) (audit.after + OUTPUT_FRAMES * 2);
    audit.master_records = (void *) (audit.output_records + OUTPUT_CALLS);
    tai_hook_ref_t reference = 0;
    audit.hook = taiHookFunctionImport(&reference, "FMODStudio", 0x438bb957,
                                      0x02db3f5f, capture_output);
    if (audit.hook < 0)
        return -1;
    atomic_store_explicit(&audit.reference, reference, memory_order_release);
    FMOD_DSP_DESCRIPTION description = {0};
    description.pluginsdkversion = 110;
    memcpy(description.name, "Game output audit", sizeof("Game output audit"));
    description.version = 1;
    description.numinputbuffers = description.numoutputbuffers = 1;
    description.read = capture_master;
    if (fmodreal_FMOD_System_GetMasterChannelGroup(core, &audit.group) ||
            fmodreal_FMOD_System_CreateDSP(core, &description, &audit.dsp) ||
            fmodreal_FMOD_ChannelGroup_AddDSP(audit.group, FMOD_CHANNELCONTROL_DSP_HEAD, audit.dsp))
        return -1;
    atomic_store_explicit(&audit.armed, 1, memory_order_release);
    monovita_logf("GAME OUTPUT MODE return_only=1");
    monovita_logf("GAME OUTPUT START rate=%u master_frames=%u output_capacity=%u memory=%u pool=phycont-cached",
                 audit.rate, audit.master_capacity, OUTPUT_FRAMES, audit.memory_bytes);
    return 0;
}

/* The game thread must wait for the output tail before detaching or writing. */
int game_output_audit_ready(void)
{
    if (audit.memory < 0 || atomic_load_explicit(&audit.failures, memory_order_acquire))
        return -1;
    return atomic_load_explicit(&audit.master_done, memory_order_acquire) &&
           atomic_load_explicit(&audit.output_done, memory_order_acquire);
}

int game_output_audit_detach(void)
{
    if (!audit.dsp || !atomic_load_explicit(&audit.master_done, memory_order_acquire) ||
            !atomic_load_explicit(&audit.output_done, memory_order_acquire))
        return -1;
    atomic_store_explicit(&audit.armed, 0, memory_order_release);
    if (fmodreal_FMOD_ChannelGroup_RemoveDSP(audit.group, audit.dsp) ||
            fmodreal_FMOD_DSP_Release(audit.dsp))
        return -1;
    audit.dsp = NULL;
    return 0;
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

int game_output_audit_finish(void)
{
    /* Called after System_Release has joined the mixer and output threads. */
    if (audit.memory < 0)
        return 0;
    if (!audit.master)
        return -1;
    tai_hook_ref_t reference = atomic_load_explicit(&audit.reference, memory_order_acquire);
    if (audit.hook >= 0 && taiHookRelease(audit.hook, reference))
        return -1;
    audit.hook = -1;
    int failed = audit.dsp || atomic_load_explicit(&audit.failures, memory_order_relaxed) ||
                 !atomic_load_explicit(&audit.master_done, memory_order_acquire) ||
                 !atomic_load_explicit(&audit.output_done, memory_order_acquire);
    if (write_file(VV_OUTPUT_ROOT "game-master.pcm", audit.master, audit.master_frames * 4) ||
            write_file(VV_OUTPUT_ROOT "game-output-after.pcm", audit.after, audit.output_frames * 4) ||
            write_file(VV_OUTPUT_ROOT "game-output-records.bin", audit.output_records,
                       audit.output_calls * sizeof(OutputRecord)) ||
            write_file(VV_OUTPUT_ROOT "game-master-records.bin", audit.master_records,
                       audit.master_calls * sizeof(MasterRecord)))
        failed = 1;
    monovita_logf("GAME OUTPUT CLOSED rate=%u master_frames=%u master_calls=%u "
                 "output_frames=%u output_calls=%u stride=%u failures=%u detached=%d",
                 audit.rate, audit.master_frames, audit.master_calls, audit.output_frames,
                 audit.output_calls, (unsigned) sizeof(OutputRecord),
                 atomic_load_explicit(&audit.failures, memory_order_relaxed), audit.dsp == NULL);
    if (sceKernelFreeMemBlock(audit.memory) < 0)
        return -1;
    memset(&audit, 0, sizeof(audit));
    audit.memory = audit.hook = -1;
    atomic_flag_clear_explicit(&audit.output_busy, memory_order_relaxed);
    return failed ? -1 : 0;
}
