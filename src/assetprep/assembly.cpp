#include "prep.h"
#include <algorithm>
#include <array>
#include <cstring>
#include "cli_tables.h"

namespace prep {
namespace {
struct Identity { std::string name; std::array<unsigned, 4> version; };
struct Assembly { Identity identity; std::vector<Identity> refs; };
Assembly assembly(const std::string& path) {
    auto data = read_file(path, 32 * 1024 * 1024);
    auto bounds = [&](uint64_t off, uint64_t n) { require(off <= data.size() && n <= data.size() - off, "Assembly is truncated: " + path); };
    auto word = [&](size_t off) { bounds(off, 2); return u16(data.data() + off); };
    auto dword = [&](size_t off) { bounds(off, 4); return u32(data.data() + off); };
    auto text = [&](size_t off, size_t end) {
        require(off < end && end <= data.size(), "Assembly string is out of bounds.");
        auto* p = static_cast<const uint8_t*>(memchr(data.data() + off, 0, end - off));
        require(p != nullptr, "Assembly string is unterminated.");
        return std::string(reinterpret_cast<const char*>(data.data() + off), p - data.data() - off);
    };
    require(word(0) == 0x5a4d, "Use the original Celeste.exe and FNA.dll from Celeste 1.4.0.0.");
    size_t pe = dword(0x3c); require(dword(pe) == 0x4550, "Not a supported game assembly.");
    unsigned sections = word(pe + 6), optional = word(pe + 20); size_t opt = pe + 24, sb = opt + optional;
    unsigned magic = word(opt); require(magic == 0x10b || magic == 0x20b, "Unknown executable format.");
    size_t dd = opt + (magic == 0x10b ? 96 : 112);
    require(optional >= dd - opt + 15 * 8 && sections > 0 && sections <= 96, "Invalid executable header.");
    bounds(sb, uint64_t(sections) * 40);
    auto rva = [&](uint32_t address) -> size_t {
        for (unsigned i = 0; i < sections; ++i) {
            size_t s = sb + i * 40; uint32_t va = dword(s + 12), raw = dword(s + 16);
            if (address >= va && uint64_t(address) < uint64_t(va) + raw) {
                uint64_t off = uint64_t(dword(s + 20)) + address - va; bounds(off, 1); return size_t(off);
            }
        }
        throw Error("Assembly points outside the file: " + path);
    };
    size_t cli = rva(dword(dd + 14 * 8)), md = rva(dword(cli + 8));
    require(dword(md) == 0x424a5342, "Managed assembly metadata is missing.");
    uint32_t version_length = dword(md + 12); require(version_length < 1024, "Invalid assembly runtime version.");
    size_t p = md + 16 + ((version_length + 3) & ~3u) + 2;
    unsigned streams = word(p); p += 2; require(streams <= 32, "Invalid assembly stream count.");
    size_t strings = 0, strings_end = 0, table = 0, table_end = 0;
    for (unsigned i = 0; i < streams; ++i) {
        uint64_t off = uint64_t(md) + dword(p), len = dword(p + 4); bounds(off, len);
        auto name = text(p + 8, std::min(data.size(), p + 40));
        if (name == "#Strings") { strings = size_t(off); strings_end = size_t(off + len); }
        if (name == "#~" || name == "#-") { table = size_t(off); table_end = size_t(off + len); }
        p += 8 + ((name.size() + 4) & ~size_t(3));
    }
    require(strings && table && table_end - table >= 24, "Assembly tables are missing.");
    unsigned heaps = data[table + 6]; unsigned widths[3] = {heaps & 1 ? 4u : 2u, heaps & 2 ? 4u : 2u, heaps & 4 ? 4u : 2u};
    uint64_t valid = u64(data.data() + table + 8); uint32_t rows[64] = {};
    p = table + 24;
    for (unsigned i = 0; i < 64; ++i) if ((valid >> i) & 1) { rows[i] = dword(p); p += 4; }
    auto width = [&](unsigned column) {
        if (column < 16) return column;
        if (column < 19) return widths[column - 16];
        if (column < 0x200) return rows[column - 0x100] >= 65536 ? 4u : 2u;
        auto* list = cli_coded[column - 0x200]; uint32_t largest = 0;
        for (unsigned i = 1; i < 24 && list[i]; ++i) largest = std::max(largest, rows[list[i] - 1]);
        return largest >= (1u << (16 - list[0])) ? 4u : 2u;
    };
    auto index = [&](size_t off, unsigned bytes) { return bytes == 4 ? dword(off) : uint32_t(word(off)); };
    Assembly result;
    require(rows[32] == 1, "Expected one assembly identity.");
    for (unsigned t = 0; t <= 35; ++t) {
        unsigned length = 0; for (unsigned c : cli_columns[t]) if (c) length += width(c);
        require(p <= table_end && uint64_t(rows[t]) * length <= table_end - p, "Assembly table runs past its stream.");
        if (t == 32 || t == 35) {
            for (unsigned row = 0; row < rows[t]; ++row) {
                size_t pos = p + row * length; Identity id;
                size_t v = pos + (t == 32 ? 4 : 0);
                for (unsigned j = 0; j < 4; ++j) id.version[j] = word(v + j * 2);
                size_t n = pos + (t == 32 ? 16 : 12) + widths[2];
                uint32_t str = index(n, widths[0]);
                require(str < strings_end - strings, "Assembly name is outside the string heap.");
                id.name = text(strings + str, strings_end);
                if (t == 32) result.identity = id; else result.refs.push_back(id);
            }
        }
        p += size_t(rows[t]) * length;
    }
    return result;
}
}
void validate_install(const std::string& source) {
    const std::array<unsigned, 4> fna_version = {{21, 3, 5, 0}}, clr = {{4, 0, 0, 0}};
    auto game = assembly(source + "/Celeste.exe"), fna = assembly(source + "/FNA.dll");
    require(game.identity.name == "Celeste" && fna.identity.name == "FNA" && fna.identity.version == fna_version,
            "Use unmodified Celeste 1.4.0.0 with FNA 21.3.5. Restore the original files if Everest is installed.");
    bool has_fna = false, has_clr = false;
    for (const auto& ref : game.refs) {
        if (ref.name == "FNA") has_fna = ref.version == fna_version;
        if (ref.name == "mscorlib") has_clr = ref.version == clr;
    }
    bool fna_clr = false;
    for (const auto& ref : fna.refs) if (ref.name == "mscorlib") fna_clr = ref.version == clr;
    for (const auto* a : {&game, &fna}) for (const auto& ref : a->refs) {
        for (const char* prefix : {"MonoMod", "Celeste.Mod", "System.Runtime", "System.Private.CoreLib", "netstandard", "Mono.Cecil", "YamlDotNet"})
            require(ref.name.compare(0, strlen(prefix), prefix) != 0,
                    "This copy is modified by Everest or uses an unsupported runtime. Copy the original game files.");
    }
    require(has_fna && has_clr && fna_clr, "Celeste.exe or FNA.dll uses an unsupported runtime or FNA version.");
    auto game_bytes = read_file(source + "/Celeste.exe", 32 * 1024 * 1024);
    const uint8_t version[] = {0x17, 0x1a, 0x16, 0x16, 0x73};
    require(std::search(game_bytes.begin(), game_bytes.end(), version, version + sizeof(version)) != game_bytes.end(),
            "This Celeste version is not supported. Use Celeste 1.4.0.0.");
    for (const char* file : {"gamecontrollerdb.txt", "Content/Graphics/Portraits.xml",
                           "Content/Graphics/Atlases/Gameplay0.data", "Content/Graphics/Atlases/Gameplay.meta",
                           "Content/Graphics/Atlases/Portraits.meta", "Content/Maps/9-Core.bin", "Content/Maps/LostLevels.bin",
                           "Content/FMOD/Desktop/ui.bank", "Content/FMOD/Desktop/sfx.bank", "Content/FMOD/Desktop/dlc_sfx.bank",
                           "Content/FMOD/Desktop/music.bank", "Content/FMOD/Desktop/dlc_music.bank",
                           "Content/FMOD/Desktop/Master Bank.bank", "Content/FMOD/Desktop/Master Bank.strings.bank", "Content/Dialog/english.txt"})
        require(exists(source + "/" + file) && size(source + "/" + file) > 0, std::string("The game copy is incomplete. Missing or empty: ") + file);
}
}
