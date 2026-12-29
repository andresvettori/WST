#pragma once

#include <array>
#include <cstdint>
#include <ctime>

// TT030 NVRAM/RTC: a MC146818A at $FF8961 (index) / $FF8963 (data): 14 clock/control bytes + 50 bytes of RAM.
// Register semantics follow Hatari's falcon/nvram.c (reimplemented): binary 24 h mode, VRT set, status C cleared on read,
// the clock registers read the host time. No alarm/periodic interrupts yet.
namespace wst {

class AtariNvram {
public:
    AtariNvram() { reset(); }

    void reset() {
        ram_ = kDefault;
        setChecksum();
        index_ = 0;
    }
    bool handles(std::uint32_t a) const { return a == 0xFF8961 || a == 0xFF8963; }

    std::uint8_t read(std::uint32_t a) {
        if (a == 0xFF8961) return index_;
        if (index_ <= 9 && index_ != 1 && index_ != 3 && index_ != 5) return clockReg(index_);
        const std::uint8_t v = ram_[index_];
        if (index_ == 0x0C) ram_[0x0C] = 0;
        return v;
    }
    void write(std::uint32_t a, std::uint8_t v) {
        if (a == 0xFF8961) { if (v < ram_.size()) index_ = v; return; }
        if (index_ == 0x0C || index_ == 0x0D) return;   // read-only status registers
        if (index_ == 0x0A) v = static_cast<std::uint8_t>((v & 0x7F) | (ram_[0x0A] & 0x80));
        ram_[index_] = v;
    }

private:
    static constexpr std::array<std::uint8_t, 64> kDefault = {
        48, 255, 21, 255, 23, 255, 1, 25, 3, 33,   // clock/alarm
        42, 0x06, 0, 0x80,                         // A..D: B = 24 h + binary, D = VRT
        0, 0, 0, 0, 0, 0, 0, 0, 17, 46, 32, 1, 255, 0, 1, 10, 135, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    std::uint8_t clockReg(unsigned i) const {
        std::time_t t = std::time(nullptr);
        std::tm tmv{};
#ifdef _WIN32
        localtime_s(&tmv, &t);
#else
        localtime_r(&t, &tmv);
#endif
        switch (i) {
        case 0: return static_cast<std::uint8_t>(tmv.tm_sec);
        case 2: return static_cast<std::uint8_t>(tmv.tm_min);
        case 4: return static_cast<std::uint8_t>(tmv.tm_hour);
        case 6: return static_cast<std::uint8_t>(tmv.tm_wday + 1);
        case 7: return static_cast<std::uint8_t>(tmv.tm_mday);
        case 8: return static_cast<std::uint8_t>(tmv.tm_mon + 1);
        default: return static_cast<std::uint8_t>(tmv.tm_year - 68);   // the TT clock counts years from 1968 (Hatari nvram.c: host year - 68)
        }
    }
    void setChecksum() {
        std::uint8_t sum = 0;
        for (unsigned i = 14; i <= 61; ++i) sum = static_cast<std::uint8_t>(sum + ram_[i]);
        ram_[62] = static_cast<std::uint8_t>(~sum);
        ram_[63] = sum;
    }

    std::array<std::uint8_t, 64> ram_{};
    std::uint8_t index_ = 0;
};

} // namespace wst
