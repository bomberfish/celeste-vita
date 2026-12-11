#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace prep {
using Bytes = std::vector<uint8_t>;
struct Error : std::runtime_error { using std::runtime_error::runtime_error; };
struct Paused : Error { Paused() : Error("Setup paused. Completed work will be reused next time.") {} };
struct Status {
    std::string phase, item;
    uint64_t current = 0, total = 0;
    unsigned file = 0, files = 0;
};
using Progress = std::function<void(const Status&)>;
struct Hash {
    uint64_t size = 0;
    uint32_t crc = 0;
    bool operator==(const Hash& b) const { return size == b.size && crc == b.crc; }
};

uint16_t u16(const uint8_t* p);
uint32_t u32(const uint8_t* p);
uint64_t u64(const uint8_t* p);
void put16(uint8_t* p, uint16_t n);
void put32(uint8_t* p, uint32_t n);
void put64(uint8_t* p, uint64_t n);
void require(bool ok, const std::string& message);
bool exists(const std::string& path);
uint64_t size(const std::string& path);
void directories(const std::string& path);
std::vector<std::string> files_under(const std::string& root);
Bytes read_file(const std::string& path, size_t limit);
Hash hash_file(const std::string& path, const Progress& progress = {});
std::string hash_text(const Hash& hash);

struct File {
    FILE* f = nullptr;
    Hash written;
    explicit File(const std::string& path, const char* mode);
    ~File();
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    void seek(uint64_t offset);
    uint64_t tell();
    void read(void* data, size_t bytes);
    void write(const void* data, size_t bytes);
    void close();
};
struct AtomicFile {
    std::string path, temporary;
    std::unique_ptr<File> file;
    explicit AtomicFile(const std::string& destination);
    ~AtomicFile();
    void commit(const Progress& progress = {});
};
void copy_range(File& from, File& to, uint64_t length, const Progress& progress = {});
void write_atomic(const std::string& path, const Bytes& bytes);
void write_atomic(const std::string& path, const std::string& text);
bool reusable(const std::string& output, const std::string& stamp,
              const std::string& policy, const Hash& source, const Progress& progress = {});
void record(const std::string& output, const std::string& stamp,
            const std::string& policy, const Hash& source, const Progress& progress = {});

struct Portraits { std::set<std::string> directories; Bytes xml; };
Portraits portraits(const std::string& input);
Bytes portrait_meta(const Bytes& input, const std::set<std::string>& directories);
bool halve_texture(const std::string& relative, const Portraits& portraits);
void texture(const std::string& input, const std::string& output, bool half,
             const Progress& progress = {});
void validate_texture(const std::string& path);
void archive(const std::string& content, const std::vector<std::string>& textures,
             const Progress& progress = {});
void validate_install(const std::string& source);

struct Sample {
    uint64_t packed = 0;
    uint32_t rate = 0, channels = 0, frames = 0, offset = 0;
    Bytes chunks;
};
struct Bank {
    std::string path;
    uint32_t offset = 0, length = 0, data_offset = 0, mode = 0;
    uint64_t file_size = 0;
    Bytes prefix, header, names;
    std::vector<Sample> samples;
    std::vector<uint32_t> ancestors;
    uint32_t sndh = 0;
};
Bank read_bank(const std::string& path, const Progress& progress = {});
unsigned stream_large_music(Bank& bank);
uint64_t audio_estimate(const Bank& bank, bool music);
void fadpcm_block(const int16_t* input, unsigned stride, unsigned frames,
                  int16_t history[2], uint8_t output[140]);

// Vita: native FMOD. Host verification: the existing streaming Vorbis decoder.
// Every read returns exactly the requested PCM frames or reports a failure.
struct AudioReader {
    virtual ~AudioReader() = default;
    virtual void select(unsigned index) = 0;
    virtual void read(int16_t* pcm, unsigned frames) = 0;
};
std::unique_ptr<AudioReader> audio_reader(const Bank& bank);
void audio_available(const std::string& game_root);
void convert_bank(const Bank& bank, const std::string& output,
                  const std::string& cache, const Hash& source, bool music,
                  const Progress& progress = {});
struct Options {
    enum class Audio { Converted, Original };
#ifdef CV_VENEZIA_AUDIO
    Audio audio = Audio::Original;
#else
    Audio audio = Audio::Converted;
#endif
    std::string source, destination;
    Progress progress;
    // Planning and storage barriers can run before per-file progress begins.
    std::function<void(const std::string&)> trace;
    std::function<uint64_t()> free_space;
    std::function<void()> sync_storage;
};
void run(const Options& options);
}
