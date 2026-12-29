#pragma once
// ACSI bus: up to 8 devices on image files, reached through the DMA chip's HDC select ($FF8604 with mode bit 3).
// 6-byte ACSI commands and ICD's extended form ($1F + SCSI command), as TOS/AHDI/HDDRIVER/ICD drivers use them.
#include <cstdint>
#include "hd_image.h"

namespace wst {

struct AcsiDma {                       // the DMA chip as the devices see it
    virtual bool toRam(const std::uint8_t* src, unsigned len) = 0;      // false once the sector count has run out
    virtual bool fromRam(std::uint8_t* dst, unsigned len) = 0;
    virtual ~AcsiDma() = default;
};

class AtariAcsi {
public:
    static constexpr unsigned kDevices = 8;
    bool attach(unsigned dev, const std::string& path, bool readOnly = false, const std::string& overlayPath = {}) {
        if (dev >= kDevices || !(overlayPath.empty() ? disk_[dev].open(path, readOnly) : disk_[dev].openOverlay(path, overlayPath))) return false;
        swap_[dev] = disk_[dev].looksByteSwapped();
        return true;
    }
    void detach(unsigned dev) { if (dev < kDevices) disk_[dev].close(); }
    bool present() const { for (const auto& d : disk_) if (d.present()) return true; return false; }
    const HdImage& drive(unsigned dev) const { return disk_[dev & 7]; }

    void setDma(AcsiDma* d) { dma_ = d; }
    void reset() { dev_ = -1; busy_ = 0; count_ = 0; irq_ = false; }
    void commandByte(std::uint8_t byte, bool first);
    std::uint8_t status() { irq_ = false; return status_; }
    void tick(std::uint64_t cpuCycles);
    bool irq() const { return irq_; }
    bool hasDevice(unsigned dev) const { return dev < kDevices && disk_[dev].present(); }

private:
    enum Err { E_NONE, E_ADDRESS, E_READ, E_WRITE, E_OPCODE, E_LUN, E_PROTECTED };
    HdImage disk_[kDevices];
    bool swap_[kDevices] = {};   // raw-drive (byte-pair swapped) image
    Err sense_[kDevices] = {};
    AcsiDma* dma_ = nullptr;
    int dev_ = -1;
    std::uint8_t bytes_[16] = {};
    int count_ = 0, length_ = 0;
    std::int64_t busy_ = 0;
    std::uint8_t status_ = 0;
    bool irq_ = false;
    std::uint8_t buffer_[512];

    const std::uint8_t* scsi(std::uint8_t& op) const;
    std::uint32_t transferBytes() const;
    std::uint8_t fail(Err e) { sense_[dev_] = e; return 2; }
    std::uint8_t execute();
    std::uint8_t readSectors(std::uint32_t lba, std::uint32_t n);
    std::uint8_t writeSectors(std::uint32_t lba, std::uint32_t n);
    void reply(const std::uint8_t* data, unsigned len, unsigned allowed);
};

}
