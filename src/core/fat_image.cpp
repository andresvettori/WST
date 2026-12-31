#include "fat_image.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>
#include <filesystem>

namespace wst {

namespace {

std::uint32_t le16(const std::uint8_t* p) { return p[0] | (p[1] << 8); }
std::uint32_t le32(const std::uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); }
std::uint32_t be32(const std::uint8_t* p) { return (std::uint32_t(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }
void put16(std::uint8_t* p, unsigned v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
void put32(std::uint8_t* p, std::uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = (v >> (8 * i)) & 0xFF; }

int seek64(std::FILE* f, std::uint64_t off) {
#ifdef _WIN32
    return _fseeki64(f, static_cast<long long>(off), SEEK_SET);
#else
    return fseeko(f, static_cast<off_t>(off), SEEK_SET);
#endif
}

std::FILE* openUtf8(const std::string& path, const char* mode) {
    namespace fs = std::filesystem;
#ifdef _WIN32
    const std::wstring m(mode, mode + std::strlen(mode));
    return _wfopen(fs::u8path(path).c_str(), m.c_str());
#else
    (void)fs::path();
    return std::fopen(path.c_str(), mode);
#endif
}

void dosStamp(std::uint16_t& date, std::uint16_t& time) {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    date = static_cast<std::uint16_t>(((tmv.tm_year - 80) << 9) | ((tmv.tm_mon + 1) << 5) | tmv.tm_mday);
    time = static_cast<std::uint16_t>((tmv.tm_hour << 11) | (tmv.tm_min << 5) | (tmv.tm_sec / 2));
}

struct Bpb { unsigned bps = 0, spc = 0, reserved = 0, nfats = 0, root = 0, fatSec = 0; std::uint64_t total = 0; bool ok = false; };

Bpb parseBpb(const std::uint8_t* s) {
    Bpb b;
    b.bps = le16(s + 0x0B); b.spc = s[0x0D]; b.reserved = le16(s + 0x0E); b.nfats = s[0x10]; b.root = le16(s + 0x11);
    b.total = le16(s + 0x13); if (!b.total) b.total = le32(s + 0x20);
    b.fatSec = le16(s + 0x16);
    auto pow2 = [](unsigned v) { return v && !(v & (v - 1)); };
    b.ok = b.bps >= 512 && b.bps <= 32768 && pow2(b.bps) && b.spc && pow2(b.spc) && b.spc <= 128 && b.reserved >= 1 &&
           b.nfats >= 1 && b.nfats <= 2 && b.root > 0 && b.total > 0 && b.fatSec > 0;
    return b;
}

// "NAME.EXT" -> 11 bytes "NAME    EXT". Rejects what a FAT 8.3 entry cannot hold.
bool toName11(const std::string& in, std::string& out, std::string& error) {
    if (in == "." || in == "..") { out = in + std::string(11 - in.size(), ' '); return true; }
    std::string base = in, ext;
    const auto dot = in.find_last_of('.');
    if (dot != std::string::npos && dot != 0) { base = in.substr(0, dot); ext = in.substr(dot + 1); }
    auto ok = [](const std::string& s) {
        for (unsigned char c : s) if (!(std::isalnum(c) || std::strchr("$%'-_@~`!(){}^#&", c))) return false;
        return true;
    };
    if (base.empty() || base.size() > 8 || ext.size() > 3 || !ok(base) || !ok(ext)) {
        error = "'" + in + "' is not a valid 8.3 name (up to 8 letters/digits, optional .ext of 3)";
        return false;
    }
    out.assign(11, ' ');
    for (std::size_t i = 0; i < base.size(); ++i) out[i] = char(std::toupper((unsigned char)base[i]));
    for (std::size_t i = 0; i < ext.size(); ++i) out[8 + i] = char(std::toupper((unsigned char)ext[i]));
    return true;
}

std::string displayName(const std::uint8_t* e) {
    std::string base(reinterpret_cast<const char*>(e), 8), ext(reinterpret_cast<const char*>(e + 8), 3);
    while (!base.empty() && base.back() == ' ') base.pop_back();
    while (!ext.empty() && ext.back() == ' ') ext.pop_back();
    if (base.empty()) base = "?";
    return ext.empty() ? base : base + "." + ext;
}

bool validEntry(const std::uint8_t* e) { return e[0] != 0 && e[0] != 0xE5 && e[11] != 0x0F && !(e[11] & 0x08); }

} // namespace

bool FatImage::readSectors(std::uint64_t lba, std::uint32_t count, std::uint8_t* out) {
    if (!f_) return false;
    if (seek64(f_, lba * 512) != 0) return false;
    if (std::fread(out, 512, count, f_) != count) return false;
    if (swapped_) for (std::size_t i = 0; i + 1 < std::size_t(count) * 512; i += 2) std::swap(out[i], out[i + 1]);
    return true;
}

bool FatImage::writeSectors(std::uint64_t lba, std::uint32_t count, const std::uint8_t* in) {
    if (!f_ || !writable_) return false;
    std::vector<std::uint8_t> tmp(in, in + std::size_t(count) * 512);
    if (swapped_) for (std::size_t i = 0; i + 1 < tmp.size(); i += 2) std::swap(tmp[i], tmp[i + 1]);
    if (seek64(f_, lba * 512) != 0) return false;
    return std::fwrite(tmp.data(), 512, count, f_) == count;
}

bool FatImage::readLogical(std::uint64_t sector, std::uint32_t count, std::uint8_t* out) {
    const std::uint32_t m = bps_ / 512;
    return readSectors(base_ + sector * m, count * m, out);
}

bool FatImage::writeLogical(std::uint64_t sector, std::uint32_t count, const std::uint8_t* in) {
    const std::uint32_t m = bps_ / 512;
    return writeSectors(base_ + sector * m, count * m, in);
}

void FatImage::close() {
    if (f_) { std::fclose(f_); f_ = nullptr; }
    parts_.clear(); fat_.clear(); fatDirty_ = false; fatBits_ = 0; clusters_ = 0; swapped_ = false;
}

bool FatImage::needWritable(std::string& error) const {
    if (writable_) return true;
    error = "the image was opened read-only";
    return false;
}

bool FatImage::open(const std::string& path, bool writable, std::string& error) {
    close();
    f_ = openUtf8(path, writable ? "r+b" : "rb");
    if (!f_) { error = "cannot open " + path; return false; }
    writable_ = writable;

    auto scan = [&]() {
        parts_.clear();
        std::uint8_t s0[512];
        if (!readSectors(0, 1, s0)) return;
        std::uint64_t imageSectors = 0;
        std::fseek(f_, 0, SEEK_END);
#ifdef _WIN32
        imageSectors = static_cast<std::uint64_t>(_ftelli64(f_)) / 512;
#else
        imageSectors = static_cast<std::uint64_t>(ftello(f_)) / 512;
#endif
        const Bpb b = parseBpb(s0);
        if (b.ok) {
            FatPartInfo p; p.kind = "floppy"; p.startLba = 0; p.sectors = b.total * (b.bps / 512);
            parts_.push_back(p);
            return;
        }
        auto addMbr = [&](unsigned type, std::uint64_t start, std::uint64_t size) {
            FatPartInfo p; p.startLba = start; p.sectors = size; p.kind = "DOS";
            if (type == 0x01 || type == 0x04 || type == 0x06 || type == 0x0E) parts_.push_back(p);
            else if (type == 0x0B || type == 0x0C) { p.note = "FAT32 is not supported"; parts_.push_back(p); }
            else if (type != 0) { p.note = "partition type " + std::to_string(type) + " is not FAT12/16"; parts_.push_back(p); }
        };
        if (s0[510] == 0x55 && s0[511] == 0xAA) {
            bool any = false;
            for (int k = 0; k < 4; ++k) { const int t = s0[0x1BE + 16 * k + 4]; if (t) any = true; }
            // An AHDI root sector can carry 55AA too; AHDI ids are letters in the entry, an MBR type byte is small.
            bool ahdiLike = false;
            for (int k = 0; k < 4; ++k) { const std::uint8_t* e = s0 + 0x1C6 + 12 * k; if ((e[0] & 1) && std::isalnum(e[1]) && std::isalnum(e[2]) && std::isalnum(e[3])) ahdiLike = true; }
            if (any && !ahdiLike) {
                std::uint64_t extBase = 0, ebr = 0;
                for (int k = 0; k < 4; ++k) {
                    const std::uint8_t* e = s0 + 0x1BE + 16 * k;
                    if (e[4] == 0x05 || e[4] == 0x0F || e[4] == 0x85) { if (!extBase) extBase = le32(e + 8); continue; }
                    addMbr(e[4], le32(e + 8), le32(e + 12));
                }
                ebr = extBase;
                for (int n = 0; extBase && ebr && n < 32; ++n) {
                    std::uint8_t sx[512];
                    if (!readSectors(ebr, 1, sx) || sx[510] != 0x55 || sx[511] != 0xAA) break;
                    addMbr(sx[0x1BE + 4], ebr + le32(sx + 0x1BE + 8), le32(sx + 0x1BE + 12));
                    const std::uint8_t* link = sx + 0x1BE + 16;
                    if (link[4] != 0x05 && link[4] != 0x0F && link[4] != 0x85) break;
                    ebr = extBase + le32(link + 8);
                }
                return;
            }
        }
        // Atari AHDI root sector(s): four entries {flag, id[3], start, size} (big-endian) at $1C6.
        std::uint64_t xgmFirst = 0, cur = 0;
        std::uint8_t sx[512];
        std::memcpy(sx, s0, 512);
        for (int depth = 0; depth < 32; ++depth) {
            std::uint64_t nextXgm = 0;
            for (int k = 0; k < 4; ++k) {
                const std::uint8_t* e = sx + 0x1C6 + 12 * k;
                if (!(e[0] & 1) || !std::isalnum(e[1]) || !std::isalnum(e[2]) || !std::isalnum(e[3])) continue;
                const std::string id(reinterpret_cast<const char*>(e + 1), 3);
                const std::uint64_t start = be32(e + 4), size = be32(e + 8);
                if (id == "XGM") { if (!depth) xgmFirst = start; nextXgm = depth ? xgmFirst + start : start; continue; }
                FatPartInfo p; p.kind = id; p.sectors = size; p.startLba = depth ? cur + start : start;
                if (id != "GEM" && id != "BGM") p.note = "partition type '" + id + "' is not a FAT volume";
                parts_.push_back(p);
            }
            if (!nextXgm) break;
            if (nextXgm >= imageSectors || !readSectors(nextXgm, 1, sx)) break;
            cur = nextXgm;
        }
    };

    scan();
    if (parts_.empty()) { swapped_ = true; scan(); if (parts_.empty()) swapped_ = false; }
    if (parts_.empty()) { error = "no partition or FAT boot sector found"; return false; }
    for (std::size_t i = 0; i < parts_.size(); ++i) {
        FatPartInfo& p = parts_[i];
        if (!p.note.empty()) continue;
        std::string e;
        probing_ = true;
        const bool okm = mount(i, e);
        probing_ = false;
        if (okm) { p.usable = true; p.fatBits = fatBits_; p.label = label_; }
        else p.note = e;
    }
    fat_.clear(); fatBits_ = 0; clusters_ = 0; label_.clear();
    return true;
}

bool FatImage::mount(std::size_t index, std::string& error) {
    fat_.clear(); fatDirty_ = false; fatBits_ = 0; clusters_ = 0; label_.clear();
    if (index >= parts_.size()) { error = "no such partition"; return false; }
    const FatPartInfo& p = parts_[index];
    if (!probing_ && !p.usable) { error = p.note.empty() ? "not a FAT volume" : p.note; return false; }
    base_ = p.startLba;
    std::uint8_t s[512];
    if (!readSectors(base_, 1, s)) { error = "cannot read the boot sector"; return false; }
    const Bpb b = parseBpb(s);
    if (!b.ok) { error = "no valid FAT boot sector"; return false; }
    bps_ = b.bps; spc_ = b.spc; reserved_ = b.reserved; nfats_ = b.nfats; rootEntries_ = b.root; fatSectors_ = b.fatSec;
    rootSectors_ = (rootEntries_ * 32 + bps_ - 1) / bps_;
    dataStart_ = reserved_ + nfats_ * fatSectors_ + rootSectors_;
    if (b.total <= dataStart_) { error = "inconsistent boot sector"; return false; }
    clusters_ = static_cast<std::uint32_t>((b.total - dataStart_) / spc_);
    clusterBytes_ = spc_ * bps_;
    if (clusters_ >= 65525) { clusters_ = 0; error = "FAT32 is not supported"; return false; }
    fatBits_ = clusters_ < 4085 ? 12 : 16;
    if (std::size_t(fatSectors_) * bps_ < ((fatBits_ == 12 ? (clusters_ + 2) * 3 / 2 : (clusters_ + 2) * 2))) { clusters_ = 0; fatBits_ = 0; error = "FAT is smaller than the cluster count"; return false; }
    fat_.assign(std::size_t(fatSectors_) * bps_, 0);
    if (!readLogical(reserved_, fatSectors_, fat_.data())) { fat_.clear(); clusters_ = 0; fatBits_ = 0; error = "cannot read the FAT"; return false; }
    // Label: volume entry of the root directory, else the BPB field.
    Dir root; std::string e;
    if (loadDir(0, root, e)) {
        for (std::size_t i = 0; i + 32 <= root.data.size(); i += 32) {
            const std::uint8_t* d = &root.data[i];
            if (d[0] == 0) break;
            if (d[0] != 0xE5 && d[11] != 0x0F && (d[11] & 0x08)) { label_.assign(reinterpret_cast<const char*>(d), 11); break; }
        }
    }
    if (label_.empty() && s[0x26] == 0x29) label_.assign(reinterpret_cast<const char*>(s + 0x2B), 11);
    while (!label_.empty() && (label_.back() == ' ' || label_.back() == 0)) label_.pop_back();
    if (label_ == "NO NAME") label_.clear();
    return true;
}

std::uint32_t FatImage::fatGet(std::uint32_t c) const {
    if (fatBits_ == 16) return le16(&fat_[std::size_t(c) * 2]);
    const std::size_t off = std::size_t(c) * 3 / 2;
    const std::uint32_t v = fat_[off] | (fat_[off + 1] << 8);
    return (c & 1) ? v >> 4 : v & 0xFFF;
}

void FatImage::fatSet(std::uint32_t c, std::uint32_t v) {
    fatDirty_ = true;
    if (fatBits_ == 16) { put16(&fat_[std::size_t(c) * 2], v); return; }
    const std::size_t off = std::size_t(c) * 3 / 2;
    if (c & 1) { fat_[off] = std::uint8_t((fat_[off] & 0x0F) | ((v & 0x0F) << 4)); fat_[off + 1] = std::uint8_t(v >> 4); }
    else { fat_[off] = std::uint8_t(v & 0xFF); fat_[off + 1] = std::uint8_t((fat_[off + 1] & 0xF0) | ((v >> 8) & 0x0F)); }
}

std::uint64_t FatImage::freeBytes() const {
    if (!clusters_) return 0;
    std::uint64_t n = 0;
    for (std::uint32_t c = 2; c < clusters_ + 2; ++c) if (fatGet(c) == 0) ++n;
    return n * clusterBytes_;
}

bool FatImage::chainOf(std::uint32_t first, std::vector<std::uint32_t>& chain, std::string& error) {
    chain.clear();
    std::uint32_t c = first;
    while (c >= 2 && c < clusters_ + 2) {
        chain.push_back(c);
        if (chain.size() > clusters_) { error = "damaged file system (cluster loop)"; return false; }
        c = fatGet(c);
        if (isEnd(c)) return true;
    }
    if (first == 0 || (c >= 2 && c < clusters_ + 2)) return true;
    if (!chain.empty() && isEnd(c)) return true;
    error = "damaged file system (bad cluster chain)";
    return false;
}

bool FatImage::readCluster(std::uint32_t c, std::uint8_t* out) { return readLogical(dataStart_ + std::uint64_t(c - 2) * spc_, spc_, out); }
bool FatImage::writeCluster(std::uint32_t c, const std::uint8_t* in) { return writeLogical(dataStart_ + std::uint64_t(c - 2) * spc_, spc_, in); }

bool FatImage::loadDir(std::uint32_t cluster, Dir& d, std::string& error) {
    d = Dir{}; d.cluster = cluster;
    if (cluster == 0) {
        d.data.assign(std::size_t(rootSectors_) * bps_, 0);
        if (!readLogical(reserved_ + nfats_ * fatSectors_, rootSectors_, d.data.data())) { error = "cannot read the root directory"; return false; }
        return true;
    }
    if (!chainOf(cluster, d.chain, error)) return false;
    d.data.assign(d.chain.size() * clusterBytes_, 0);
    for (std::size_t i = 0; i < d.chain.size(); ++i)
        if (!readCluster(d.chain[i], &d.data[i * clusterBytes_])) { error = "cannot read a directory"; return false; }
    return true;
}

bool FatImage::saveDir(const Dir& d, std::string& error) {
    if (d.cluster == 0) {
        if (!writeLogical(reserved_ + nfats_ * fatSectors_, rootSectors_, d.data.data())) { error = "cannot write the root directory"; return false; }
        return true;
    }
    for (std::size_t i = 0; i < d.chain.size(); ++i)
        if (!writeCluster(d.chain[i], &d.data[i * clusterBytes_])) { error = "cannot write a directory"; return false; }
    return true;
}

bool FatImage::allocate(std::size_t n, std::vector<std::uint32_t>& chain, std::string& error) {
    chain.clear();
    for (std::uint32_t c = 2; c < clusters_ + 2 && chain.size() < n; ++c) if (fatGet(c) == 0) chain.push_back(c);
    if (chain.size() < n) { chain.clear(); error = "the disk is full"; return false; }
    const std::uint32_t eof = fatBits_ == 12 ? 0xFFF : 0xFFFF;
    for (std::size_t i = 0; i < chain.size(); ++i) fatSet(chain[i], i + 1 < chain.size() ? chain[i + 1] : eof);
    return true;
}

void FatImage::freeChain(const std::vector<std::uint32_t>& chain) { for (std::uint32_t c : chain) fatSet(c, 0); }

bool FatImage::growDir(Dir& d, std::string& error) {
    if (d.cluster == 0) { error = "the root directory is full"; return false; }
    std::vector<std::uint32_t> add;
    if (!allocate(1, add, error)) return false;
    if (!d.chain.empty()) fatSet(d.chain.back(), add[0]);
    d.chain.push_back(add[0]);
    d.data.resize(d.chain.size() * clusterBytes_, 0);
    return true;
}

int FatImage::findSlot(const Dir& d, const std::string& name11) const {
    for (std::size_t i = 0; i + 32 <= d.data.size(); i += 32) {
        const std::uint8_t* e = &d.data[i];
        if (e[0] == 0) break;
        if (!validEntry(e)) continue;
        if (std::memcmp(e, name11.data(), 11) == 0) return int(i / 32);
    }
    return -1;
}

int FatImage::freeSlot(Dir& d, std::string& error) {
    for (std::size_t i = 0; i + 32 <= d.data.size(); i += 32)
        if (d.data[i] == 0 || d.data[i] == 0xE5) return int(i / 32);
    const std::size_t first = d.data.size() / 32;
    if (!growDir(d, error)) return -1;
    return int(first);
}

bool FatImage::resolveDir(const std::string& path, Dir& d, std::string& error) {
    std::uint32_t cluster = 0;
    std::string comp;
    auto step = [&](const std::string& name) {
        if (name.empty() || name == ".") return true;
        Dir cur;
        if (!loadDir(cluster, cur, error)) return false;
        std::string n11;
        if (!toName11(name, n11, error)) return false;
        const int s = findSlot(cur, n11);
        if (s < 0 || !(cur.data[std::size_t(s) * 32 + 11] & 0x10)) { error = "folder not found: " + name; return false; }
        cluster = le16(&cur.data[std::size_t(s) * 32 + 26]);
        return true;
    };
    for (char ch : path) {
        if (ch == '/' || ch == '\\') { if (!step(comp)) return false; comp.clear(); }
        else comp += ch;
    }
    if (!step(comp)) return false;
    return loadDir(cluster, d, error);
}

bool FatImage::splitPath(const std::string& path, std::string& dir, std::string& name) {
    std::string p = path;
    while (!p.empty() && (p.back() == '/' || p.back() == '\\')) p.pop_back();
    const auto cut = p.find_last_of("/\\");
    if (cut == std::string::npos) { dir.clear(); name = p; }
    else { dir = p.substr(0, cut); name = p.substr(cut + 1); }
    return !name.empty();
}

bool FatImage::list(const std::string& dir, std::vector<FatEntry>& out, std::string& error) {
    out.clear();
    if (!clusters_) { error = "no volume mounted"; return false; }
    Dir d;
    if (!resolveDir(dir, d, error)) return false;
    for (std::size_t i = 0; i + 32 <= d.data.size(); i += 32) {
        const std::uint8_t* e = &d.data[i];
        if (e[0] == 0) break;
        if (!validEntry(e)) continue;
        if (e[0] == '.') continue;
        FatEntry fe;
        fe.name = displayName(e); fe.attr = e[11]; fe.dir = (e[11] & 0x10) != 0;
        fe.size = fe.dir ? 0 : le32(e + 28); fe.time = std::uint16_t(le16(e + 22)); fe.date = std::uint16_t(le16(e + 24));
        out.push_back(fe);
    }
    return true;
}

bool FatImage::readFile(const std::string& path, std::vector<std::uint8_t>& out, std::string& error) {
    out.clear();
    if (!clusters_) { error = "no volume mounted"; return false; }
    std::string dir, name, n11;
    if (!splitPath(path, dir, name) || !toName11(name, n11, error)) { if (error.empty()) error = "bad path"; return false; }
    Dir d;
    if (!resolveDir(dir, d, error)) return false;
    const int s = findSlot(d, n11);
    if (s < 0) { error = "file not found: " + name; return false; }
    const std::uint8_t* e = &d.data[std::size_t(s) * 32];
    if (e[11] & 0x10) { error = name + " is a folder"; return false; }
    const std::uint32_t size = le32(e + 28);
    std::vector<std::uint32_t> chain;
    if (size && !chainOf(le16(e + 26), chain, error)) return false;
    out.reserve(size);
    std::vector<std::uint8_t> buf(clusterBytes_);
    for (std::uint32_t c : chain) {
        if (out.size() >= size) break;
        if (!readCluster(c, buf.data())) { error = "read error"; return false; }
        const std::size_t take = std::min<std::size_t>(clusterBytes_, size - out.size());
        out.insert(out.end(), buf.begin(), buf.begin() + take);
    }
    if (out.size() < size) { error = name + " is truncated (cluster chain shorter than the size)"; return false; }
    return true;
}

bool FatImage::flush(std::string& error) {
    if (!fatDirty_ || !clusters_) return true;
    if (!needWritable(error)) return false;
    for (std::uint32_t i = 0; i < nfats_; ++i)
        if (!writeLogical(reserved_ + i * fatSectors_, fatSectors_, fat_.data())) { error = "cannot write the FAT"; return false; }
    fatDirty_ = false;
    std::fflush(f_);
    return true;
}

bool FatImage::writeFile(const std::string& dir, const std::string& name, const std::vector<std::uint8_t>& data, bool overwrite, std::string& error) {
    if (!needWritable(error)) return false;
    if (!clusters_) { error = "no volume mounted"; return false; }
    std::string n11;
    if (!toName11(name, n11, error)) return false;
    Dir d;
    if (!resolveDir(dir, d, error)) return false;
    int slot = findSlot(d, n11);
    std::vector<std::uint32_t> old;
    if (slot >= 0) {
        const std::uint8_t* e = &d.data[std::size_t(slot) * 32];
        if (e[11] & 0x10) { error = name + " is a folder"; return false; }
        if (!overwrite) { error = name + " already exists"; return false; }
        if (!chainOf(le16(e + 26), old, error)) return false;
    }
    const std::size_t need = (data.size() + clusterBytes_ - 1) / clusterBytes_;
    std::size_t freeCount = old.size();
    for (std::uint32_t c = 2; c < clusters_ + 2; ++c) if (fatGet(c) == 0) ++freeCount;
    if (need > freeCount) { error = "the disk is full (" + std::to_string(data.size()) + " bytes needed, " + std::to_string(freeCount * clusterBytes_) + " free)"; return false; }
    freeChain(old);
    std::vector<std::uint32_t> chain;
    if (need && !allocate(need, chain, error)) return false;
    std::vector<std::uint8_t> buf(clusterBytes_);
    for (std::size_t i = 0; i < chain.size(); ++i) {
        std::fill(buf.begin(), buf.end(), 0);
        const std::size_t off = i * clusterBytes_;
        std::copy(data.begin() + off, data.begin() + off + std::min<std::size_t>(clusterBytes_, data.size() - off), buf.begin());
        if (!writeCluster(chain[i], buf.data())) { error = "write error"; return false; }
    }
    if (slot < 0) {
        slot = freeSlot(d, error);
        if (slot < 0) { freeChain(chain); return false; }
    }
    std::uint8_t* e = &d.data[std::size_t(slot) * 32];
    std::memset(e, 0, 32);
    std::memcpy(e, n11.data(), 11);
    e[11] = 0x20;
    std::uint16_t date, time; dosStamp(date, time);
    put16(e + 22, time); put16(e + 24, date);
    put16(e + 26, chain.empty() ? 0 : chain[0]); put32(e + 28, std::uint32_t(data.size()));
    if (!saveDir(d, error)) return false;
    return flush(error);
}

bool FatImage::makeDir(const std::string& dir, const std::string& name, std::string& error) {
    if (!needWritable(error)) return false;
    if (!clusters_) { error = "no volume mounted"; return false; }
    std::string n11;
    if (!toName11(name, n11, error)) return false;
    Dir d;
    if (!resolveDir(dir, d, error)) return false;
    if (findSlot(d, n11) >= 0) { error = name + " already exists"; return false; }
    std::vector<std::uint32_t> chain;
    if (!allocate(1, chain, error)) return false;
    std::vector<std::uint8_t> buf(clusterBytes_, 0);
    std::uint16_t date, time; dosStamp(date, time);
    auto put = [&](std::size_t at, const char* n, std::uint32_t cl) {
        std::uint8_t* e = &buf[at];
        std::memset(e, ' ', 11); std::memcpy(e, n, std::strlen(n));
        e[11] = 0x10; put16(e + 22, time); put16(e + 24, date); put16(e + 26, cl);
    };
    put(0, ".", chain[0]); put(32, "..", d.cluster);
    if (!writeCluster(chain[0], buf.data())) { error = "write error"; freeChain(chain); return false; }
    const int slot = freeSlot(d, error);
    if (slot < 0) { freeChain(chain); return false; }
    std::uint8_t* e = &d.data[std::size_t(slot) * 32];
    std::memset(e, 0, 32);
    std::memcpy(e, n11.data(), 11);
    e[11] = 0x10; put16(e + 22, time); put16(e + 24, date); put16(e + 26, chain[0]);
    if (!saveDir(d, error)) return false;
    return flush(error);
}

bool FatImage::removeEntry(Dir& parent, int slot, int depth, std::string& error) {
    std::uint8_t* e = &parent.data[std::size_t(slot) * 32];
    const std::uint32_t first = le16(e + 26);
    if (e[11] & 0x10) {
        if (depth > 24) { error = "folders nested too deeply"; return false; }
        Dir child;
        if (!loadDir(first, child, error)) return false;
        for (std::size_t i = 0; i + 32 <= child.data.size(); i += 32) {
            if (child.data[i] == 0) break;
            if (!validEntry(&child.data[i]) || child.data[i] == '.') continue;
            if (!removeEntry(child, int(i / 32), depth + 1, error)) return false;
        }
    }
    std::vector<std::uint32_t> chain;
    if (first && !chainOf(first, chain, error)) return false;
    freeChain(chain);
    e[0] = 0xE5;
    return true;
}

bool FatImage::remove(const std::string& path, std::string& error) {
    if (!needWritable(error)) return false;
    if (!clusters_) { error = "no volume mounted"; return false; }
    std::string dir, name, n11;
    if (!splitPath(path, dir, name) || !toName11(name, n11, error)) { if (error.empty()) error = "bad path"; return false; }
    if (name == "." || name == "..") { error = "cannot delete " + name; return false; }
    Dir d;
    if (!resolveDir(dir, d, error)) return false;
    const int s = findSlot(d, n11);
    if (s < 0) { error = "not found: " + name; return false; }
    if (!removeEntry(d, s, 0, error)) return false;
    if (!saveDir(d, error)) return false;
    return flush(error);
}

bool FatImage::rename(const std::string& path, const std::string& newName, std::string& error) {
    if (!needWritable(error)) return false;
    if (!clusters_) { error = "no volume mounted"; return false; }
    std::string dir, name, n11, nn11;
    if (!splitPath(path, dir, name) || !toName11(name, n11, error) || !toName11(newName, nn11, error)) { if (error.empty()) error = "bad path"; return false; }
    if (name == "." || name == "..") { error = "cannot rename " + name; return false; }
    Dir d;
    if (!resolveDir(dir, d, error)) return false;
    const int s = findSlot(d, n11);
    if (s < 0) { error = "not found: " + name; return false; }
    if (findSlot(d, nn11) >= 0) { error = newName + " already exists"; return false; }
    std::memcpy(&d.data[std::size_t(s) * 32], nn11.data(), 11);
    return saveDir(d, error);
}

// ---------------------------------------------------------------------------------------------------------------
// New images

namespace {

bool labelOk(const std::string& label, std::string& out, std::string& error) {
    out.clear();
    for (unsigned char c : label) {
        if (!(std::isalnum(c) || c == ' ' || c == '_' || c == '-')) { error = "the label may only have letters, digits, space, - and _"; return false; }
        out += char(std::toupper(c));
    }
    if (out.size() > 11) { error = "the label has at most 11 characters"; return false; }
    return true;
}

void putLabelEntry(std::uint8_t* e, const std::string& label) {
    std::memset(e, 0, 32);
    std::memset(e, ' ', 11);
    std::memcpy(e, label.data(), label.size());
    e[11] = 0x08;
    std::uint16_t date, time; dosStamp(date, time);
    put16(e + 22, time); put16(e + 24, date);
}

bool writeNew(const std::string& path, const std::vector<std::uint8_t>& head, std::uint64_t totalBytes, bool overwrite, std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!overwrite && fs::exists(fs::u8path(path), ec)) { error = "the file already exists"; return false; }
    std::FILE* f = openUtf8(path, "wb");
    if (!f) { error = "cannot create " + path; return false; }
    const bool ok = std::fwrite(head.data(), 1, head.size(), f) == head.size();
    std::fclose(f);
    if (!ok) { error = "write error"; return false; }
    fs::resize_file(fs::u8path(path), totalBytes, ec);
    if (ec) { error = "cannot size the file: " + ec.message(); return false; }
    return true;
}

} // namespace

bool createBlankFloppy(const std::string& path, unsigned kb, const std::string& labelIn, bool overwrite, std::string& error) {
    struct Geo { unsigned kb, sectors, spc, root, media, fatSec, spt, heads; };
    static const Geo geos[] = {{360, 720, 2, 112, 0xF8, 2, 9, 1}, {720, 1440, 2, 112, 0xF9, 3, 9, 2}, {1440, 2880, 1, 224, 0xF0, 9, 18, 2}};
    const Geo* g = nullptr;
    for (const Geo& x : geos) if (x.kb == kb) g = &x;
    if (!g) { error = "floppy size must be 360, 720 or 1440 KB"; return false; }
    std::string label;
    if (!labelOk(labelIn, label, error)) return false;
    std::vector<std::uint8_t> img(std::size_t(g->sectors) * 512, 0);
    std::uint8_t* b = img.data();
    b[0] = 0x60; b[1] = 0x1C;
    std::memcpy(b + 2, "WST   ", 6);
    const std::uint32_t serial = std::uint32_t(std::time(nullptr)) ^ 0x57535400u;
    b[8] = serial & 0xFF; b[9] = (serial >> 8) & 0xFF; b[10] = (serial >> 16) & 0xFF;
    put16(b + 0x0B, 512); b[0x0D] = std::uint8_t(g->spc); put16(b + 0x0E, 1); b[0x10] = 2;
    put16(b + 0x11, g->root); put16(b + 0x13, g->sectors); b[0x15] = std::uint8_t(g->media); put16(b + 0x16, g->fatSec);
    put16(b + 0x18, g->spt); put16(b + 0x1A, g->heads); put16(b + 0x1C, 0);
    for (unsigned f = 0; f < 2; ++f) { std::uint8_t* fat = &img[(1 + f * g->fatSec) * 512]; fat[0] = std::uint8_t(g->media); fat[1] = 0xFF; fat[2] = 0xFF; }
    if (!label.empty()) putLabelEntry(&img[(1 + 2 * g->fatSec) * 512], label);
    return writeNew(path, img, img.size(), overwrite, error);
}

bool createBlankHdd(const std::string& path, unsigned sizeMb, const std::string& labelIn, bool ahdi, bool overwrite, std::string& error) {
    if (sizeMb < 4 || sizeMb > 2000) { error = "size must be 4..2000 MB"; return false; }
    std::string label;
    if (!labelOk(labelIn, label, error)) return false;
    const unsigned rootEntries = 512, reserved = 1, nfats = 2;
    const std::uint32_t total = sizeMb * 2048u, partStart = ahdi ? 2 : 63, part = total - partStart;
    unsigned spc = 1;
    for (; spc <= 64; spc *= 2) if (part / spc <= 65000) break;
    if (spc > 64) { error = "size too large for FAT16"; return false; }
    const unsigned rootSectors = rootEntries * 32 / 512;
    unsigned fatSectors = 1, dataStart = 0, clusters = 0;
    for (;;) {
        dataStart = reserved + nfats * fatSectors + rootSectors;
        clusters = (part - dataStart) / spc;
        const unsigned need = ((clusters + 2) * 2 + 511) / 512;
        if (need <= fatSectors) break;
        fatSectors = need;
    }
    std::vector<std::uint8_t> head(std::size_t(partStart + dataStart) * 512, 0);
    std::uint8_t* base = &head[std::size_t(partStart) * 512];
    std::uint8_t* b = base;
    b[0] = 0xEB; b[1] = 0x3C; b[2] = 0x90;
    std::memcpy(b + 3, "WST 1.0 ", 8);
    put16(b + 0x0B, 512); b[0x0D] = std::uint8_t(spc); put16(b + 0x0E, reserved); b[0x10] = nfats;
    put16(b + 0x11, rootEntries);
    if (part < 65536) put16(b + 0x13, part); else put32(b + 0x20, part);
    b[0x15] = 0xF8; put16(b + 0x16, fatSectors); put16(b + 0x18, 63); put16(b + 0x1A, 16); put32(b + 0x1C, partStart);
    b[0x24] = 0x80; b[0x26] = 0x29; put32(b + 0x27, 0x57535421);
    std::string lab = label.empty() ? "NO NAME" : label; lab.resize(11, ' ');
    std::memcpy(b + 0x2B, lab.data(), 11);
    std::memcpy(b + 0x36, "FAT16   ", 8);
    b[0x1FE] = 0x55; b[0x1FF] = 0xAA;
    for (unsigned f = 0; f < nfats; ++f) { std::uint8_t* fat = base + std::size_t(reserved + f * fatSectors) * 512; put16(fat, 0xFFF8); put16(fat + 2, 0xFFFF); }
    if (!label.empty()) putLabelEntry(base + std::size_t(reserved + nfats * fatSectors) * 512, label);
    std::uint8_t* m = head.data();
    if (ahdi) {
        for (int i = 0; i < 4; ++i) m[0x1C2 + i] = (total >> (24 - 8 * i)) & 0xFF;
        std::uint8_t* pa = m + 0x1C6;
        pa[0] = 0x01; const char* id = part < 65536 ? "GEM" : "BGM"; std::memcpy(pa + 1, id, 3);
        for (int i = 0; i < 4; ++i) { pa[4 + i] = (partStart >> (24 - 8 * i)) & 0xFF; pa[8 + i] = (part >> (24 - 8 * i)) & 0xFF; }
    } else {
        std::uint8_t* pe = m + 0x1BE;
        pe[0] = 0x80; pe[1] = 0xFE; pe[2] = 0xFF; pe[3] = 0xFF;
        pe[4] = part < 65536 ? 0x04 : 0x06;
        pe[5] = 0xFE; pe[6] = 0xFF; pe[7] = 0xFF;
        put32(pe + 8, partStart); put32(pe + 12, part);
        m[0x1FE] = 0x55; m[0x1FF] = 0xAA;
    }
    return writeNew(path, head, std::uint64_t(total) * 512, overwrite, error);
}

} // namespace wst
