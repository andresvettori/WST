#pragma once
// Raw hard-disk image file (512-byte sectors), shared by the ACSI and IDE front ends.
// Overlay mode: the base image is opened read-only and never written; written sectors go to a side file
// (header + append-only records {lba, 512 bytes}, re-read at open), reads prefer the side file.
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

namespace wst {

class HdImage {
public:
    HdImage() = default;
    ~HdImage() { close(); }
    HdImage(const HdImage&) = delete;
    HdImage& operator=(const HdImage&) = delete;

    bool open(const std::string& path, bool readOnly = false);                          // r+b unless readOnly, else rb (then write-protected)
    bool openOverlay(const std::string& path, const std::string& overlayPath);          // base read-only + copy-on-write side file
    void close();
    bool present() const { return file_ != nullptr; }
    bool writeProtected() const { return writeProtected_; }
    bool overlay() const { return ovl_ != nullptr; }
    std::size_t overlaySectors() const { return index_.size(); }
    bool discardOverlay();                                                              // forget every write (side file emptied)
    std::uint32_t sectors() const { return sectors_; }
    const std::string& path() const { return path_; }
    bool read(std::uint32_t lba, std::uint32_t count, std::uint8_t* out);
    bool write(std::uint32_t lba, std::uint32_t count, const std::uint8_t* in);
    bool looksByteSwapped();   // sector 0 is an Atari/PC root sector only after swapping each byte pair (raw-drive image)
    std::uint32_t reads = 0, writes = 0;

private:
    std::FILE* file_ = nullptr;
    std::FILE* ovl_ = nullptr;
    std::string path_, ovlPath_;
    std::uint32_t sectors_ = 0;
    bool writeProtected_ = false;
    std::unordered_map<std::uint32_t, std::uint64_t> index_;   // lba -> offset of its data in the side file
    bool readOne(std::uint32_t lba, std::uint8_t* out);
    bool writeOne(std::uint32_t lba, const std::uint8_t* in);
};

}
