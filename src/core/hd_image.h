#pragma once
// Raw hard-disk image file (512-byte sectors), shared by the ACSI and IDE front ends.
#include <cstdint>
#include <cstdio>
#include <string>

namespace wst {

class HdImage {
public:
    HdImage() = default;
    ~HdImage() { close(); }
    HdImage(const HdImage&) = delete;
    HdImage& operator=(const HdImage&) = delete;

    bool open(const std::string& path, bool readOnly = false);   // tries r+b unless readOnly, else rb (then write-protected)
    void close();
    bool present() const { return file_ != nullptr; }
    bool writeProtected() const { return writeProtected_; }
    std::uint32_t sectors() const { return sectors_; }
    const std::string& path() const { return path_; }
    bool read(std::uint32_t lba, std::uint32_t count, std::uint8_t* out);
    bool write(std::uint32_t lba, std::uint32_t count, const std::uint8_t* in);
    std::uint32_t reads = 0, writes = 0;

private:
    std::FILE* file_ = nullptr;
    std::string path_;
    std::uint32_t sectors_ = 0;
    bool writeProtected_ = false;
};

}
