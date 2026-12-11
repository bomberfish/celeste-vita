#include "prep.h"
#include "tinyxml2.h"
#include <algorithm>
#include <cstring>

namespace prep {
Portraits portraits(const std::string& input) {
    auto bytes = read_file(input, 2 * 1024 * 1024);
    tinyxml2::XMLDocument document;
    require(document.Parse(reinterpret_cast<const char*>(bytes.data()), bytes.size()) == tinyxml2::XML_SUCCESS,
            "Portraits.xml is damaged or incomplete.");
    auto* root = document.RootElement(); require(root != nullptr, "Portraits.xml has no root element.");
    Portraits result;
    for (auto* sprite = root->FirstChildElement(); sprite; sprite = sprite->NextSiblingElement()) {
        const char* raw = sprite->Attribute("path"); std::string path = raw ? raw : "";
        if (path.empty() || path.back() != '/' || path.find('/') != path.size() - 1) continue;
        path.pop_back(); require(!path.empty() && path[0] != '.' && path.find_first_of("\\:\r\n") == std::string::npos, "Invalid portrait path.");
        result.directories.insert(path);
        int original = 160;
        if (sprite->Attribute("size"))
            require(sprite->QueryIntAttribute("size", &original) == tinyxml2::XML_SUCCESS && original > 0,
                    "Portrait size must be a positive number.");
        sprite->SetAttribute("size", std::max(1, original / 2));
    }
    require(!result.directories.empty(), "Portrait definitions are missing. Copy the complete original Content folder.");
    tinyxml2::XMLPrinter printer; document.Print(&printer);
    result.xml.assign(printer.CStr(), printer.CStr() + printer.CStrSize() - 1);
    return result;
}
bool halve_texture(const std::string& rel, const Portraits& config) {
    static const std::set<std::string> meshes = {
        "mountain_0", "mountain_1", "mountain_2", "buildings_0", "buildings_1", "buildings_2",
        "skybox_0", "skybox_1", "skybox_2", "moon", "fog", "space", "spacestars", "starstream"
    };
    const std::string mountain = "Graphics/Atlases/Mountain/", portrait = "Graphics/Atlases/Portraits/";
    if (rel.compare(0, mountain.size(), mountain) == 0 && rel.size() > mountain.size() + 5)
        return meshes.count(rel.substr(mountain.size(), rel.size() - mountain.size() - 5)) != 0;
    if (rel.compare(0, portrait.size(), portrait) != 0) return false;
    auto slash = rel.find('/', portrait.size());
    return slash != std::string::npos && config.directories.count(rel.substr(portrait.size(), slash - portrait.size())) != 0;
}
Bytes portrait_meta(const Bytes& input, const std::set<std::string>& directories) {
    Bytes out = input; size_t p = 4;
    auto need = [&](size_t n) { require(p <= out.size() && n <= out.size() - p, "Portraits.meta is truncated."); };
    auto string = [&]() {
        uint32_t length = 0; unsigned shift = 0;
        for (;;) {
            need(1); unsigned b = out[p++];
            require(shift < 28 || b <= 15, "Invalid portrait string length.");
            length |= (b & 127u) << shift;
            if (!(b & 128)) break;
            shift += 7; require(shift <= 28, "Invalid portrait string length.");
        }
        need(length); std::string result(reinterpret_cast<const char*>(out.data() + p), length); p += length;
        std::replace(result.begin(), result.end(), '\\', '/'); return result;
    };
    string(); need(6); p += 4;
    int pages = int16_t(u16(out.data() + p)); p += 2; require(pages >= 0, "Invalid portrait page count.");
    for (int page = 0; page < pages; ++page) {
        string(); need(2); int count = int16_t(u16(out.data() + p)); p += 2;
        require(count >= 0, "Invalid portrait sprite count.");
        for (int sprite = 0; sprite < count; ++sprite) {
            auto name = string(); auto slash = name.find('/'); need(16);
            if (slash != std::string::npos && directories.count(name.substr(0, slash))) {
                for (int c = 0; c < 8; ++c) {
                    int v = int16_t(u16(out.data() + p + c * 2));
                    int half = v == 0 ? 0 : (v > 0 ? std::max(1, v / 2) : -std::max(1, -v / 2));
                    put16(out.data() + p + c * 2, uint16_t(half));
                }
            }
            p += 16;
        }
    }
    require(p == out.size(), "Portraits.meta contains an unsupported layout.");
    return out;
}
}
