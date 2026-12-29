#include "hd_image.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>

namespace wst {
namespace {
constexpr char kMagic[8] = {'W', 'S', 'T', 'H', 'D', 'O', '1', 0};
constexpr std::uint64_t kHeader = 16;        // magic[8] + base size in sectors (u32 LE) + reserved
constexpr std::uint64_t kRecord = 4 + 512;
}

bool HdImage::open(const std::string& path, bool readOnly) {
    close();
    std::FILE* f = readOnly ? nullptr : std::fopen(path.c_str(), "r+b");
    bool wp = false;
    if (!f) { f = std::fopen(path.c_str(), "rb"); wp = true; }
    if (!f) return false;
    if (_fseeki64(f, 0, SEEK_END) != 0) { std::fclose(f); return false; }
    const long long size = _ftelli64(f);
    if (size < 512 || size / 512 > 0x0FFFFFFFLL) { std::fclose(f); return false; }
    file_ = f;
    writeProtected_ = wp;
    sectors_ = static_cast<std::uint32_t>(size / 512);
    path_ = path;
    reads = writes = 0;
    return true;
}

bool HdImage::openOverlay(const std::string& path, const std::string& overlayPath) {
    if (!open(path, true)) return false;
    std::FILE* o = std::fopen(overlayPath.c_str(), "r+b");
    bool fresh = false;
    if (!o) { o = std::fopen(overlayPath.c_str(), "w+b"); fresh = true; }
    if (!o) { close(); return false; }
    std::uint8_t hdr[kHeader] = {};
    if (!fresh) {
        const bool ok = std::fread(hdr, 1, kHeader, o) == kHeader && std::memcmp(hdr, kMagic, 8) == 0 &&
                        (hdr[8] | hdr[9] << 8 | hdr[10] << 16 | std::uint32_t(hdr[11]) << 24) == sectors_;
        if (!ok) { std::fclose(o); close(); return false; }          // another image's overlay (or damaged): refuse, never mix
        // index the records; a torn last record is ignored (and overwritten by the next append)
        std::uint8_t rec[kRecord];
        std::uint64_t off = kHeader;
        while (std::fread(rec, 1, kRecord, o) == kRecord) {
            const std::uint32_t lba = rec[0] | rec[1] << 8 | rec[2] << 16 | std::uint32_t(rec[3]) << 24;
            if (lba < sectors_) index_[lba] = off + 4;
            off += kRecord;
        }
    } else {
        std::memcpy(hdr, kMagic, 8);
        hdr[8] = sectors_ & 0xFF; hdr[9] = (sectors_ >> 8) & 0xFF; hdr[10] = (sectors_ >> 16) & 0xFF; hdr[11] = (sectors_ >> 24) & 0xFF;
        std::fwrite(hdr, 1, kHeader, o);
        std::fflush(o);
    }
    ovl_ = o; ovlPath_ = overlayPath; writeProtected_ = false;
    return true;
}

bool HdImage::discardOverlay() {
    if (!ovl_) return false;
    std::fclose(ovl_);
    ovl_ = std::fopen(ovlPath_.c_str(), "w+b");
    index_.clear();
    if (!ovl_) return false;
    std::uint8_t hdr[kHeader] = {};
    std::memcpy(hdr, kMagic, 8);
    hdr[8] = sectors_ & 0xFF; hdr[9] = (sectors_ >> 8) & 0xFF; hdr[10] = (sectors_ >> 16) & 0xFF; hdr[11] = (sectors_ >> 24) & 0xFF;
    std::fwrite(hdr, 1, kHeader, ovl_);
    std::fflush(ovl_);
    return true;
}

void HdImage::close() {
    if (ovl_) std::fclose(ovl_);
    if (file_) std::fclose(file_);
    ovl_ = file_ = nullptr; sectors_ = 0; path_.clear(); ovlPath_.clear(); writeProtected_ = false; index_.clear();
}

bool HdImage::readOne(std::uint32_t lba, std::uint8_t* out) {
    if (ovl_) {
        const auto it = index_.find(lba);
        if (it != index_.end()) return _fseeki64(ovl_, static_cast<long long>(it->second), SEEK_SET) == 0 && std::fread(out, 1, 512, ovl_) == 512;
    }
    return _fseeki64(file_, static_cast<long long>(lba) * 512, SEEK_SET) == 0 && std::fread(out, 1, 512, file_) == 512;
}

bool HdImage::writeOne(std::uint32_t lba, const std::uint8_t* in) {
    if (ovl_) {
        auto it = index_.find(lba);
        std::uint64_t off;
        if (it != index_.end()) off = it->second;
        else {
            if (_fseeki64(ovl_, 0, SEEK_END) != 0) return false;
            const long long end = _ftelli64(ovl_);
            const std::uint64_t recStart = kHeader + ((static_cast<std::uint64_t>(end) - kHeader) / kRecord) * kRecord;   // drop a torn tail
            if (_fseeki64(ovl_, static_cast<long long>(recStart), SEEK_SET) != 0) return false;
            const std::uint8_t id[4] = {std::uint8_t(lba), std::uint8_t(lba >> 8), std::uint8_t(lba >> 16), std::uint8_t(lba >> 24)};
            if (std::fwrite(id, 1, 4, ovl_) != 4) return false;
            off = recStart + 4;
        }
        if (it != index_.end() && _fseeki64(ovl_, static_cast<long long>(off), SEEK_SET) != 0) return false;
        if (std::fwrite(in, 1, 512, ovl_) != 512) return false;
        index_[lba] = off;
        return true;
    }
    return _fseeki64(file_, static_cast<long long>(lba) * 512, SEEK_SET) == 0 && std::fwrite(in, 1, 512, file_) == 512;
}

bool HdImage::read(std::uint32_t lba, std::uint32_t count, std::uint8_t* out) {
    static const bool trace = std::getenv("WST_HDTRACE") != nullptr;   // diagnostics: log every read request
    if (trace) std::fprintf(stderr, "HD read lba=%u count=%u\n", lba, count);
    if (!file_ || lba + count > sectors_ || lba + count < lba) return false;
    for (std::uint32_t i = 0; i < count; i++) if (!readOne(lba + i, out + std::size_t(i) * 512)) return false;
    reads += count;
    return true;
}

bool HdImage::write(std::uint32_t lba, std::uint32_t count, const std::uint8_t* in) {
    if (!file_ || writeProtected_ || lba + count > sectors_ || lba + count < lba) return false;
    for (std::uint32_t i = 0; i < count; i++) if (!writeOne(lba + i, in + std::size_t(i) * 512)) return false;
    if (ovl_) std::fflush(ovl_); else std::fflush(file_);
    writes += count;
    return true;
}

bool HdImage::looksByteSwapped() {
    std::uint8_t s0[512];
    if (!present() || !read(0, 1, s0)) return false;
    auto score = [&](bool sw) {
        int sc = 0; auto b = [&](int i) { return s0[sw ? (i ^ 1) : i]; };
        auto an = [](int c) { return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
        for (int k = 0; k < 4; ++k) { const int o = 0x1C6 + 12 * k; if ((b(o) & 1) && an(b(o + 1)) && an(b(o + 2)) && an(b(o + 3))) ++sc; }
        if (b(510) == 0x55 && b(511) == 0xAA) ++sc;
        return sc;
    };
    return score(true) > score(false);
}

}
