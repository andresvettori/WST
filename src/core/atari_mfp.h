#pragma once

#include <array>
#include <cstdint>

// Adapted from the MIT-licensed esp32ste MFP 68901 implementation.
// Copyright (c) 2026 Robert Lucencic. See THIRD_PARTY_NOTICES.md.

namespace wst {

class AtariMfp {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);
    void tick(std::uint64_t cpuCycles);
    bool interruptPending() const;
    void setGPIPLine(unsigned line, bool level);
    void acknowledge();
    std::uint8_t acknowledgeVector();

private:
    std::array<std::uint8_t, 24> registers_{};
    std::array<std::uint16_t, 4> timerCounter_{};
    std::array<std::uint16_t, 4> timerReload_{};
    std::array<std::uint16_t, 4> timerPrescalerAccumulator_{};
    std::array<std::uint8_t, 4> timerMode_{};
    std::uint64_t mfpClockRemainder_ = 0;
    std::uint8_t gpipIn_ = 0;
    std::uint8_t gpipOut_ = 0;
    static constexpr std::uint32_t kBase = 0xFFFA01;

    unsigned registerIndex(std::uint32_t address) const;
    void timerUnderflow(unsigned timer);
};

} // namespace wst
