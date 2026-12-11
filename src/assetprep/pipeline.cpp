#include "prep.h"
#include "../common/audio_format.h"
#include <algorithm>
#include <cstring>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace prep {
namespace {
enum class Kind { Copy, Texture, PortraitXml, PortraitMeta, Audio };
struct Job {
    Kind kind = Kind::Copy;
    std::string relative, source, output, stamp, policy;
    Hash hash;
    bool half = false, mpeg = false, ready = false;
    uint64_t estimate = 0;
    std::unique_ptr<Bank> bank;
};
bool suffix(const std::string& text, const std::string& ending) {
    return text.size() >= ending.size() && text.compare(text.size() - ending.size(), ending.size(), ending) == 0;
}
Hash combine(const std::string& data) { return {data.size(), uint32_t(crc32(0, reinterpret_cast<const Bytef*>(data.data()), uInt(data.size())))}; }
void default_file(const std::string& path, const std::string& contents) { if (!exists(path)) write_atomic(path, contents); }
}
void run(const Options& options) {
    const auto& source = options.source;
    const auto& destination = options.destination;
    require(!source.empty() && !destination.empty() && source != destination
            && source.compare(0, destination.size() + 1, destination + "/") == 0,
            "Setup source must be a separate folder inside the game data directory.");
    auto report = [&](const Status& status) { if (options.progress) options.progress(status); };
    auto trace = [&](const std::string& message) {
        if (options.trace)
            options.trace(message);
    };
    report({"Checking your game", "Celeste.exe and FNA.dll"});
    trace("Validating game assemblies");
    validate_install(source);
    if (options.audio == Options::Audio::Converted)
        audio_available(destination);
    trace("Reading portrait definitions");
    auto config = portraits(source + "/Content/Graphics/Portraits.xml");
    auto portrait_hash = hash_file(source + "/Content/Graphics/Portraits.xml", options.progress);
    const auto state = destination + "/.assetprep";
    directories(state);
    if (!exists(destination + "/Celeste.exe")) write_atomic(state + "/new-install", "1\n");
    // This gate is created before any published asset changes. Even an abrupt
    // power loss sends the next launch back through setup rather than into a
    // game with a mixture of prepared and original assets.
    write_atomic(state + "/in-progress", "CVSETUP1\n");
    if (exists(state + "/complete")) require(remove((state + "/complete").c_str()) == 0, "Could not update setup state.");
    trace("Syncing setup state");
    if (options.sync_storage) options.sync_storage();
    trace("Setup state synced");
    std::vector<Job> jobs;
    std::vector<std::string> texture_paths;
    auto add = [&](const std::string& rel) {
        Job job; job.relative = rel; job.source = source + "/" + rel; job.output = destination + "/" + rel;
        job.policy = "copy-v1";
        if (rel.compare(0, 8, "Content/") == 0 && suffix(rel, ".data")) {
            job.kind = Kind::Texture; job.half = halve_texture(rel.substr(8), config);
            job.output.replace(job.output.size() - 5, 5, ".cvtx");
            job.policy = job.half ? "texture-hq-half-v1" : "texture-hq-v1";
            File input(job.source, "rb"); uint8_t h[9]; input.read(h, sizeof(h));
            uint32_t w = u32(h), height = u32(h + 4);
            require(w && height && w <= 4096 && height <= 4096 && h[8] <= 1, "Invalid texture: " + rel);
            if (job.half) { w = std::max(1u, w / 2); height = std::max(1u, height / 2); }
            job.estimate = uint64_t((w + 3) / 4) * ((height + 3) / 4) * 16 + 64;
            texture_paths.push_back(job.output.substr(destination.size() + 9));
        } else if (rel == "Content/Graphics/Portraits.xml") {
            job.kind = Kind::PortraitXml; job.policy = "portraits-size-v1"; job.estimate = config.xml.size();
        } else if (rel == "Content/Graphics/Atlases/Portraits.meta") {
            job.kind = Kind::PortraitMeta; job.policy = "portrait-geometry-v1:" + hash_text(portrait_hash);
        } else if (rel == "Content/FMOD/Desktop/ui.bank" || rel == "Content/FMOD/Desktop/sfx.bank"
                   || rel == "Content/FMOD/Desktop/dlc_sfx.bank" || rel == "Content/FMOD/Desktop/music.bank"
                   || rel == "Content/FMOD/Desktop/dlc_music.bank") {
            trace("Reading bank metadata: " + rel);
            job.bank.reset(new Bank(read_bank(job.source, options.progress)));
            trace("Bank metadata checked: " + rel);
            require(job.bank->mode == 15, "Copy original audio banks into source, not previously converted banks.");
            if (options.audio == Options::Audio::Original) {
                // Copy the entire authored bank, including its original stream flags.
                job.policy = "bank-original-v1";
                job.estimate = job.bank->file_size;
            } else {
                job.kind = Kind::Audio;
                // Temple keeps twelve music streams decoding together. FADPCM lowers
                // that cost without virtualizing layers and disturbing their timing.
                job.mpeg = rel == "Content/FMOD/Desktop/dlc_music.bank";
                job.policy = job.mpeg ? "bank-mpeg-v1" : "bank-fadpcm-v1";
                if (rel == "Content/FMOD/Desktop/music.bank") {
                    stream_large_music(*job.bank);
                    job.policy = "bank-fadpcm-stream-v1";
                }
                job.estimate = audio_estimate(*job.bank, job.mpeg);
            }
        }
        if (!job.estimate) job.estimate = size(job.source);
        // Keep checkpoint paths shallow on the Vita filesystem. Include the
        // full relative path in the stamp policy, so even a key collision can
        // only cause redundant work, never acceptance of another file's stamp.
        char key[24]; snprintf(key, sizeof(key), "%08x", combine(rel).crc);
        job.stamp = state + "/stamps/" + key + ".stamp";
        job.policy += ":" + rel;
        jobs.push_back(std::move(job));
    };
    for (const char* top : {"Celeste.exe", "FNA.dll", "gamecontrollerdb.txt"}) add(top);
    trace("Listing game content");
    const auto content_files = files_under(source + "/Content");
    trace("Planning " + std::to_string(content_files.size()) + " content files");
    unsigned planned = 0;
    for (const auto& rel : content_files) {
        if (rel == "cvtx.pak" || suffix(rel, ".cvtx")) continue;
        add("Content/" + rel);
        if (++planned % 64 == 0) {
            trace("Planned " + std::to_string(planned) + " content files");
            report({"Checking your game", rel, planned, content_files.size()});
        }
    }
    trace("Checking " + std::to_string(jobs.size()) + " source files");
    uint64_t needed = 32 * 1024 * 1024, largest_audio = 0, texture_bytes = 0;
    for (size_t i = 0; i < jobs.size(); ++i) {
        auto& job = jobs[i];
        auto check_progress = [&](const Status& value) {
            Status s = value; s.phase = "Checking files"; s.item = job.relative; s.file = unsigned(i + 1); s.files = unsigned(jobs.size()); report(s);
        };
        job.hash = hash_file(job.source, check_progress);
        job.ready = reusable(job.output, job.stamp, job.policy, job.hash, check_progress);
        if (!job.ready) needed += job.estimate;
        if (job.kind == Kind::Audio && !job.ready) largest_audio = std::max(largest_audio, job.estimate);
        if (job.kind == Kind::Texture) texture_bytes += job.estimate;
    }
    std::sort(texture_paths.begin(), texture_paths.end());
    // Audio is checkpointed per sample, then assembled as a bank. At most one
    // unfinished bank's encoded samples and the new bank coexist in addition
    // to the remaining planned output. The originals are never removed.
    needed += largest_audio;
    auto pak = destination + "/Content/cvtx.pak", pak_stamp = state + "/texture-archive.stamp";
    // Reserve a replacement even for an existing archive: its CRC may be bad.
    needed += texture_bytes + 1024 * 1024;
    if (options.free_space) {
        uint64_t free = options.free_space();
        require(free >= needed, "Setup needs about " + std::to_string((needed + 1048575) / 1048576)
                + " MB free. The memory card has " + std::to_string(free / 1048576) + " MB free. Free some space and resume setup.");
    }
    for (size_t i = 0; i < jobs.size(); ++i) {
        auto& job = jobs[i];
        auto progress = [&](const Status& value) {
            Status s = value; s.item = job.relative;
            if (!s.files) { s.file = unsigned(i + 1); s.files = unsigned(jobs.size()); }
            report(s);
        };
        if (job.ready) {
            if (job.kind == Kind::Audio) {
                auto cache = state + "/audio/" + job.relative.substr(job.relative.find_last_of('/') + 1);
                if (exists(cache)) for (const auto& rel : files_under(cache))
                    require(remove((cache + "/" + rel).c_str()) == 0, "Cannot remove a completed audio intermediate.");
            }
            progress({"Already prepared", job.relative, 1, 1}); continue;
        }
        progress({"Preparing files", job.relative});
        switch (job.kind) {
        case Kind::Copy: {
            File in(job.source, "rb"); AtomicFile out(job.output); copy_range(in, *out.file, job.hash.size, progress); out.commit(progress);
            require(hash_file(job.output, progress) == job.hash, "Copied file does not match the original."); break;
        }
        case Kind::Texture: texture(job.source, job.output, job.half, progress); break;
        case Kind::PortraitXml: write_atomic(job.output, config.xml); break;
        case Kind::PortraitMeta: write_atomic(job.output, portrait_meta(read_file(job.source, 8 * 1024 * 1024), config.directories)); break;
        case Kind::Audio: convert_bank(*job.bank, job.output, state + "/audio/" + job.relative.substr(job.relative.find_last_of('/') + 1), job.hash, job.mpeg, progress); break;
        }
        require(hash_file(job.source, progress) == job.hash, "Original files changed during setup. Finish copying them and resume.");
        record(job.output, job.stamp, job.policy, job.hash, progress);
        if (job.kind == Kind::Audio) {
            auto cache = state + "/audio/" + job.relative.substr(job.relative.find_last_of('/') + 1);
            for (const auto& rel : files_under(cache))
                require(remove((cache + "/" + rel).c_str()) == 0, "Cannot remove a completed audio intermediate.");
        }
    }
    std::string texture_manifest;
    for (const auto& rel : texture_paths) texture_manifest += rel + ":" + hash_text(hash_file(destination + "/Content/" + rel, options.progress)) + "\n";
    const Hash archive_source = combine(texture_manifest);
    if (!reusable(pak, pak_stamp, "cvpk-v1", archive_source, options.progress)) {
        archive(destination + "/Content", texture_paths, options.progress);
        record(pak, pak_stamp, "cvpk-v1", archive_source, options.progress);
    }
    // Defaults for new installations. Existing player settings and saves are
    // outside the source copy rules and are never replaced by setup.
    if (exists(state + "/new-install")) {
        for (const char* name : {"defer-texbind.txt", "hires-half.txt", "native-sprites.txt",
                                 "rt-cdram.txt", "decorative-lite.txt", "particle-fast.txt",
                                 "flag-fast.txt", "rt-names.txt", "barrier-cull.txt",
                                 "tentacle-math.txt", "tentacle-mesh.txt", "starfield-pause.txt",
                                 "boss-starfield-math.txt",
                                 "water-mesh.txt", "crystal-debris-budget.txt",
                                 "dialogue-voice.txt",
                                 "sprite-angles.txt", "crystal-geometry.txt", "crystal-neighbors.txt",
                                 "static-clouds.txt",
                                 "collision-fast.txt", "camera-edges.txt", "lightning-edges.txt", "scene-intervals.txt",
                                 "debris-pause.txt", "platform-round.txt", "rider-list.txt",
                                 "update-lists.txt", "blackhole-mesh.txt", "resolve-order.txt",
                                 "clutter-cull.txt", "clutter-contact.txt", "component-idle.txt",
                                 "render-lists.txt", "fmod-log-limit.txt"})
            default_file(destination + "/" + name, "");
        default_file(destination + "/rt-reserve-mb.txt", "16\n");
        default_file(destination + "/sprite-fast.txt", "queue\n");
        default_file(destination + "/crystal-fillers.txt", "idle\n");
        default_file(destination + "/tile-fast.txt", "replay\n");
        default_file(destination + "/pathfinder-grid.txt", "native-offset\n");
        default_file(destination + "/cut-effects.txt", "hudbuffer\n");
        default_file(destination + "/shader-opt.txt", "precision\n");
        default_file(destination + "/jit-sprite-inline.txt", "math\n");
        default_file(destination + "/graphics.cfg", "preset=1\nbloom=1\nlighting=1\nbackdrops=1\ndisplacement=1\ndetail=1\nlight-scale=50\nbloom-scale=50\n");
        require(remove((state + "/new-install").c_str()) == 0, "Could not finish initial settings.");
    }
    if (options.sync_storage) options.sync_storage();
    write_atomic(state + "/complete", options.audio == Options::Audio::Original
        ? CV_SETUP_ORIGINAL : CV_SETUP_CONVERTED);
    if (options.sync_storage) options.sync_storage();
    require(remove((state + "/in-progress").c_str()) == 0, "Could not finish setup state. Relaunch to retry.");
    if (options.sync_storage) options.sync_storage();
    report({"Ready to play", "Your original files and saves have been preserved.", 1, 1});
}
}
