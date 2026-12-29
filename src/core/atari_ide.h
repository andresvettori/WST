#pragma once
// Falcon-style IDE port ($F00000-$F0003F): two ATA drives on image files. Same register layout as Hatari and
// esp32ste (data at $F00000/2, task file at $F00005..$F0001D four bytes apart, alternate status at $F00039).
// Used by EmuTOS, TOS 2.06 + HDDRIVER's IDE module, and TOS 4.
#include <array>
#include <cstdint>
#include <vector>
#include "hd_image.h"

namespace wst {

class AtariIde {
public:
    static constexpr std::uint32_t kBase = 0xF00000, kEnd = 0xF00040;
    bool handles(std::uint32_t a) const { return present() && a >= kBase && a < kEnd; }
    bool present() const { return drive_[0].present() || drive_[1].present(); }
    bool attach(unsigned n, const std::string& path, bool readOnly = false, const std::string& overlayPath = {});   // overlayPath: copy-on-write mode
    void detach(unsigned n) { if (n < 2) drive_[n].close(); }
    const HdImage& drive(unsigned n) const { return drive_[n & 1]; }

    void reset();
    std::uint8_t read8(std::uint32_t a);
    void write8(std::uint32_t a, std::uint8_t v);
    void tick(std::uint64_t cpuCycles);
    bool irq() const { return intrq_; }                 // drive INTRQ (GPIP 5 low while raised)

private:
    static constexpr unsigned kBlockMax = 16;
    struct Geometry { std::uint16_t cyl = 0, heads = 16, spt = 63, curHeads = 16, curSpt = 63; };
    HdImage drive_[2];
    Geometry geo_[2];
    bool swap_[2] = {false, false};   // image holds the raw drive byte order (little-endian words): swap each byte pair on the data port

    std::uint8_t error_ = 0, features_ = 0, count_ = 1, sector_ = 1, cylLo_ = 0, cylHi_ = 0, sdh_ = 0xA0;
    std::uint8_t status_ = 0x50, control_ = 0, command_ = 0;
    bool intrq_ = false;
    std::array<std::uint8_t, 512 * kBlockMax> buf_{};
    unsigned pos_ = 0, len_ = 0;
    std::int64_t wait_ = 0;
    unsigned left_ = 0, multiple_ = 0;
    std::uint32_t lba_ = 0;
    std::uint8_t latch_ = 0;                            // data register: high byte read/written, low byte pending

    HdImage* selected() { HdImage& d = drive_[(sdh_ >> 4) & 1]; return d.present() ? &d : nullptr; }
    Geometry& geo() { return geo_[(sdh_ >> 4) & 1]; }
    void setIntrq(bool on);
    bool address(std::uint32_t& lba);
    void advance(std::uint32_t lba);
    void finish(std::uint8_t err);
    unsigned blockSize() const;
    void readBlock();
    void identify();
    void command(std::uint8_t cmd);
    void step();
    std::uint16_t dataRead();
    void dataWrite(std::uint16_t v);
};

}
