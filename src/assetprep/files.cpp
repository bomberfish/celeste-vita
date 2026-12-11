#include "prep.h"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>
#ifdef __vita__
#include <psp2/io/dirent.h>
#include <psp2/io/fcntl.h>
#include <psp2/io/stat.h>
#endif

namespace prep {
uint16_t u16(const uint8_t* p) { return p[0] | uint16_t(p[1]) << 8; }
uint32_t u32(const uint8_t* p) { return u16(p) | uint32_t(u16(p + 2)) << 16; }
uint64_t u64(const uint8_t* p) { return u32(p) | uint64_t(u32(p + 4)) << 32; }
void put16(uint8_t* p, uint16_t n) { p[0] = n; p[1] = n >> 8; }
void put32(uint8_t* p, uint32_t n) { put16(p, n); put16(p + 2, n >> 16); }
void put64(uint8_t* p, uint64_t n) { put32(p, n); put32(p + 4, n >> 32); }
void require(bool ok, const std::string& message) { if (!ok) throw Error(message); }
bool exists(const std::string& path) { struct stat st; return stat(path.c_str(), &st) == 0; }
uint64_t size(const std::string& path) {
    struct stat st;
    require(stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 0,
            "Cannot read file: " + path);
    return uint64_t(st.st_size);
}
void directories(const std::string& path) {
    for (size_t p = 0; p <= path.size(); ++p) {
        if (p != path.size() && path[p] != '/') continue;
        const auto part = path.substr(0, p);
        if (part.empty() || part.back() == ':') continue;
        if (mkdir(part.c_str(), 0777) != 0 && errno != EEXIST)
            throw Error("Cannot create folder: " + part);
        struct stat st;
        require(stat(part.c_str(), &st) == 0 && S_ISDIR(st.st_mode), "Not a folder: " + part);
    }
}
static void walk(const std::string& root, const std::string& rel, std::vector<std::string>& out, unsigned depth) {
    require(depth < 32 && out.size() < 20000, "Content folder has too many files or subfolders.");
    auto path = root + (rel.empty() ? "" : "/" + rel);
#ifdef __vita__
    // Read name and type together without a second metadata lookup per entry.
    SceUID raw = sceIoDopen(path.c_str());
    require(raw >= 0, "Cannot open folder: " + path);
    struct Directory { SceUID id; ~Directory() { sceIoDclose(id); } } dir{raw};
    for (;;) {
        SceIoDirent entry = {};
        int rc = sceIoDread(raw, &entry);
        require(rc >= 0, "Cannot read folder: " + path);
        if (!rc) break;
        std::string name = entry.d_name;
#else
    DIR* raw = opendir(path.c_str());
    require(raw != nullptr, "Cannot open folder: " + path);
    std::unique_ptr<DIR, int(*)(DIR*)> dir(raw, closedir);
    while (auto* entry = readdir(dir.get())) {
        std::string name = entry->d_name;
#endif
        if (name.empty() || name[0] == '.') continue; // Finder/AppleDouble and VCS files are not assets.
        require(name.find_first_of("\\\r\n\t:") == std::string::npos,
                "Unsupported filename in Content: " + name);
        std::string child = rel.empty() ? name : rel + "/" + name;
        require(child.size() < 512, "Content filename is too long.");
#ifdef __vita__
        const bool is_dir = SCE_S_ISDIR(entry.d_stat.st_mode);
        const bool is_file = SCE_S_ISREG(entry.d_stat.st_mode);
#else
        struct stat st;
        const int inspected = lstat((root + "/" + child).c_str(), &st);
        require(inspected == 0, "Cannot inspect " + child + ": " + strerror(errno));
        const bool is_dir = S_ISDIR(st.st_mode), is_file = S_ISREG(st.st_mode);
#endif
        if (is_dir) walk(root, child, out, depth + 1);
        else {
            require(is_file, "Content must contain regular files, not links: " + child);
            require(out.size() < 20000, "Content folder has too many files.");
            out.push_back(child);
        }
    }
}
std::vector<std::string> files_under(const std::string& root) {
    std::vector<std::string> out; walk(root, "", out, 0);
    std::sort(out.begin(), out.end()); return out;
}
File::File(const std::string& path, const char* mode) {
    f = fopen(path.c_str(), mode);
#ifdef __vita__
    if (!f) {
        int error = errno;
        int native = sceIoOpen(path.c_str(), SCE_O_RDONLY, 0);
        SceIoStat st = {}; int stat_rc = sceIoGetstat(path.c_str(), &st);
        if (native >= 0) sceIoClose(native);
        char detail[96]; snprintf(detail, sizeof(detail), " (native open=%08x stat=%08x)", unsigned(native), unsigned(stat_rc));
        throw Error("Cannot open " + path + ": " + strerror(error) + detail);
    }
#endif
    require(f != nullptr, "Cannot open " + path + ": " + strerror(errno));
#ifdef __vita__
    // Vita newlib defaults to 1 KiB, turning each bulk copy into many syscalls.
    if (setvbuf(f, nullptr, _IOFBF, 65536) != 0) {
        fclose(f);
        f = nullptr;
        throw Error("Cannot allocate file buffer: " + path);
    }
#endif
}
File::~File() { if (f) fclose(f); }
void File::seek(uint64_t offset) {
    require(offset <= INT32_MAX, "Setup supports individual files smaller than 2 GB.");
    require(fseek(f, long(offset), SEEK_SET) == 0, "File seek failed.");
}
uint64_t File::tell() { long n = ftell(f); require(n >= 0, "File position failed."); return uint64_t(n); }
void File::read(void* data, size_t bytes) { require(!bytes || fread(data, 1, bytes, f) == bytes, "File is truncated or unreadable."); }
void File::write(const void* data, size_t bytes) {
    require(!bytes || fwrite(data, 1, bytes, f) == bytes, "Could not write file. Check free space on the memory card.");
    written.crc = crc32(written.crc, static_cast<const uint8_t*>(data), uInt(bytes));
    written.size += bytes;
}
void File::close() { FILE* old = f; f = nullptr; require(fclose(old) == 0, "Could not finish writing file."); }
Bytes read_file(const std::string& path, size_t limit) {
    auto n = size(path); require(n <= limit, "File is too large: " + path);
    Bytes data(size_t(n), 0); File f(path, "rb"); f.read(data.data(), data.size()); return data;
}
AtomicFile::AtomicFile(const std::string& destination) : path(destination), temporary(destination + ".prep-part") {
    const auto slash = path.find_last_of('/');
    if (slash != std::string::npos) directories(path.substr(0, slash));
    // Recover a Vita replacement interrupted between the two renames.
    if (!exists(path) && exists(path + ".prep-previous"))
        require(rename((path + ".prep-previous").c_str(), path.c_str()) == 0, "Cannot recover previous file: " + path);
    file.reset(new File(temporary, "wb"));
}
AtomicFile::~AtomicFile() { file.reset(); if (!temporary.empty()) remove(temporary.c_str()); }
void AtomicFile::commit(const Progress& progress) {
    const Hash expected = file->written;
    require(fflush(file->f) == 0, "Could not flush output.");
    // newlib's fsync is not implemented on every Vita storage backend; fclose
    // and the following full readback remain mandatory on all platforms.
    file->close(); file.reset();
    require(hash_file(temporary, progress) == expected, "Converted file failed readback: " + path);
    if (rename(temporary.c_str(), path.c_str()) != 0) {
        require(exists(path), "Cannot publish converted file: " + path);
        const auto previous = path + ".prep-previous";
        require(!exists(previous) || remove(previous.c_str()) == 0, "Cannot clear old conversion backup.");
        require(rename(path.c_str(), previous.c_str()) == 0, "Cannot preserve previous converted file.");
        if (rename(temporary.c_str(), path.c_str()) != 0) {
            rename(previous.c_str(), path.c_str());
            throw Error("Cannot publish converted file; previous copy retained: " + path);
        }
    }
    // A previous run may have published successfully before being interrupted
    // during backup removal, including on systems with replace-by-rename.
    remove((path + ".prep-previous").c_str());
    temporary.clear();
}
void copy_range(File& from, File& to, uint64_t length, const Progress& progress) {
    uint8_t buffer[65536]; uint64_t done = 0;
    while (done < length) {
        size_t n = size_t(std::min<uint64_t>(sizeof(buffer), length - done));
        from.read(buffer, n); to.write(buffer, n); done += n;
        if (progress) progress({"Copying", "", done, length});
    }
}
Hash hash_file(const std::string& path, const Progress& progress) {
    Hash hash; const auto length = size(path); File f(path, "rb"); uint8_t buffer[65536];
    while (hash.size < length) {
        size_t n = size_t(std::min<uint64_t>(sizeof(buffer), length - hash.size));
        f.read(buffer, n); hash.crc = crc32(hash.crc, buffer, uInt(n)); hash.size += n;
        if (progress) progress({"Checking files", path, hash.size, length});
    }
    require(fgetc(f.f) == EOF && !ferror(f.f), "File changed while being checked: " + path);
    return hash;
}
std::string hash_text(const Hash& hash) {
    char out[64]; snprintf(out, sizeof(out), "%llu %08x", (unsigned long long)hash.size, hash.crc); return out;
}
void write_atomic(const std::string& path, const Bytes& bytes) {
    AtomicFile out(path); out.file->write(bytes.data(), bytes.size()); out.commit();
    require(read_file(path, bytes.size()) == bytes, "Output readback failed: " + path);
}
void write_atomic(const std::string& path, const std::string& text) { write_atomic(path, Bytes(text.begin(), text.end())); }
bool reusable(const std::string& output, const std::string& stamp, const std::string& policy,
              const Hash& source, const Progress& progress) {
    if (!exists(output) || !exists(stamp)) return false;
    try {
        auto data = read_file(stamp, 1024);
        std::istringstream in(std::string(data.begin(), data.end()));
        std::string version, key, src, dst;
        std::getline(in, version); std::getline(in, key); std::getline(in, src); std::getline(in, dst);
        if (version != "CVAS1" || key != policy || src != hash_text(source)) return false;
        bool match = dst == hash_text(hash_file(output, progress));
        if (match) remove((output + ".prep-previous").c_str());
        return match;
    } catch (const Paused&) { throw; } catch (const Error&) { return false; }
}
void record(const std::string& output, const std::string& stamp, const std::string& policy,
            const Hash& source, const Progress& progress) {
    write_atomic(stamp, "CVAS1\n" + policy + "\n" + hash_text(source) + "\n" + hash_text(hash_file(output, progress)) + "\n");
}
}
