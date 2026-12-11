// Publication and music-residency checks. No game files or platform APIs required.
#include "prep.h"
#include <cstring>
#include <unistd.h>

static void test_music_streaming_policy() {
    using namespace prep;
    Bank bank;
    bank.prefix.resize(12 + 12 + 3 * 38 + 8, 0);
    bank.offset = uint32_t(bank.prefix.size());
    bank.length = 60;
    bank.file_size = bank.offset + bank.length;
    memcpy(bank.prefix.data(), "RIFF", 4);
    put32(bank.prefix.data() + 4, uint32_t(bank.file_size - 8));
    memcpy(bank.prefix.data() + 8, "FEV LIST", 8);
    put32(bank.prefix.data() + 16, 4 + 3 * 38);
    memcpy(bank.prefix.data() + 20, "WAVS", 4);
    for (unsigned i = 0; i < 3; ++i) {
        size_t chunk = 24 + i * 38;
        memcpy(bank.prefix.data() + chunk, "WAV ", 4);
        put32(bank.prefix.data() + chunk + 4, 30);
        put32(bank.prefix.data() + chunk + 8 + 16, 12);
        put32(bank.prefix.data() + chunk + 8 + 22, i);
        put32(bank.prefix.data() + chunk + 8 + 26, i == 2 ? 2 : 0);
        Sample sample;
        sample.channels = 2;
        sample.frames = i == 0 ? 48000 * 60 : 1000;
        bank.samples.push_back(sample);
    }
    memcpy(bank.prefix.data() + bank.offset - 8, "SND ", 4);
    put32(bank.prefix.data() + bank.offset - 4, bank.length);
    const auto original = bank.prefix;
    auto expected = original;
    put32(expected.data() + 24 + 8 + 26, 2);
    require(stream_large_music(bank) == 1 && bank.prefix == expected,
            "Music policy changed more than the large resident wave.");
    require(stream_large_music(bank) == 0, "Music streaming policy is not idempotent.");

    bank.prefix = original;
    put32(bank.prefix.data() + 24 + 38 + 8 + 26, 7);
    const auto invalid = bank.prefix;
    bool rejected = false;
    try { stream_large_music(bank); }
    catch (const Error&) { rejected = true; }
    require(rejected && bank.prefix == invalid,
            "Invalid later metadata caused a partial music-policy edit.");
}

int main(int argc, char** argv) {
    using namespace prep;
    try {
        require(argc == 2, "Pass a temporary test directory.");
        test_music_streaming_policy();
        const std::string root = argv[1]; directories(root);
        const auto path = root + "/output";
        write_atomic(path, "old");
        {
            AtomicFile out(path); out.file->write("new", 3);
            try { out.commit([](const Status&) { throw Paused(); }); }
            catch (const Paused&) {}
        }
        require(read_file(path, 3) == Bytes({'o', 'l', 'd'}), "Interrupted publication lost previous output.");
        require(!exists(path + ".prep-part"), "Interrupted output was retained.");
        require(rename(path.c_str(), (path + ".prep-previous").c_str()) == 0, "Could not simulate interrupted rename.");
        { AtomicFile out(path); }
        require(read_file(path, 3) == Bytes({'o', 'l', 'd'}), "Interrupted rename was not recovered.");
        write_atomic(path + ".prep-previous", "backup");
        write_atomic(path, "new");
        require(!exists(path + ".prep-previous"), "Completed replacement retained its backup.");
        if (exists("/dev/full")) {
            bool failed = false;
            try { File out("/dev/full", "wb"); out.write("write", 5); out.close(); }
            catch (const Error&) { failed = true; }
            require(failed, "Disk-full write was accepted.");
        }
        // A process/file limit forces a real short write, even on macOS where
        // /dev/full does not exist. The Python harness sets RLIMIT_FSIZE.
        if (getenv("CV_PREP_TEST_SHORT_WRITE")) {
            bool failed = false;
            try { AtomicFile out(path); Bytes large(65536, 42); out.file->write(large.data(), large.size()); out.commit(); }
            catch (const Error&) { failed = true; }
            require(failed && read_file(path, 3) == Bytes({'n', 'e', 'w'}), "Short write replaced the valid output.");
        }
        puts("PUBLICATION TESTS PASSED"); return 0;
    } catch (const std::exception& e) { fprintf(stderr, "%s\n", e.what()); return 1; }
}
