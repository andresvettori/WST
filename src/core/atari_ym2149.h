#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>

namespace wst {

// YM2149 PSG: 3 tone channels, noise, envelope, I/O ports. Clock 2 MHz derived from the CPU clock.
// Output: mono signed 16-bit samples at kSampleRate, drained by the host audio callback.
class AtariYm2149 {
public:
    static constexpr unsigned kSampleRate = 48000;

    AtariYm2149();
    void reset();
    bool handles(std::uint32_t address) const { return address >= 0xFF8800 && address <= 0xFF88FF; }
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);
    void tick(std::uint64_t cpuCycles);
    std::size_t drain(std::int16_t* out, std::size_t max);
    std::size_t available() const { return samples_.size(); }

    std::uint8_t reg(unsigned r) const { return regs_[r & 15]; }
    std::uint8_t portA() const { return regs_[14]; }   // floppy select/side, RTS/DTR, GPO
    unsigned tonePeriod(unsigned ch) const;
    unsigned noisePeriod() const { return regs_[6] & 0x1F ? regs_[6] & 0x1F : 1; }
    unsigned envelopePeriod() const;

private:
    std::array<std::uint8_t, 16> regs_{};
    std::uint8_t selected_ = 0;
    std::array<unsigned, 3> toneCount_{};
    std::array<bool, 3> toneOut_{};
    unsigned noiseCount_ = 0;
    std::uint32_t lfsr_ = 1;
    bool noiseOut_ = false;
    bool noiseToggle_ = false;
    unsigned envCount_ = 0;
    int envStep_ = 0;          // 0..31
    bool envHold_ = false, envUp_ = false;
    std::uint64_t clockRemainder_ = 0;     // in CPU-cycle * YM-clock units
    double accum_ = 0;
    unsigned accumCount_ = 0;
    double outPhase_ = 0;
    std::array<float, 32> volume_{};
    std::deque<std::int16_t> samples_;

    void restartEnvelope();
    void stepEnvelope();
    void chipStep();            // one step at YM clock / 8
};

} // namespace wst
