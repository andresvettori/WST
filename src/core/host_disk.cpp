#include "host_disk.h"
#include "host_floppy.h"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <fstream>

namespace fs = std::filesystem;

namespace wst {
namespace {

constexpr unsigned kRootEntries = 512, kReserved = 1, kFats = 2;

void put16(std::uint8_t* p, unsigned v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
void put32(std::uint8_t* p, std::uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (v >> (8 * i)) & 0xFF; }

struct Entry { std::string name83; std::uint8_t attr; unsigned cluster; std::uint32_t size; };

struct Disk {
    std::vector<std::uint8_t> bytes;
    std::vector<std::uint16_t> fat;
    unsigned spc = 0, clusters = 0, fatSectors = 0, dataStart = 0;   // dataStart: sectors from the partition start
    unsigned next = 2;
    unsigned partStart = 63;
    std::uint16_t date = 0, time = 0;
    std::string error;

    std::size_t clusterBytes() const { return std::size_t(spc) * 512; }
    std::uint8_t* clusterPtr(unsigned c) { return &bytes[(std::size_t(partStart) + dataStart + std::size_t(c - 2) * spc) * 512]; }

    int allocate(std::size_t size, const std::uint8_t* src) {
        const unsigned n = static_cast<unsigned>(std::max<std::size_t>(1, (size + clusterBytes() - 1) / clusterBytes()));
        if (next + n > clusters + 2) { error = "disk image is full"; return -1; }
        const unsigned first = next;
        for (unsigned i = 0; i < n; ++i) {
            fat[first + i] = (i + 1 == n) ? 0xFFFF : static_cast<std::uint16_t>(first + i + 1);
            if (src) {
                const std::size_t off = std::size_t(i) * clusterBytes();
                const std::size_t len = std::min(clusterBytes(), size - std::min(size, off));
                if (len) std::copy(src + off, src + off + len, clusterPtr(first + i));
            }
        }
        next += n;
        return static_cast<int>(first);
    }
};

void writeEntries(std::uint8_t* dst, std::size_t capacity, const std::vector<Entry>& entries, std::uint16_t date, std::uint16_t time) {
    std::size_t pos = 0;
    for (const Entry& e : entries) {
        if (pos + 32 > capacity) break;
        std::uint8_t* d = dst + pos;
        std::fill(d, d + 32, 0);
        std::fill(d, d + 11, ' ');
        if (e.name83 == "." || e.name83 == "..") std::copy(e.name83.begin(), e.name83.end(), d);
        else {
            const auto dot = e.name83.find('.');
            const std::string base = dot == std::string::npos ? e.name83 : e.name83.substr(0, dot);
            const std::string ext = dot == std::string::npos ? "" : e.name83.substr(dot + 1);
            std::copy(base.begin(), base.end(), d);
            std::copy(ext.begin(), ext.end(), d + 8);
        }
        d[11] = e.attr;
        put16(d + 22, time); put16(d + 24, date);
        put16(d + 26, e.cluster); put32(d + 28, e.size);
        pos += 32;
    }
}

std::string lowerStr(std::string s) { for (auto& c : s) c = char(std::tolower((unsigned char)c)); return s; }

// Stores the directory `dir`; appends its entries to `out`. `parent` is the cluster of the parent (0 = root).
bool store(Disk& d, const fs::path& dir, const HostDiskOptions& o, std::vector<Entry>& out, unsigned depth, unsigned selfCluster) {
    std::vector<fs::directory_entry> items;
    std::error_code ec;
    for (const auto& it : fs::directory_iterator(dir, ec)) {
        const std::string n = it.path().filename().string();
        if (!n.empty() && n[0] != '.') items.push_back(it);
    }
    std::sort(items.begin(), items.end(), [&](const auto& a, const auto& b) {
        auto rank = [&](const fs::directory_entry& e) {
            const std::string n = lowerStr(e.path().filename().string());
            for (std::size_t i = 0; i < o.first.size(); ++i) if (lowerStr(o.first[i]) == n) return int(i);
            return int(o.first.size());
        };
        const int ra = rank(a), rb = rank(b);
        return ra != rb ? ra < rb : a.path() < b.path();
    });
    std::vector<std::string> used;
    for (const auto& it : items) {
        const std::string n83 = mapTo83(it.path().filename().string(), used);
        used.push_back(n83);
        if (it.is_directory(ec)) {
            if (depth >= 12) continue;
            std::size_t count = 0;
            for (const auto& ch : fs::directory_iterator(it.path(), ec)) { const std::string cn = ch.path().filename().string(); if (!cn.empty() && cn[0] != '.') ++count; }
            const std::size_t bytes = (count + 2) * 32;
            const int c = d.allocate(bytes, nullptr);   // the directory first, so its children know their parent
            if (c < 0) return false;
            std::vector<Entry> sub;
            if (!store(d, it.path(), o, sub, depth + 1, unsigned(c))) return false;
            std::vector<Entry> all{{".", 0x10, unsigned(c), 0}, {"..", 0x10, selfCluster, 0}};
            all.insert(all.end(), sub.begin(), sub.end());
            writeEntries(d.clusterPtr(c), ((bytes + d.clusterBytes() - 1) / d.clusterBytes()) * d.clusterBytes(), all, d.date, d.time);
            out.push_back({n83, 0x10, unsigned(c), 0});
        } else if (it.is_regular_file(ec)) {
            std::ifstream in(it.path(), std::ios::binary);
            std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            const int c = data.empty() ? 0 : d.allocate(data.size(), data.data());
            if (c < 0) return false;
            out.push_back({n83, 0x20, unsigned(c), std::uint32_t(data.size())});
        }
    }
    return true;
}

} // namespace

bool buildHostDisk(const fs::path& root, const HostDiskOptions& o, std::vector<std::uint8_t>& out, std::string& error) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) { error = "not a directory: " + root.string(); return false; }
    if (o.sizeMb < 4 || o.sizeMb > 2000) { error = "size must be 4..2000 MB"; return false; }
    const std::uint32_t total = o.sizeMb * 2048u;
    Disk d;
    d.partStart = o.ahdi ? 2 : 63;
    const std::uint32_t part = total - d.partStart;
    d.bytes.assign(std::size_t(total) * 512, 0);
    // Smallest power-of-two cluster size that keeps the cluster count within FAT16.
    for (d.spc = 1; d.spc <= 64; d.spc *= 2) if (part / d.spc <= 65000) break;
    if (d.spc > 64) { error = "size too large for FAT16"; return false; }
    const unsigned rootSectors = kRootEntries * 32 / 512;
    d.fatSectors = 1;
    for (;;) {
        d.dataStart = kReserved + kFats * d.fatSectors + rootSectors;
        d.clusters = (part - d.dataStart) / d.spc;
        const unsigned need = ((d.clusters + 2) * 2 + 511) / 512;
        if (need <= d.fatSectors) break;
        d.fatSectors = need;
    }
    if (d.clusters < 4085) { error = "too small for FAT16"; return false; }
    d.fat.assign(d.clusters + 2, 0);
    d.fat[0] = 0xFFF8; d.fat[1] = 0xFFFF;
    {
        std::time_t t = std::time(nullptr); std::tm* tm = std::localtime(&t);
        d.date = std::uint16_t(((tm->tm_year - 80) << 9) | ((tm->tm_mon + 1) << 5) | tm->tm_mday);
        d.time = std::uint16_t((tm->tm_hour << 11) | (tm->tm_min << 5) | (tm->tm_sec / 2));
    }
    std::vector<Entry> rootEntries;
    if (!store(d, root, o, rootEntries, 0, 0)) { error = d.error; return false; }
    if (rootEntries.size() > kRootEntries) { error = "too many files in the root directory"; return false; }
    std::uint8_t* base = &d.bytes[std::size_t(d.partStart) * 512];
    writeEntries(base + std::size_t(kReserved + kFats * d.fatSectors) * 512, kRootEntries * 32, rootEntries, d.date, d.time);

