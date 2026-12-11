#include "prep.h"
#include <cstring>

namespace prep {

unsigned stream_large_music(Bank& bank) {
    std::vector<size_t> changes;
    const uint64_t resident_limit = 2 * 1024 * 1024;
    std::function<void(uint64_t, uint64_t, unsigned)> walk;
    walk = [&](uint64_t start, uint64_t end, unsigned depth) {
        require(depth < 16, "Audio bank nesting is too deep.");
        for (uint64_t p = start; p + 8 <= end;) {
            require(p + 8 <= bank.prefix.size(), "Audio bank metadata is truncated.");
            const auto* header = bank.prefix.data() + p;
            uint32_t length = u32(header + 4);
            uint64_t body = p + 8, stop = body + length;
            require(stop <= end, "Audio bank chunk is truncated.");
            if (!memcmp(header, "SND ", 4)) {
                require(body <= bank.offset && stop >= uint64_t(bank.offset) + bank.length,
                        "Invalid bank sample-data boundary.");
            } else {
                require(stop <= bank.prefix.size(), "Audio bank metadata extends into sample data.");
                if (!memcmp(header, "LIST", 4)) {
                    require(length >= 4, "Audio bank list is truncated.");
                    walk(body + 4, stop, depth + 1);
                } else if (!memcmp(header, "WAV ", 4)) {
                    require(length == 30, "Unsupported music wave metadata.");
                    const auto* wave = bank.prefix.data() + body;
                    uint32_t index = u32(wave + 22), mode = u32(wave + 26);
                    require(u32(wave + 16) == 12 && u16(wave + 20) == 0
                            && index < bank.samples.size() && (mode == 0 || mode == 2),
                            "Unsupported music wave layout or loading mode.");
                    const auto& sample = bank.samples[index];
                    uint64_t bytes = ((uint64_t(sample.frames) + 255) / 256) * 140 * sample.channels;
                    // Load type 2 streams the wave. City otherwise keeps three
                    // 11-MiB FADPCM tracks resident in the fixed audio pool.
                    if (mode == 0 && bytes > resident_limit)
                        changes.push_back(size_t(body + 26));
                }
            }
            p = stop + (length & 1);
        }
    };
    walk(12, bank.file_size, 0);
    for (auto offset : changes)
        put32(bank.prefix.data() + offset, 2);
    return unsigned(changes.size());
}

}
