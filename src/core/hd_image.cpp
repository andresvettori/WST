#include "hd_image.h"

namespace wst {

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

void HdImage::close() {
    if (file_) std::fclose(file_);
    file_ = nullptr; sectors_ = 0; path_.clear(); writeProtected_ = false;
}

bool HdImage::read(std::uint32_t lba, std::uint32_t count, std::uint8_t* out) {
    if (!file_ || lba + count > sectors_ || lba + count < lba) return false;
    if (_fseeki64(file_, static_cast<long long>(lba) * 512, SEEK_SET) != 0) return false;
    const std::size_t n = static_cast<std::size_t>(count) * 512;
    if (std::fread(out, 1, n, file_) != n) return false;
    reads += count;
    return true;
}

bool HdImage::write(std::uint32_t lba, std::uint32_t count, const std::uint8_t* in) {
    if (!file_ || writeProtected_ || lba + count > sectors_ || lba + count < lba) return false;
    if (_fseeki64(file_, static_cast<long long>(lba) * 512, SEEK_SET) != 0) return false;
    const std::size_t n = static_cast<std::size_t>(count) * 512;
    if (std::fwrite(in, 1, n, file_) != n) return false;
    std::fflush(file_);
    writes += count;
    return true;
}

}
