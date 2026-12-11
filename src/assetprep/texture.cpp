#include "prep.h"
#include <algorithm>
#include <cstring>
#define STB_DXT_IMPLEMENTATION
#define STB_DXT_STATIC
#include "../../tools/atlasconv/stb_dxt.h"

namespace prep {
namespace {
struct Input {
    File file;
    uint8_t buffer[65536];
    size_t position = 0, end = 0;
    explicit Input(const std::string& path) : file(path, "rb") {}
    uint8_t byte() {
        if (position == end) {
            end = fread(buffer, 1, sizeof(buffer), file.f); position = 0;
            require(end > 0, "Texture data is truncated.");
        }
        return buffer[position++];
    }
};
}
void texture(const std::string& input, const std::string& output, bool half, const Progress& progress) {
    Input in(input); uint8_t header[64] = {};
    for (unsigned i = 0; i < 9; ++i) header[i] = in.byte();
    unsigned w = u32(header), h = u32(header + 4), alpha = header[8];
    require(w && h && w <= 4096 && h <= 4096 && alpha <= 1,
            "Texture has an unsupported size or format: " + input);
    const size_t count = size_t(w) * h;
    Bytes pixels(count * 4);
    bool opaque = true, premultiplied = true;
    size_t done = 0, runs = 0;
    while (done < count) {
        unsigned run = in.byte(); require(run > 0, "Texture contains an empty pixel run.");
        uint8_t a = alpha ? in.byte() : 255, b = 0, g = 0, r = 0;
        if (a) { b = in.byte(); g = in.byte(); r = in.byte(); }
        opaque &= a == 255;
        premultiplied &= r <= a && g <= a && b <= a;
        // The original decoder ignores the part of a final run beyond the image.
        size_t stop = std::min(count, done + run);
        while (done < stop) {
            uint8_t* p = pixels.data() + done++ * 4;
            p[0] = r; p[1] = g; p[2] = b; p[3] = a;
        }
        if (progress && (++runs & 4095) == 0) progress({"Reading textures", input, done, count});
    }
    if (half && (w > 1 || h > 1)) {
        unsigned nw = std::max(1u, w / 2), nh = std::max(1u, h / 2);
        Bytes small(size_t(nw) * nh * 4);
        for (unsigned y = 0; y < nh; ++y) {
            for (unsigned x = 0; x < nw; ++x) {
                unsigned x1 = std::min(x * 2 + 1, w - 1), y1 = std::min(y * 2 + 1, h - 1);
                for (unsigned c = 0; c < 4; ++c) {
                    unsigned sum = pixels[(size_t(y * 2) * w + x * 2) * 4 + c]
                                 + pixels[(size_t(y * 2) * w + x1) * 4 + c]
                                 + pixels[(size_t(y1) * w + x * 2) * 4 + c]
                                 + pixels[(size_t(y1) * w + x1) * 4 + c];
                    small[(size_t(y) * nw + x) * 4 + c] = uint8_t((sum + 2) / 4);
                }
            }
            if (progress && (y & 31) == 0) progress({"Sizing portraits", input, y, nh});
        }
        pixels.swap(small); w = nw; h = nh;
    }
    unsigned block = opaque ? 8 : 16, bw = (w + 3) / 4, bh = (h + 3) / 4;
    uint32_t payload = bw * bh * block;
    memset(header, 0, sizeof(header)); memcpy(header, "CVTX", 4);
    put16(header + 4, 1); put16(header + 6, 64);
    put32(header + 8, opaque ? 1 : 3);
    put32(header + 12, (alpha ? 1 : 0) | ((bw * 4 != w || bh * 4 != h) ? 2 : 0) | (premultiplied ? 8 : 0));
    put32(header + 16, w); put32(header + 20, h);
    put32(header + 24, bw * 4); put32(header + 28, bh * 4);
    put32(header + 32, 1); put32(header + 36, 64);
    put32(header + 40, payload); put32(header + 44, payload); put32(header + 48, block);
    AtomicFile out(output); out.file->write(header, sizeof(header));
    Bytes row(size_t(bw) * block); uint8_t tile[64];
    for (unsigned y = 0; y < bh; ++y) {
        for (unsigned x = 0; x < bw; ++x) {
            for (unsigned ty = 0; ty < 4; ++ty)
                for (unsigned tx = 0; tx < 4; ++tx)
                    memcpy(tile + (ty * 4 + tx) * 4,
                           pixels.data() + (size_t(std::min(y * 4 + ty, h - 1)) * w + std::min(x * 4 + tx, w - 1)) * 4, 4);
            stb_compress_dxt_block(row.data() + size_t(x) * block, tile, !opaque, STB_DXT_HIGHQUAL);
        }
        out.file->write(row.data(), row.size());
        if (progress) progress({"Preparing textures", input, y + 1, bh});
    }
    out.commit(progress); validate_texture(output);
}
void validate_texture(const std::string& path) {
    File in(path, "rb"); uint8_t h[64]; in.read(h, sizeof(h));
    require(!memcmp(h, "CVTX", 4) && u16(h + 4) == 1 && u16(h + 6) == 64, "Converted texture header is invalid.");
    uint32_t w = u32(h + 16), height = u32(h + 20), format = u32(h + 8), block = format == 1 ? 8 : 16;
    require(w && height && w <= 4096 && height <= 4096 && (format == 1 || format == 3), "Converted texture dimensions are invalid.");
    uint32_t bytes = ((w + 3) / 4) * ((height + 3) / 4) * block;
    require(u32(h + 24) == ((w + 3) / 4) * 4 && u32(h + 28) == ((height + 3) / 4) * 4
            && u32(h + 32) == 1 && u32(h + 36) == 64 && u32(h + 40) == bytes
            && u32(h + 44) == bytes && u32(h + 48) == block && size(path) == bytes + 64,
            "Converted texture is incomplete.");
}
void archive(const std::string& content, const std::vector<std::string>& textures, const Progress& progress) {
    require(!textures.empty(), "No textures were prepared.");
    uint64_t offset = 12;
    std::vector<uint32_t> lengths;
    for (const auto& rel : textures) {
        require(rel.size() < 65536, "Texture path is too long.");
        validate_texture(content + "/" + rel);
        lengths.push_back(uint32_t(size(content + "/" + rel)));
        offset += 10 + rel.size();
    }
    offset = (offset + 3) & ~uint64_t(3);
    Bytes index(size_t(offset), 0); memcpy(index.data(), "CVPK", 4);
    put16(index.data() + 4, 1); put32(index.data() + 8, uint32_t(textures.size()));
    size_t p = 12;
    for (size_t i = 0; i < textures.size(); ++i) {
        const auto& rel = textures[i]; put16(index.data() + p, uint16_t(rel.size())); p += 2;
        memcpy(index.data() + p, rel.data(), rel.size()); p += rel.size();
        require(offset + lengths[i] <= INT32_MAX, "Texture archive is too large.");
        put32(index.data() + p, uint32_t(offset)); put32(index.data() + p + 4, lengths[i]); p += 8;
        offset = (offset + lengths[i] + 3) & ~uint64_t(3);
    }
    AtomicFile out(content + "/cvtx.pak"); out.file->write(index.data(), index.size());
    const uint8_t zero[4] = {};
    for (size_t i = 0; i < textures.size(); ++i) {
        File in(content + "/" + textures[i], "rb"); copy_range(in, *out.file, lengths[i], progress);
        if (i + 1 < textures.size()) out.file->write(zero, (4 - lengths[i] % 4) % 4);
        if (progress) progress({"Packing textures", textures[i], i + 1, textures.size()});
    }
    out.commit(progress);
}
}
