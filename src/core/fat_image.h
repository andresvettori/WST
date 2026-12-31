#pragma once
// Editing of FAT12/FAT16 disk images (Atari floppies .st, hard-disk images with a DOS MBR or an Atari AHDI root sector).
// Works on the image file in place, one sector at a time, so a 4 GB image is never loaded whole.
// Not covered: FAT32, long file names (ignored on read), bad-cluster handling beyond skipping them.
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace wst {

struct FatEntry {
    std::string name;                 // "NAME.EXT"
    bool dir = false;
    std::uint32_t size = 0;
    std::uint8_t attr = 0;
    std::uint16_t date = 0, time = 0; // DOS format
};

struct FatPartInfo {
    std::string kind;                 // "floppy", "DOS", "GEM", "BGM"
    std::uint64_t startLba = 0;       // 512-byte sectors from the start of the image
    std::uint64_t sectors = 0;
    bool usable = false;              // a FAT12/16 volume that mount() accepts
    int fatBits = 0;
    std::string label;
    std::string note;                 // why it is not usable
};

class FatImage {
public:
    FatImage() = default;
    ~FatImage() { close(); }
    FatImage(const FatImage&) = delete;
    FatImage& operator=(const FatImage&) = delete;

    bool open(const std::string& path, bool writable, std::string& error);   // finds the partitions
    void close();
    const std::vector<FatPartInfo>& partitions() const { return parts_; }
    bool byteSwapped() const { return swapped_; }

    bool mount(std::size_t partition, std::string& error);
    std::string label() const { return label_; }
    int fatBits() const { return fatBits_; }
    std::uint64_t totalBytes() const { return std::uint64_t(clusters_) * clusterBytes_; }
    std::uint64_t freeBytes() const;

    // Paths use '/' or '\', relative to the volume root; "" or "/" is the root.
    bool list(const std::string& dir, std::vector<FatEntry>& out, std::string& error);
    bool readFile(const std::string& path, std::vector<std::uint8_t>& out, std::string& error);
    bool writeFile(const std::string& dir, const std::string& name, const std::vector<std::uint8_t>& data, bool overwrite, std::string& error);
    bool makeDir(const std::string& dir, const std::string& name, std::string& error);
    bool remove(const std::string& path, std::string& error);     // a file, or a folder with everything inside
    bool rename(const std::string& path, const std::string& newName, std::string& error);
    bool flush(std::string& error);                                // FAT copies

private:
    struct Dir { std::uint32_t cluster = 0; std::vector<std::uint8_t> data; std::vector<std::uint32_t> chain; };

    bool readSectors(std::uint64_t lba, std::uint32_t count, std::uint8_t* out);
    bool writeSectors(std::uint64_t lba, std::uint32_t count, const std::uint8_t* in);
    bool readLogical(std::uint64_t sector, std::uint32_t count, std::uint8_t* out);
    bool writeLogical(std::uint64_t sector, std::uint32_t count, const std::uint8_t* in);
    std::uint32_t fatGet(std::uint32_t c) const;
    void fatSet(std::uint32_t c, std::uint32_t v);
    bool isEnd(std::uint32_t v) const { return fatBits_ == 12 ? v >= 0xFF8 : v >= 0xFFF8; }
    bool chainOf(std::uint32_t first, std::vector<std::uint32_t>& chain, std::string& error);
    bool readCluster(std::uint32_t c, std::uint8_t* out);
    bool writeCluster(std::uint32_t c, const std::uint8_t* in);
    bool loadDir(std::uint32_t cluster, Dir& d, std::string& error);
    bool saveDir(const Dir& d, std::string& error);
    bool growDir(Dir& d, std::string& error);
    bool resolveDir(const std::string& path, Dir& d, std::string& error);
    bool allocate(std::size_t n, std::vector<std::uint32_t>& chain, std::string& error);
    void freeChain(const std::vector<std::uint32_t>& chain);
    int findSlot(const Dir& d, const std::string& name11) const;
    int freeSlot(Dir& d, std::string& error);
    bool splitPath(const std::string& path, std::string& dir, std::string& name);
    bool removeEntry(Dir& parent, int slot, int depth, std::string& error);
    bool needWritable(std::string& error) const;

    std::FILE* f_ = nullptr;
    bool writable_ = false, swapped_ = false, probing_ = false;
    std::vector<FatPartInfo> parts_;
    // mounted volume (sizes in logical sectors of bps_ bytes)
    std::uint64_t base_ = 0;
    std::uint32_t bps_ = 512, spc_ = 0, reserved_ = 0, nfats_ = 0, rootEntries_ = 0, fatSectors_ = 0, rootSectors_ = 0, dataStart_ = 0, clusters_ = 0;
    std::uint32_t clusterBytes_ = 0;
    int fatBits_ = 0;
    std::vector<std::uint8_t> fat_;
    bool fatDirty_ = false;
    std::string label_;
};

// New, empty images (FAT12 floppy 360/720/1440 KB; FAT16 hard disk of 4..2000 MB with a DOS MBR or an Atari AHDI root sector).
// The file must not exist unless `overwrite`.
bool createBlankFloppy(const std::string& path, unsigned kb, const std::string& label, bool overwrite, std::string& error);
bool createBlankHdd(const std::string& path, unsigned sizeMb, const std::string& label, bool ahdi, bool overwrite, std::string& error);

} // namespace wst
