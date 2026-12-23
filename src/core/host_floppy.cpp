#include "host_floppy.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>

namespace fs = std::filesystem;

namespace wst {

namespace {

constexpr unsigned kSectors = 1440, kSectorsPerCluster = 2, kReserved = 1, kFats = 2, kSectorsPerFat = 3;
constexpr unsigned kRootEntries = 112, kRootSectors = kRootEntries * 32 / 512;
constexpr unsigned kDataStart = kReserved + kFats * kSectorsPerFat + kRootSectors;
constexpr unsigned kClusters = (kSectors - kDataStart) / kSectorsPerCluster;
constexpr unsigned kClusterBytes = kSectorsPerCluster * 512;

struct Image {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(kSectors * 512, 0);
    std::vector<std::uint16_t> fat = std::vector<std::uint16_t>(kClusters + 2, 0);
    unsigned nextCluster = 2;
    std::string error;

    Image() { fat[0] = 0xFF9; fat[1] = 0xFFF; }

    // Allocates a chain holding `size` bytes (at least one cluster for directories).
    int allocate(std::size_t size, const std::uint8_t* src) {
        const unsigned n = std::max<std::size_t>(1, (size + kClusterBytes - 1) / kClusterBytes);
        if (nextCluster + n > kClusters + 2) { error = "disk image is full (720K)"; return -1; }
        const unsigned first = nextCluster;
        for (unsigned i = 0; i < n; ++i) {
            const unsigned c = first + i;
            fat[c] = (i + 1 == n) ? 0xFFF : c + 1;
            if (src) {
                const std::size_t off = std::size_t(i) * kClusterBytes;
                const std::size_t len = std::min<std::size_t>(kClusterBytes, size - std::min(size, off));
                if (len) std::copy(src + off, src + off + len, &bytes[(kDataStart + (c - 2) * kSectorsPerCluster) * 512]);
            }
        }
        nextCluster += n;
        return static_cast<int>(first);
    }
    std::uint8_t* clusterPtr(unsigned c) { return &bytes[(kDataStart + (c - 2) * kSectorsPerCluster) * 512]; }
};

void put16(std::uint8_t* p, unsigned v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
void put32(std::uint8_t* p, std::uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (v >> (8 * i)) & 0xFF; }

std::string sanitize(std::string s, std::size_t maxLen) {
    std::string out;
    for (unsigned char c : s) {
        if (c == ' ' ) continue;
        if (std::isalnum(c) || std::strchr("$%'-_@~`!(){}^#&", c)) out += static_cast<char>(std::toupper(c));
        else out += '_';
    }
    if (out.size() > maxLen) out.resize(maxLen);
    return out;
}

struct Entry { std::string name83; std::uint8_t attr; unsigned cluster; std::uint32_t size; };

// Writes a directory (list of entries) either into the fixed root area or into allocated clusters.
void fillDirectory(std::uint8_t* dst, std::size_t capacity, const std::vector<Entry>& entries,
                   std::uint16_t date, std::uint16_t time) {
    std::size_t pos = 0;
    for (const Entry& e : entries) {
        if (pos + 32 > capacity) break;
        std::uint8_t* d = dst + pos;
        std::fill(d, d + 32, 0);
        std::fill(d, d + 11, ' ');
        const auto dot = e.name83.find('.');
        const std::string base = dot == std::string::npos ? e.name83 : e.name83.substr(0, dot);
        const std::string ext = dot == std::string::npos ? "" : e.name83.substr(dot + 1);
        std::copy(base.begin(), base.end(), d);
        std::copy(ext.begin(), ext.end(), d + 8);
        d[11] = e.attr;
        put16(d + 22, time); put16(d + 24, date);
        put16(d + 26, e.cluster); put32(d + 28, e.size);
        pos += 32;
    }
}

void dosStamp(std::uint16_t& date, std::uint16_t& time) {
    std::time_t t = std::time(nullptr);
    std::tm* tm = std::localtime(&t);
    date = static_cast<std::uint16_t>(((tm->tm_year - 80) << 9) | ((tm->tm_mon + 1) << 5) | tm->tm_mday);
    time = static_cast<std::uint16_t>((tm->tm_hour << 11) | (tm->tm_min << 5) | (tm->tm_sec / 2));
}

// Recursively stores `dir`; returns entries for its parent (or root).
bool storeDirectory(Image& img, const fs::path& dir, std::vector<Entry>& out, std::size_t depth,
                    std::map<fs::path, std::string>& names83, std::uint16_t date, std::uint16_t time) {
    std::vector<fs::directory_entry> items;
    std::error_code ec;
    for (const auto& it : fs::directory_iterator(dir, ec)) items.push_back(it);
    std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) { return a.path() < b.path(); });
    std::vector<std::string> used;
    for (const auto& it : items) {
        const std::string host = it.path().filename().string();
        if (host.empty() || host[0] == '.') continue;
        const std::string n83 = mapTo83(host, used);
        used.push_back(n83);
        names83[it.path()] = n83;
        if (it.is_directory(ec)) {
            if (depth >= 6) continue;
            std::vector<Entry> sub;
            if (!storeDirectory(img, it.path(), sub, depth + 1, names83, date, time)) return false;
            const int c = img.allocate(std::max<std::size_t>(1, (sub.size() + 2) * 32), nullptr);
            if (c < 0) return false;
            std::vector<Entry> all{{".", 0x10, static_cast<unsigned>(c), 0}, {"..", 0x10, 0, 0}};
            all.insert(all.end(), sub.begin(), sub.end());
            // allocate may have spanned several clusters (contiguous): directory data written in place.
            fillDirectory(img.clusterPtr(c), std::size_t(std::max<std::size_t>(1, ((sub.size() + 2) * 32 + kClusterBytes - 1) / kClusterBytes)) * kClusterBytes, all, date, time);
            out.push_back({n83, 0x10, static_cast<unsigned>(c), 0});
        } else if (it.is_regular_file(ec)) {
            std::ifstream in(it.path(), std::ios::binary);
            std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const int c = data.empty() ? 0 : img.allocate(data.size(), data.data());
            if (c < 0) return false;
            out.push_back({n83, 0x20, static_cast<unsigned>(c), static_cast<std::uint32_t>(data.size())});
        }
    }
    return true;
}

} // namespace

