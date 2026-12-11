/* Tests whether public codec registration reaches native FSB substreams.
 * The codec always declines input; installed banks and the engine stay intact. */
#include <vitasdk.h>
#include <stdio.h>
#include <string.h>
#include "fmod.h"
#include "fmod_studio.h"

#define ROOT "ux0:data/Celeste/venezia-probe/"
int _newlib_heap_size_user = 8 * 1024 * 1024;

/* 1.10's 48-byte descriptor layout is verified against RegisterCodec's field
 * copies in the user's release module. It has no leading API-version field. */
typedef struct {
    int subsounds;
    void *waveformat;
    void *plugin_data;
    void *file;
    unsigned size;
    FMOD_FILE_READCALLBACK read;
    FMOD_FILE_SEEKCALLBACK seek;
    void *metadata;
    int waveformat_version;
} CodecState;

typedef struct {
    const char *name;
    unsigned version;
    int stream;
    unsigned timeunits;
    int (*open)(CodecState *, unsigned, void *);
    int (*close)(CodecState *);
    int (*read)(CodecState *, void *, unsigned, unsigned *);
    void *length, *setposition, *position, *soundcreate, *waveformat;
} CodecDescription;

extern FMOD_RESULT FMOD_System_RegisterCodec(FMOD_SYSTEM *, const CodecDescription *,
                                            unsigned *, unsigned);
extern FMOD_RESULT FMOD_Channel_Stop(FMOD_CHANNEL *);

static volatile unsigned calls;
static unsigned prefixes[32], modes[32], lengths[32];

static int codec_open(CodecState *state, unsigned mode, void *extra)
{
    (void) extra;
    unsigned index = __sync_fetch_and_add(&calls, 1);
    unsigned prefix = 0, got = 0;
    if (state->read && state->seek) {
        state->read(state->file, &prefix, 4, &got, NULL);
        state->seek(state->file, 0, NULL);
    }
    if (index < 32) {
        prefixes[index] = prefix;
        modes[index] = mode;
        lengths[index] = state->size;
    }
    return FMOD_ERR_FORMAT;
}

static int codec_close(CodecState *state)
{
    (void) state;
    return FMOD_OK;
}

static int codec_read(CodecState *state, void *buffer, unsigned samples, unsigned *read)
{
    (void) state;
    (void) buffer;
    (void) samples;
    *read = 0;
    return FMOD_ERR_FORMAT;
}

static void report(FILE *log, const char *label)
{
    fprintf(log, "%s codec opens=%u\n", label, calls);
    for (unsigned i = 0; i < calls && i < 32; ++i)
        fprintf(log, "  open=%u prefix=%08x mode=%08x bytes=%u\n",
                i, prefixes[i], modes[i], lengths[i]);
    fflush(log);
}

int main(void)
{
    FILE *log = fopen(ROOT "codec.log", "w");
    if (!log)
        return 1;
    scePowerSetArmClockFrequency(444);
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    sceSysmoduleLoadModule(SCE_SYSMODULE_AUDIOCODEC);
    sceKernelLoadStartModule("vs0:sys/external/libfios2.suprx", 0, NULL, 0, NULL, NULL);
    sceKernelLoadStartModule("vs0:sys/external/libc.suprx", 0, NULL, 0, NULL, NULL);
    int module = sceKernelLoadStartModule("ux0:data/Celeste/fmod/libfmodstudio.suprx",
                                          0, NULL, 0, NULL, NULL);
    fprintf(log, "module=%08x\n", module);
    fflush(log);
    if (module < 0)
        goto finished;
    void *pool = NULL;
    SceUID block = sceKernelAllocMemBlock("codec_pool", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW,
                                         48 * 1024 * 1024, NULL);
    if (block < 0 || sceKernelGetMemBlockBase(block, &pool) < 0)
        goto finished;
    FMOD_Memory_Initialize(pool, 48 * 1024 * 1024, NULL, NULL, NULL, 0xffffffff);
    void *studio = NULL;
    void *core = NULL;
    int result = FMOD_Studio_System_Create(&studio, 0x00011000);
    fprintf(log, "create=%d\n", result);
    if (result || FMOD_Studio_System_GetLowLevelSystem(studio, &core))
        goto finished;
    static const CodecDescription codec = {
        "Venezia observation probe", 1, 1, FMOD_TIMEUNIT_PCM,
        codec_open, codec_close, codec_read, NULL, NULL, NULL, NULL, NULL
    };
    unsigned handle = 0;
    result = FMOD_System_RegisterCodec(core, &codec, &handle, 0);
    fprintf(log, "register=%d handle=%u sizeof=%u\n", result, handle, sizeof(codec));
    if (result)
        goto finished;
    result = FMOD_Studio_System_Initialize(studio, 64, 0, 0, NULL);
    fprintf(log, "initialize=%d\n", result);
    fflush(log);
    if (result)
        goto finished;

    void *sound = NULL;
    result = FMOD_System_CreateSound(core, ROOT "unknown.bin", FMOD_MODE_CREATESTREAM,
                                     NULL, &sound);
    fprintf(log, "unknown create=%d\n", result);
    report(log, "unknown");
    if (sound)
        FMOD_Sound_Release(sound);
    calls = 0;
    sound = NULL;
    result = FMOD_System_CreateSound(core, ROOT "original-ui.fsb", FMOD_MODE_CREATESTREAM,
                                     NULL, &sound);
    fprintf(log, "fsb create=%d\n", result);
    report(log, "fsb parent");
    if (result == FMOD_OK) {
        void *subsound = NULL;
        result = FMOD_Sound_GetSubSound(sound, 0, &subsound);
        fprintf(log, "subsound=%d\n", result);
        void *channel = NULL;
        if (!result) {
            result = FMOD_System_PlaySound(core, subsound, NULL, 0, &channel);
            fprintf(log, "play=%d\n", result);
        }
        for (int i = 0; i < 40; ++i) {
            FMOD_Studio_System_Update(studio);
            sceKernelDelayThread(50000);
        }
        report(log, "fsb playing");
        if (channel)
            FMOD_Channel_Stop(channel);
        FMOD_Sound_Release(sound);
    }
    fprintf(log, "release=%d\n", FMOD_Studio_System_Release(studio));
finished:
    fprintf(log, "PROBE FINISHED\n");
    fclose(log);
    return 0;
}
