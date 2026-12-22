#pragma once

#include <array>
#include <cstdint>

// Adapted from the MIT-licensed esp32ste Atari ST/STE video implementation.
// Copyright (c) 2026 Robert Lucencic. See THIRD_PARTY_NOTICES.md.

namespace wst {

class AtariShifter {
public:
    void reset();
    bool handlesRead(std::uint32_t address) const;
    bool handlesWrite(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);

private:
    std::array<std::uint8_t, 16> palette_{};
    std::uint8_t baseHigh_ = 0;
    std::uint8_t baseMid_ = 0;
    std::uint8_t baseLow_ = 0;
    std::uint8_t lineOffset_ = 0;
    std::uint8_t sync_ = 0;
    std::uint8_t mode_ = 0;
    std::uint8_t lineOffsetSte_ = 0;
    std::uint8_t hscroll_ = 0;
    std::uint8_t vscroll_ = 0;
};

} // namespace wst
