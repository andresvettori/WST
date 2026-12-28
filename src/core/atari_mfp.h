#pragma once

#include <array>
#include <cstdint>

// Adapted from the MIT-licensed esp32ste MFP 68901 implementation.
// Copyright (c) 2026 Robert Lucencic. See THIRD_PARTY_NOTICES.md.

namespace wst {

class AtariMfp {
public:
    void reset();
    void setBase(std::uint32_t b) { kBase = b; }   // register window start (TT second MFP at $FFFA81)
    void setMonochrome(bool m) { mono_ = m; }   // monitor-detect pin (GPIP7): low = monochrome monitor; survives reset()
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);
    void tick(std::uint64_t cpuCycles);
    bool interruptPending() const;
    void setGPIPLine(unsigned line, bool level);
    std::uint8_t acknowledgeVector();

    // Event/pulse inputs for timers A (0) and B (1): TAI/TBI (B is GLUE DE on ST).
    void timerEvent(unsigned timer);
    void setTimerInput(unsigned timer, bool level);
    bool inService(unsigned channel) const;
    // Highest-priority deliverable channel (0-15), or -1 if none.
    int highestPending() const;

private:
    std::array<std::uint8_t, 24> registers_{};
    std::array<std::uint16_t, 4> timerCounter_{};
    std::array<std::uint16_t, 4> timerReload_{};
    std::array<std::uint16_t, 4> timerPrescalerAccumulator_{};
    std::array<std::uint8_t, 4> timerMode_{};
    std::array<bool, 4> timerInput_{};
    std::uint64_t mfpClockRemainder_ = 0;
    bool mono_ = false;
    std::uint8_t gpipIn_ = 0xFE;
    std::uint8_t gpipOut_ = 0;
    std::uint32_t kBase = 0xFFFA01;

    unsigned registerIndex(std::uint32_t address) const;
    void timerUnderflow(unsigned timer);
    void decrementTimer(unsigned timer);
    void raise(unsigned channel);
};

} // namespace wst