    // Partition boot sector (BPB), not executable on the Atari.
    std::uint8_t* b = base;
    b[0] = 0xEB; b[1] = 0x3C; b[2] = 0x90;
    const char oem[] = "WST 1.0 ";
    std::copy(oem, oem + 8, b + 3);
    put16(b + 0x0B, 512); b[0x0D] = std::uint8_t(d.spc); put16(b + 0x0E, kReserved); b[0x10] = kFats;
    put16(b + 0x11, kRootEntries);
    if (part < 65536) put16(b + 0x13, part); else put32(b + 0x20, part);
    b[0x15] = 0xF8; put16(b + 0x16, d.fatSectors); put16(b + 0x18, 63); put16(b + 0x1A, 16); put32(b + 0x1C, d.partStart);
    b[0x24] = 0x80; b[0x26] = 0x29; put32(b + 0x27, 0x57535421);
    std::string lab = o.label; lab.resize(11, ' ');
    std::copy(lab.begin(), lab.end(), b + 0x2B);
    const char fsn[] = "FAT16   "; std::copy(fsn, fsn + 8, b + 0x36);
    b[0x1FE] = 0x55; b[0x1FF] = 0xAA;
    for (unsigned f = 0; f < kFats; ++f) {
        std::uint8_t* fat = base + std::size_t(kReserved + f * d.fatSectors) * 512;
        for (unsigned i = 0; i < d.fat.size(); ++i) put16(fat + i * 2, d.fat[i]);
    }
    std::uint8_t* m = d.bytes.data();
    if (o.ahdi) {   // Atari root sector: disk size, one GEM (<32 MB) or BGM partition
        for (int i = 0; i < 4; ++i) m[0x1C2 + i] = (total >> (24 - 8 * i)) & 0xFF;   // AHDI fields are big-endian
        std::uint8_t* pa = m + 0x1C6;
        pa[0] = 0x01; const char* id = part < 65536 ? "GEM" : "BGM"; std::copy(id, id + 3, pa + 1);
        for (int i = 0; i < 4; ++i) { pa[4 + i] = (d.partStart >> (24 - 8 * i)) & 0xFF; pa[8 + i] = (part >> (24 - 8 * i)) & 0xFF; }
        out = std::move(d.bytes);
        return true;
    }
    // MBR with one active partition.
    std::uint8_t* pe = m + 0x1BE;
    pe[0] = 0x80; pe[1] = 0xFE; pe[2] = 0xFF; pe[3] = 0xFF;
    pe[4] = part < 65536 ? 0x04 : 0x06;
    pe[5] = 0xFE; pe[6] = 0xFF; pe[7] = 0xFF;
    put32(pe + 8, d.partStart); put32(pe + 12, part);
    m[0x1FE] = 0x55; m[0x1FF] = 0xAA;
    out = std::move(d.bytes);
    return true;
}

} // namespace wst
