#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <memory>
#include "atari_acsi.h"
#include "stx_image.h"

namespace wst {

// Floppy image (.ST raw sector dump, 512-byte sectors).
struct FloppyImage {
    std::vector<std::uint8_t> data;
    std::string path;
    unsigned sectorsPerTrack = 9, sides = 2, tracks = 80;
    bool dirty = false;
    bool msa = false;            // source file is .MSA: repacked on flush
    bool writeProtected = false; // writes get WP error, never saved
    std::string savePath;        // where flush writes (empty = path); lets callers keep originals intact
    bool present() const { return !data.empty() || stx; }
    std::shared_ptr<StxImage> stx;   // Pasti .STX image: read-only, sector-accurate (ID fields, CRC errors, fuzzy bits, timing)
    bool configure();                                    // derive geometry from BPB/size
    std::uint8_t* sector(unsigned track, unsigned side, unsigned sector);  // sector is 1-based
};

// MSA (Magic Shadow Archiver) codec.
bool msaUnpack(const std::vector<std::uint8_t>& msa, std::vector<std::uint8_t>& raw);
std::vector<std::uint8_t> msaPack(const std::vector<std::uint8_t>& raw, unsigned spt, unsigned sides);

// ST DMA controller (FF8604-FF860F) + WD1772 floppy controller.
class AtariDmaFdc : public AcsiDma {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address);
    void write(std::uint32_t address, std::uint8_t value);
    void tick(std::uint64_t cpuCycles);

    void setMemory(std::uint8_t* ram, std::size_t size) { ram_ = ram; ramSize_ = size; }
    void setDmaWriteHook(std::function<void(std::uint32_t, std::uint32_t)> h) { dmaWriteHook_ = std::move(h); }   // DMA wrote RAM (address, length): the host drops stale CPU cache lines
    void setDriveSelect(std::uint8_t ymPortA);            // bit0 side (0=side 1), bit1/2 drive A/B active low
    bool irq() const { return intrq_ || acsi_.irq(); }  // INTRQ / HDC interrupt (GPIP5 low when asserted)
    AtariAcsi& acsi() { return acsi_; }
    bool toRam(const std::uint8_t* src, unsigned len) override;
    bool fromRam(std::uint8_t* dst, unsigned len) override;

    bool insertDisk(unsigned drive, std::vector<std::uint8_t> image, const std::string& path = {});
    bool loadDisk(unsigned drive, const std::string& path, bool writeProtect = false, const std::string& savePath = {});
    bool flushDisk(unsigned drive);
    bool ejectDisk(unsigned drive);                       // flushes pending writes, then leaves the drive empty (an empty drive reads as write protected)
    const FloppyImage& disk(unsigned drive) const { return disks_[drive & 1]; }

    std::uint32_t dmaAddress() const { return dmaAddress_; }
    unsigned sectorCount() const { return sectorCount_; }
    std::uint8_t statusRegister() const { return status_; }

private:
    enum class Op { None, TypeI, ReadSector, WriteSector, ReadAddress, WriteTrack, ReadTrack };

    std::uint8_t* ram_ = nullptr;
    std::size_t ramSize_ = 0;
    std::function<void(std::uint32_t, std::uint32_t)> dmaWriteHook_;
    std::uint32_t dmaAddress_ = 0;
    unsigned sectorCount_ = 0;
    std::uint16_t mode_ = 0;
    std::uint8_t hdcStatus_ = 0;
    bool dmaError_ = false;

    std::uint8_t command_ = 0, status_ = 0, track_ = 0, sector_ = 1, data_ = 0;
    bool typeI_ = true;
    bool intrq_ = false;
    bool stepOut_ = true;
    unsigned head_[2] = {0, 0};                          // physical head track per drive
    Op op_ = Op::None;
    std::int64_t countdown_ = 0;
    std::uint64_t motorUntil_ = 0;   // cycle until which the drive motor is on (status bit 7)
    std::uint64_t cycles_ = 0;
    std::array<FloppyImage, 2> disks_{};
    AtariAcsi acsi_;
    int drive_ = -1;                                      // selected drive (-1 none)
    unsigned side_ = 0;

    static constexpr unsigned kCyclesPerMs = 8021;
    static constexpr std::uint64_t kRevolution = 8021247 / 5;   // 300 RPM

    std::uint8_t readStatus();
    void writeCommand(std::uint8_t cmd);
    void complete();
    bool ready() const;
    FloppyImage* image() { return drive_ >= 0 ? &disks_[drive_] : nullptr; }
    void finishTypeI();
    void finishRead();
    void finishWrite();
    void finishReadStx(FloppyImage& img);
    struct StxSeg { unsigned size = 0; std::int64_t start = 0, end = 0; unsigned done = 0; std::vector<std::uint8_t> buf; };
    unsigned dmaBytes_ = 0;                               // bytes moved since the last whole 512 (the DMA sector count drops every 512)
    std::vector<StxSeg> stxSegs_;                         // sectors being transferred by the running Read Sector
    std::uint8_t stxFinal_ = 0;                           // status bits the running command ends with
    unsigned stxLastSector_ = 0;
    bool stxDmaErr_ = false;
    void stxSync(std::int64_t now);
    std::int64_t stxPlan(FloppyImage& img);               // cycles until the command completes on an STX image; picks the sector
    int stxSel_ = -1;
};

}
