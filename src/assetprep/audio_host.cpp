// Host verification backend only. The Vita uses audio_vita.cpp and needs no
// Vorbis setup sidecar or desktop FMOD library for conversion.
#include "prep.h"
#include <algorithm>
#include <cstdlib>
extern "C" {
#include "fsb5.h"
#include "fmodvita_internal.h"
}
namespace prep {
namespace {
struct Reader : AudioReader {
    FSB5 fsb = {};
    FSB5_Decoder* decoder = nullptr;
    unsigned channels = 0, remaining = 0;
    const Bank& bank;
    explicit Reader(const Bank& source) : bank(source) {
        int fd = fv_open_ro(bank.path.c_str()); require(fd >= 0, "Host could not open audio bank.");
        if (fsb5_open(&fsb, fd, bank.path.c_str(), bank.offset, bank.length) != 0) {
            fv_close(fd); throw Error("Host decoder rejected audio bank.");
        }
    }
    ~Reader() override { if (decoder) fsb5_decoder_close(decoder); fv_close(fsb.fd); fsb5_close(&fsb); }
    void select(unsigned index) override {
        if (decoder) { fsb5_decoder_close(decoder); decoder = nullptr; }
        require(index < bank.samples.size() && fsb5_decoder_open(&fsb, index, &decoder) == 0, "Host Vorbis decoder could not open sample.");
        channels = bank.samples[index].channels; remaining = bank.samples[index].frames;
    }
    void read(int16_t* pcm, unsigned frames) override {
        require(decoder && frames <= remaining && frames <= 4096, "Invalid host audio read.");
        float buffer[4096 * 2];
        require(fsb5_decoder_read(decoder, buffer, int(frames)) == int(frames), "Host Vorbis sample is incomplete.");
        for (unsigned i = 0; i < frames * channels; ++i)
            pcm[i] = int16_t(std::max(-1.0f, std::min(1.0f, buffer[i])) * 32767.0f);
        remaining -= frames;
    }
};
}
void audio_available(const std::string&) {
    const char* setup = getenv("CV_PREP_VORBIS_SETUP");
    require(setup && fv_load_vorbis_setup_file(setup) == 0, "Host test requires CV_PREP_VORBIS_SETUP (the Vita uses native FMOD instead).");
}
std::unique_ptr<AudioReader> audio_reader(const Bank& bank) { return std::unique_ptr<AudioReader>(new Reader(bank)); }
}