std::string mapTo83(const std::string& host, const std::vector<std::string>& existing) {
    std::string base = host, ext;
    const auto dot = host.find_last_of('.');
    if (dot != std::string::npos && dot != 0) { base = host.substr(0, dot); ext = host.substr(dot + 1); }
    const std::string e = sanitize(ext, 3);
    std::string b = sanitize(base, 8);
    if (b.empty()) b = "_";
    const bool lossy = sanitize(base, 255) != b || sanitize(ext, 255) != e;
    auto compose = [&](const std::string& bb) { return e.empty() ? bb : bb + "." + e; };
    std::string cand = compose(b);
    for (unsigned n = 1; lossy || std::find(existing.begin(), existing.end(), cand) != existing.end(); ++n) {
        const std::string suffix = "~" + std::to_string(n);
        cand = compose(b.substr(0, 8 - suffix.size()) + suffix);
        if (std::find(existing.begin(), existing.end(), cand) == existing.end()) break;
    }
    return cand;
}

bool buildHostFloppy(const fs::path& root, const HostFloppyOptions& options,
                     std::vector<std::uint8_t>& out, std::string& error) {
    Image img;
    std::uint16_t date, time;
    dosStamp(date, time);
    std::map<fs::path, std::string> names83;
    std::vector<Entry> rootEntries;
    std::error_code ec;
    if (!fs::is_directory(root, ec)) { error = "not a directory: " + root.string(); return false; }

    // \AUTO first so it gets a stable place; copy of the autorun program for TOS-type programs.
    if (options.autoFolder && !options.autorun.empty()) {
        std::ifstream in(options.autorun, std::ios::binary);
        std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in && data.empty()) { error = "cannot read " + options.autorun.string(); return false; }
        const int fc = img.allocate(data.size(), data.data());
        if (fc < 0) { error = img.error; return false; }
        const int dc = img.allocate(96, nullptr);
        if (dc < 0) { error = img.error; return false; }
        std::vector<Entry> sub{{".", 0x10, static_cast<unsigned>(dc), 0}, {"..", 0x10, 0, 0},
                               {"WSTRUN.PRG", 0x20, static_cast<unsigned>(fc), static_cast<std::uint32_t>(data.size())}};
        fillDirectory(img.clusterPtr(dc), kClusterBytes, sub, date, time);
        rootEntries.push_back({"AUTO", 0x10, static_cast<unsigned>(dc), 0});
    }
    if (!storeDirectory(img, root, rootEntries, 0, names83, date, time)) { error = img.error; return false; }
    if (!options.autorun.empty()) {
        // EmuTOS desktop autorun: "#Z 01 A:\\PROGRAM.PRG@" in EMUDESK.INF (drive A:, root-relative path).
        auto it = names83.find(options.autorun);
        std::string path;
        if (it != names83.end()) {
            // rebuild the 8.3 path by walking up to root
            fs::path p = options.autorun;
            std::vector<std::string> parts;
            while (p != root && p.has_relative_path() && names83.count(p)) { parts.push_back(names83[p]); p = p.parent_path(); }
            std::reverse(parts.begin(), parts.end());
            for (const auto& s : parts) path += "\\" + s;
        }
        if (!path.empty()) {
            const bool tos = [&] { auto e = options.autorun.extension().string(); std::transform(e.begin(), e.end(), e.begin(), ::tolower); return e == ".tos" || e == ".ttp"; }();
            std::string inf = "#a000000\r\n#b000000\r\n#c7770007000600070055200505552220770557075055507703111303\r\n"
                              "#d\r\n#E 1B 00\r\n#Z " + std::string(tos ? "02" : "01") + " A:" + path + "@\r\n";
            const int c = img.allocate(inf.size(), reinterpret_cast<const std::uint8_t*>(inf.data()));
            if (c < 0) { error = img.error; return false; }
            rootEntries.push_back({"EMUDESK.INF", 0x20, static_cast<unsigned>(c), static_cast<std::uint32_t>(inf.size())});
        }
    }
    if (rootEntries.size() > kRootEntries) { error = "too many files in the root directory"; return false; }
    fillDirectory(&img.bytes[(kReserved + kFats * kSectorsPerFat) * 512], kRootEntries * 32, rootEntries, date, time);

    // Boot sector with BPB (non-executable: checksum != $1234).
    std::uint8_t* b = img.bytes.data();
    b[0] = 0x60; b[1] = 0x1C;
    const char oem[] = "WST   ";
    std::copy(oem, oem + 6, b + 2);
    b[8] = 0x12; b[9] = 0x34; b[10] = 0x56;
    put16(b + 0x0B, 512); b[0x0D] = kSectorsPerCluster; put16(b + 0x0E, kReserved); b[0x10] = kFats;
    put16(b + 0x11, kRootEntries); put16(b + 0x13, kSectors); b[0x15] = 0xF9; put16(b + 0x16, kSectorsPerFat);
    put16(b + 0x18, 9); put16(b + 0x1A, 2); put16(b + 0x1C, 0);

    // FAT12 packing, 2 copies.
    for (unsigned f = 0; f < kFats; ++f) {
        std::uint8_t* fat = &img.bytes[(kReserved + f * kSectorsPerFat) * 512];
        for (unsigned i = 0; i < img.fat.size(); ++i) {
            const unsigned off = i * 3 / 2;
            if (off + 1 >= kSectorsPerFat * 512) break;
            if (i & 1) { fat[off] = (fat[off] & 0x0F) | ((img.fat[i] & 0x0F) << 4); fat[off + 1] = img.fat[i] >> 4; }
            else { fat[off] = img.fat[i] & 0xFF; fat[off + 1] = (fat[off + 1] & 0xF0) | ((img.fat[i] >> 8) & 0x0F); }
        }
    }
    out = std::move(img.bytes);
    return true;
}
std::string folderFingerprint(const std::filesystem::path& root) {
    namespace fs = std::filesystem;
    std::vector<std::string> lines;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e2;
        if (!it->is_regular_file(e2)) continue;
        std::string rel = it->path().lexically_relative(root).generic_string();
        std::transform(rel.begin(), rel.end(), rel.begin(), [](unsigned char c) { return char(std::tolower(c)); });
        lines.push_back(rel + "|" + std::to_string(it->file_size(e2)) + "|" + std::to_string(it->last_write_time(e2).time_since_epoch().count()));
    }
    std::sort(lines.begin(), lines.end());
    std::uint64_t h = 1469598103934665603ull;               // FNV-1a
    for (const auto& l : lines) { for (unsigned char c : l) { h ^= c; h *= 1099511628211ull; } h ^= '\n'; h *= 1099511628211ull; }
    char buf[40];
    std::snprintf(buf, sizeof buf, "%016llx:%zu", static_cast<unsigned long long>(h), lines.size());
    return buf;
}

} // namespace wst
