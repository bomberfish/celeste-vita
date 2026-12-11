#include "prep.h"
#include <vitasdk.h>
#include "fmod.h"

namespace prep {
namespace {
FMOD_SYSTEM* core = nullptr;
SceUID pool_id = -1;
bool module_loaded = false;
void* pool = nullptr;
void check(int code, const char* operation) {
    require(code == 0, std::string("Audio conversion failed during ") + operation + " (FMOD " + std::to_string(code) + ").");
}
struct Reader : AudioReader {
    const Bank& bank;
    FMOD_SOUND* parent = nullptr;
    FMOD_SOUND* sound = nullptr;
    unsigned remaining = 0, channels = 0;
    explicit Reader(const Bank& source) : bank(source) {
        require(core != nullptr, "Native audio decoder was not initialized.");
        FMOD_CREATESOUNDEXINFO info = {}; info.cbsize = sizeof(info); info.fileoffset = bank.offset;
        void* result = nullptr;
        check(FMOD_System_CreateSound(core, bank.path.c_str(), FMOD_MODE_OPENONLY | FMOD_MODE_CREATESTREAM | FMOD_MODE_LOOP_OFF, &info, &result), "opening the bank");
        parent = static_cast<FMOD_SOUND*>(result);
        require(parent != nullptr, "Native audio decoder did not open the bank.");
        int count = 0;
        int rc = FMOD_Sound_GetNumSubSounds(parent, &count);
        if (rc || count != int(bank.samples.size())) { FMOD_Sound_Release(parent); parent = nullptr; throw Error("Native audio sample count does not match the original bank."); }
    }
    ~Reader() override { if (parent) FMOD_Sound_Release(parent); }
    void select(unsigned index) override {
        require(index < bank.samples.size(), "Audio sample index is out of range.");
        void* result = nullptr; check(FMOD_Sound_GetSubSound(parent, int(index), &result), "selecting a sample");
        sound = static_cast<FMOD_SOUND*>(result); require(sound != nullptr, "Audio sample was not opened.");
        int type = 0, format = 0, ch = 0, bits = 0; unsigned frames = 0;
        check(FMOD_Sound_GetFormat(sound, &type, &format, &ch, &bits), "checking PCM format");
        check(FMOD_Sound_GetLength(sound, &frames, FMOD_TIMEUNIT_PCM), "checking sample length");
        const auto& expected = bank.samples[index];
        require(format == FMOD_SOUND_FORMAT_PCM16 && bits == 16 && ch == int(expected.channels) && frames == expected.frames,
                "Native decoder format does not match the original sample.");
        // FSB streams share their decoder cursor. Without this, subsequent
        // subsounds returned errors or no data in the hardware conversion probe.
        check(FMOD_Sound_SeekData(sound, 0), "rewinding the sample");
        remaining = frames; channels = unsigned(ch);
    }
    void read(int16_t* pcm, unsigned frames) override {
        require(sound && frames <= remaining, "Audio read exceeds the authored sample length.");
        unsigned got = 0, wanted = frames * channels * 2;
        check(FMOD_Sound_ReadData(sound, pcm, wanted, &got), "decoding the sample");
        require(got == wanted, "Native decoder returned an incomplete sample.");
        remaining -= frames;
    }
};
}
void audio_available(const std::string& game_root) {
    if (core) return;
    auto module = game_root + "/fmod/libfmodstudio.suprx";
    require(exists(module), "Copy your Vita FMOD library to ux0:data/Celeste/fmod/libfmodstudio.suprx before setup.");
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    sceSysmoduleLoadModule(SCE_SYSMODULE_AUDIOCODEC);
    for (const char* path : {"vs0:sys/external/libfios2.suprx", "vs0:sys/external/libc.suprx"}) {
        int rc = sceKernelLoadStartModule(path, 0, nullptr, 0, nullptr, nullptr);
        require(rc >= 0 || uint32_t(rc) == 0x8002d002, "Could not load the system audio libraries.");
    }
    if (!module_loaded) {
        require(sceKernelLoadStartModule(module.c_str(), 0, nullptr, 0, nullptr, nullptr) >= 0,
                "Could not load the Vita FMOD library. Use the supported release module.");
        module_loaded = true;
    }
    if (!pool) {
        pool_id = sceKernelAllocMemBlock("cv_prep_audio", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW, 16 * 1024 * 1024, nullptr);
        require(pool_id >= 0, "Not enough memory for audio conversion.");
        if (sceKernelGetMemBlockBase(pool_id, &pool) < 0) {
            sceKernelFreeMemBlock(pool_id); pool_id = -1;
            throw Error("Could not access audio conversion memory.");
        }
    }
    check(FMOD_Memory_Initialize(pool, 16 * 1024 * 1024, nullptr, nullptr, nullptr, 0xffffffff), "allocating decoder memory");
    void* result = nullptr; check(FMOD_System_Create(&result), "creating the decoder");
    auto* candidate = static_cast<FMOD_SYSTEM*>(result); require(candidate != nullptr, "Vita FMOD imports could not be linked.");
    try {
        check(FMOD_System_SetOutput(candidate, FMOD_OUTPUTTYPE_NOSOUND), "selecting silent output");
        check(FMOD_System_Init(candidate, 8, 0, nullptr), "starting the decoder");
    } catch (...) { FMOD_System_Release(candidate); throw; }
    core = candidate;
}
std::unique_ptr<AudioReader> audio_reader(const Bank& bank) { return std::unique_ptr<AudioReader>(new Reader(bank)); }
}
