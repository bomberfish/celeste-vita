#include "prep.h"
#include <algorithm>
#include <cstring>
#include <lame.h>

namespace prep {
Bank read_bank(const std::string& path, const Progress& progress) {
    Bank bank; bank.path = path; bank.file_size = size(path);
    require(bank.file_size >= 12 && bank.file_size <= INT32_MAX, "Audio bank has an unsupported size: " + path);
    File file(path, "rb");
    Bytes probe(size_t(std::min<uint64_t>(bank.file_size, 16 * 1024 * 1024)), 0);
    // Metadata planning also needs regular UI, pause and keep-awake callbacks.
    for (size_t offset = 0; offset < probe.size();) {
        const size_t count = std::min<size_t>(65536, probe.size() - offset);
        file.read(probe.data() + offset, count);
        offset += count;
        if (progress)
            progress({"Checking audio", path, offset, probe.size()});
    }
    require(!memcmp(probe.data(), "RIFF", 4) && !memcmp(probe.data() + 8, "FEV ", 4)
            && u32(probe.data() + 4) == bank.file_size - 8, "Audio bank is incomplete: " + path);
    // SNDH describes the embedded FSB. Validate its offset against both the FSB
    // header and enclosing RIFF chunks, instead of trusting a magic-byte match.
    unsigned matches = 0;
    for (size_t p = 12; p + 20 <= probe.size(); ++p) {
        if (memcmp(probe.data() + p, "SNDH", 4) || u32(probe.data() + p + 4) != 12) continue;
        uint32_t offset = u32(probe.data() + p + 12), length = u32(probe.data() + p + 16);
        if (offset < p + 20 || uint64_t(offset) + 60 > probe.size() || uint64_t(offset) + length > bank.file_size) continue;
        auto* h = probe.data() + offset;
        if (memcmp(h, "FSB5", 4) || u32(h + 4) != 1 || uint64_t(60) + u32(h + 12) + u32(h + 16) + u32(h + 20) != length) continue;
        bank.offset = offset; bank.length = length; bank.sndh = uint32_t(p); ++matches;
    }
    require(matches == 1, "Audio bank sample data is missing or ambiguous: " + path);
    bank.ancestors.push_back(0);
    std::function<void(uint32_t, uint32_t, unsigned)> walk = [&](uint32_t start, uint32_t end, unsigned depth) {
        require(depth < 16, "Audio bank nesting is too deep.");
        uint64_t p = start;
        while (p + 8 <= end) {
            uint8_t h[8]; file.seek(p); file.read(h, 8); uint32_t n = u32(h + 4);
            require(p + 8 + n <= end, "Audio bank chunk is truncated.");
            if (bank.offset >= p + 8 && bank.offset < p + 8 + n) {
                require(uint64_t(bank.offset) + bank.length <= p + 8 + n, "FSB extends outside its bank chunk.");
                bank.ancestors.push_back(uint32_t(p));
                if (!memcmp(h, "SND ", 4)) return;
                require(!memcmp(h, "LIST", 4) && n >= 4, "Unrecognized audio bank nesting.");
                walk(uint32_t(p + 12), uint32_t(p + 8 + n), depth + 1); return;
            }
            p += 8 + n + (n & 1);
        }
        throw Error("Audio bank has no sample-data chunk.");
    };
    walk(12, uint32_t(bank.file_size), 0);
    bank.prefix.assign(probe.begin(), probe.begin() + bank.offset);
    bank.header.assign(probe.begin() + bank.offset, probe.begin() + bank.offset + 60);
    uint32_t count = u32(bank.header.data() + 8), hs = u32(bank.header.data() + 12), ns = u32(bank.header.data() + 16);
    bank.mode = u32(bank.header.data() + 24);
    require(count && count <= 10000 && hs <= 8 * 1024 * 1024 && ns <= 4 * 1024 * 1024, "Audio bank tables are too large.");
    require(bank.mode == 15 || bank.mode == 16 || bank.mode == 11, "Audio bank uses an unsupported codec.");
    file.seek(bank.offset + 60); Bytes headers(hs); file.read(headers.data(), headers.size());
    bank.names.resize(ns); file.read(bank.names.data(), ns);
    bank.data_offset = bank.offset + 60 + hs + ns;
    size_t p = 0;
    static const uint32_t rates[] = {0, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000};
    auto need = [&](size_t n) { require(p <= headers.size() && n <= headers.size() - p, "Audio sample metadata is truncated."); };
    for (uint32_t i = 0; i < count; ++i) {
        need(8); Sample sample; sample.packed = u64(headers.data() + p); p += 8;
        sample.offset = uint32_t((sample.packed >> 7) & 0x7ffffff) * 32;
        sample.frames = uint32_t(sample.packed >> 34);
        unsigned freq = unsigned((sample.packed >> 1) & 15);
        sample.rate = freq < sizeof(rates) / sizeof(rates[0]) ? rates[freq] : 0;
        sample.channels = unsigned((sample.packed >> 5) & 3) + 1;
        bool more = (sample.packed & 1) != 0;
        size_t previous_chunk = 0; bool have_chunk = false;
        while (more) {
            need(4); uint32_t c = u32(headers.data() + p); p += 4;
            uint32_t type = c >> 25, bytes = (c >> 1) & 0xffffff; more = (c & 1) != 0; need(bytes);
            if (type == 1) { require(bytes >= 1, "Channel metadata is empty."); sample.channels = headers[p]; }
            if (type == 2) { require(bytes >= 4, "Frequency metadata is empty."); sample.rate = u32(headers.data() + p); }
            if (type != 11) { // Remove Vorbis setup/seek data; retain loop, gain and authored metadata.
                if (have_chunk) sample.chunks[previous_chunk] |= 1;
                previous_chunk = sample.chunks.size(); have_chunk = true;
                sample.chunks.resize(previous_chunk + 4 + bytes);
                put32(sample.chunks.data() + previous_chunk, c & ~1u);
                memcpy(sample.chunks.data() + previous_chunk + 4, headers.data() + p, bytes);
            }
            p += bytes;
        }
        require(sample.frames > 0 && sample.rate >= 8000 && sample.rate <= 96000 && sample.channels >= 1 && sample.channels <= 2,
                "Unsupported audio sample rate, channel count, or length.");
        require(sample.offset <= u32(bank.header.data() + 20)
                && (bank.samples.empty() || sample.offset >= bank.samples.back().offset), "Invalid audio sample offset.");
        bank.samples.push_back(sample);
    }
    require(p == headers.size(), "Audio sample table has trailing data.");
    require(ns >= uint64_t(count) * 4, "Audio bank name table is missing.");
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t offset = u32(bank.names.data() + i * 4);
        require(offset >= count * 4 && offset < ns && memchr(bank.names.data() + offset, 0, ns - offset), "Audio bank contains an invalid sample name.");
    }
    return bank;
}
uint64_t audio_estimate(const Bank& bank, bool music) {
    uint64_t bytes = bank.offset + bank.header.size() + bank.names.size() + bank.samples.size() * 64;
    for (const auto& sample : bank.samples) {
        if (music) bytes += (uint64_t(sample.frames) * (sample.channels == 1 ? 96000 : 192000) / sample.rate + 7) / 8 + 16384;
        else bytes += ((uint64_t(sample.frames) + 255) / 256) * 140 * sample.channels + 31;
        bytes += sample.chunks.size();
    }
    return bytes;
}
namespace {
void encode(AudioReader& reader, const Sample& sample, const std::string& path, bool music, const Progress& progress) {
    AtomicFile output(path); uint64_t done = 0; int16_t pcm[4096 * 2];
    if (music) {
        std::unique_ptr<lame_global_flags, int(*)(lame_global_flags*)> encoder(lame_init(), lame_close);
        require(bool(encoder), "Could not initialize music conversion.");
        auto* l = encoder.get();
        lame_set_in_samplerate(l, int(sample.rate)); lame_set_out_samplerate(l, int(sample.rate));
        lame_set_num_channels(l, int(sample.channels)); lame_set_brate(l, sample.channels == 1 ? 96 : 192);
        lame_set_quality(l, 2); lame_set_mode(l, sample.channels == 1 ? MONO : JOINT_STEREO);
        lame_set_bWriteVbrTag(l, 0);
        require(lame_init_params(l) >= 0 && lame_get_out_samplerate(l) == int(sample.rate), "Music uses an unsupported sample rate.");
        uint8_t encoded[16384];
        while (done < sample.frames) {
            unsigned n = unsigned(std::min<uint64_t>(4096, sample.frames - done)); reader.read(pcm, n);
            int bytes = sample.channels == 2
                ? lame_encode_buffer_interleaved(l, pcm, int(n), encoded, sizeof(encoded))
                : lame_encode_buffer(l, pcm, pcm, int(n), encoded, sizeof(encoded));
            require(bytes >= 0, "Music encoder failed."); output.file->write(encoded, size_t(bytes)); done += n;
            if (progress) progress({"Preparing music", path, done, sample.frames});
        }
        int bytes = lame_encode_flush(l, encoded, sizeof(encoded));
        require(bytes >= 0, "Music encoder could not finish the stream."); output.file->write(encoded, size_t(bytes));
    } else {
        int16_t history[2][2] = {}; uint8_t encoded[16 * 140 * 2];
        while (done < sample.frames) {
            unsigned n = unsigned(std::min<uint64_t>(4096, sample.frames - done)); reader.read(pcm, n);
            unsigned bytes = 0;
            for (unsigned start = 0; start < n; start += 256) {
                for (unsigned channel = 0; channel < sample.channels; ++channel) {
                    fadpcm_block(pcm + size_t(start) * sample.channels + channel, sample.channels,
                                 std::min(256u, n - start), history[channel], encoded + bytes);
                    bytes += 140;
                }
            }
            output.file->write(encoded, bytes);
            done += n;
            if (progress) progress({"Preparing sounds", path, done, sample.frames});
        }
    }
    output.commit(progress);
}
}
void convert_bank(const Bank& bank, const std::string& output, const std::string& cache,
                  const Hash& source, bool music, const Progress& progress) {
    require(bank.mode == 15, "Expected an original Vorbis audio bank.");
    directories(cache);
    auto reader = audio_reader(bank);
    std::vector<std::string> encoded_paths; std::vector<uint32_t> lengths;
    const std::string policy = music ? "mpeg-lame3100-q2-cbr-v1" : "fadpcm-search-v1";
    for (size_t i = 0; i < bank.samples.size(); ++i) {
        char name[32]; snprintf(name, sizeof(name), "/%05u.encoded", unsigned(i));
        auto path = cache + name;
        auto subprogress = [&](const Status& value) {
            if (!progress) return;
            auto status = value; status.item = output; status.file = unsigned(i + 1); status.files = unsigned(bank.samples.size()); progress(status);
        };
        if (!reusable(path, path + ".stamp", policy + ":" + std::to_string(i), source, subprogress)) {
            reader->select(unsigned(i)); encode(*reader, bank.samples[i], path, music, subprogress);
            record(path, path + ".stamp", policy + ":" + std::to_string(i), source, subprogress);
        }
        uint64_t bytes = size(path); require(bytes && bytes <= INT32_MAX, "Encoded audio stream has an invalid length.");
        if (!music) require(bytes == ((uint64_t(bank.samples[i].frames) + 255) / 256) * 140 * bank.samples[i].channels, "Sound effect is incomplete.");
        else { File f(path, "rb"); uint8_t sync[2]; f.read(sync, 2); require(sync[0] == 255 && (sync[1] & 0xe0) == 0xe0, "Music stream has no MPEG header."); }
        encoded_paths.push_back(path); lengths.push_back(uint32_t(bytes));
    }
    reader.reset();
    Bytes headers; uint64_t data_size = 0;
    for (size_t i = 0; i < bank.samples.size(); ++i) {
        const auto& sample = bank.samples[i];
        require(data_size / 32 <= 0x7ffffff, "Converted audio bank is too large.");
        uint64_t packed = (sample.packed & ~((uint64_t(0x7ffffff) << 7) | 1)) | (data_size / 32 << 7) | (sample.chunks.empty() ? 0 : 1);
        size_t off = headers.size(); headers.resize(off + 8); put64(headers.data() + off, packed);
        headers.insert(headers.end(), sample.chunks.begin(), sample.chunks.end());
        data_size = (data_size + lengths[i] + 31) & ~uint64_t(31);
    }
    uint64_t fsb_size = 60 + headers.size() + bank.names.size() + data_size;
    int64_t delta = int64_t(fsb_size) - bank.length;
    require(int64_t(bank.file_size) + delta <= INT32_MAX && fsb_size <= INT32_MAX, "Converted bank exceeds the supported file size.");
    Bytes prefix = bank.prefix, header = bank.header;
    for (auto ancestor : bank.ancestors) {
        int64_t n = u32(prefix.data() + ancestor + 4) + delta;
        require(n >= 0 && n <= INT32_MAX, "Invalid converted bank chunk length."); put32(prefix.data() + ancestor + 4, uint32_t(n));
    }
    put32(prefix.data() + bank.sndh + 16, uint32_t(fsb_size));
    put32(header.data() + 12, uint32_t(headers.size())); put32(header.data() + 20, uint32_t(data_size)); put32(header.data() + 24, music ? 11 : 16);
    AtomicFile out(output);
    out.file->write(prefix.data(), prefix.size()); out.file->write(header.data(), header.size());
    out.file->write(headers.data(), headers.size()); out.file->write(bank.names.data(), bank.names.size());
    const uint8_t zero[32] = {};
    for (size_t i = 0; i < encoded_paths.size(); ++i) {
        File in(encoded_paths[i], "rb"); copy_range(in, *out.file, lengths[i], progress);
        out.file->write(zero, (32 - lengths[i] % 32) % 32);
        if (progress) progress({"Packing audio", output, i + 1, encoded_paths.size()});
    }
    File original(bank.path, "rb"); original.seek(uint64_t(bank.offset) + bank.length);
    copy_range(original, *out.file, bank.file_size - bank.offset - bank.length, progress);
    out.commit(progress);
    Bank checked = read_bank(output);
    require(checked.names == bank.names && checked.samples.size() == bank.samples.size(), "Converted audio bank metadata changed unexpectedly.");
    for (size_t i = 0; i < checked.samples.size(); ++i)
        require(checked.samples[i].frames == bank.samples[i].frames && checked.samples[i].rate == bank.samples[i].rate
                && checked.samples[i].channels == bank.samples[i].channels && checked.samples[i].chunks == bank.samples[i].chunks,
                "Converted audio sample metadata changed unexpectedly.");
}
}
