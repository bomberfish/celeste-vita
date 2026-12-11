#include "prep.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <sys/statvfs.h>

int main(int argc, char** argv) {
    using namespace prep;
    try {
        require(argc >= 3, "Usage: assetprep-host validate|texture|portraits|bank|fadpcm|run ...");
        const std::string mode = argv[1];
        if (mode == "validate") { validate_install(argv[2]); std::cout << "VALID\n"; }
        else if (mode == "music-stream-prefix") {
            require(argc == 4, "music-stream-prefix INPUT.bank OUTPUT.prefix");
            auto bank = read_bank(argv[2]);
            unsigned changed = stream_large_music(bank);
            write_atomic(argv[3], bank.prefix);
            std::cout << "STREAMING " << changed << " large music waves\n";
        }
        else if (mode == "decode") {
            require(argc == 5, "decode INPUT.bank INDEX OUTPUT.pcm"); audio_available("");
            auto bank = read_bank(argv[2]); unsigned index = unsigned(atoi(argv[3]));
            require(index < bank.samples.size(), "Sample index out of range.");
            auto reader = audio_reader(bank); reader->select(index); auto sample = bank.samples[index];
            AtomicFile out(argv[4]); int16_t pcm[4096 * 2];
            for (unsigned i = 0; i < sample.frames;) {
                unsigned n = std::min(4096u, sample.frames - i); reader->read(pcm, n);
                out.file->write(pcm, n * sample.channels * 2); i += n;
            }
            out.commit();
        }
        else if (mode == "texture") { require(argc >= 4, "texture INPUT OUTPUT [half]"); texture(argv[2], argv[3], argc >= 5); }
        else if (mode == "portraits") {
            require(argc == 4, "portraits SOURCE OUTPUT"); const std::string src = argv[2], dst = argv[3];
            auto config = portraits(src + "/Content/Graphics/Portraits.xml");
            write_atomic(dst + "/Portraits.xml", config.xml);
            write_atomic(dst + "/Portraits.meta", portrait_meta(read_file(src + "/Content/Graphics/Atlases/Portraits.meta", 8 * 1024 * 1024), config.directories));
        } else if (mode == "bank") {
            require(argc >= 5 && argc <= 6, "bank INPUT OUTPUT CACHE [music|stream-music]"); audio_available("");
            auto bank = read_bank(argv[2]);
            bool mpeg = argc == 6 && std::string(argv[5]) == "music";
            bool streaming = argc == 6 && std::string(argv[5]) == "stream-music";
            require(argc == 5 || mpeg || streaming, "Unknown audio conversion policy.");
            if (streaming) stream_large_music(bank);
            convert_bank(bank, argv[3], argv[4], hash_file(argv[2]), mpeg);
            std::cout << "CONVERTED " << bank.samples.size() << " samples\n";
        } else if (mode == "fadpcm") {
            require(argc == 5, "fadpcm INPUT.pcm OUTPUT.blocks CHANNELS");
            unsigned channels = unsigned(atoi(argv[4])); require(channels == 1 || channels == 2, "Channels must be 1 or 2.");
            auto data = read_file(argv[2], 64 * 1024 * 1024); require(data.size() % (channels * 2) == 0, "PCM is truncated.");
            std::vector<int16_t> pcm(data.size() / 2); for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = int16_t(u16(data.data() + i * 2));
            int16_t history[2][2] = {}; AtomicFile out(argv[3]); uint8_t block[140]; size_t frames = pcm.size() / channels;
            for (size_t i = 0; i < frames; i += 256) for (unsigned c = 0; c < channels; ++c) {
                fadpcm_block(pcm.data() + i * channels + c, channels, unsigned(std::min<size_t>(256, frames - i)), history[c], block); out.file->write(block, sizeof(block));
            }
            out.commit();
        } else if (mode == "run" || mode == "run-original") {
            require(argc >= 4, "run SOURCE DESTINATION [pause-after-progress-calls]");
            Options options; options.source = argv[2]; options.destination = argv[3];
            if (mode == "run-original")
                options.audio = Options::Audio::Original;
            unsigned calls = 0, pause = argc >= 5 ? unsigned(atoi(argv[4])) : 0;
            auto last = std::chrono::steady_clock::now();
            options.progress = [&](const Status& s) {
                if (pause && ++calls >= pause) throw Paused();
                auto now = std::chrono::steady_clock::now();
                if (now - last > std::chrono::seconds(2) || s.phase == "Ready to play") {
                    std::cout << s.phase << " | " << s.item << " | " << s.current << "/" << s.total << std::endl; last = now;
                }
            };
            options.free_space = [&]() {
                if (const char* fake = getenv("CV_PREP_TEST_FREE_BYTES")) return uint64_t(strtoull(fake, nullptr, 10));
                struct statvfs fs; require(statvfs(options.destination.c_str(), &fs) == 0, "Cannot check free disk space."); return uint64_t(fs.f_bavail) * fs.f_frsize;
            };
            run(options);
        } else throw Error("Unknown assetprep-host command.");
        return 0;
    } catch (const Paused& e) { std::cerr << e.what() << '\n'; return 3; }
      catch (const std::exception& e) { std::cerr << "Setup error: " << e.what() << '\n'; return 1; }
}
