#include "atari_ym2149.h"

#include <cmath>

namespace wst {

AtariYm2149::AtariYm2149() {
    volume_[0] = 0;
    for (int i = 1; i < 32; ++i) volume_[i] = static_cast<float>(std::pow(10.0, -1.5 * (31 - i) / 20.0));
    reset();
}

void AtariYm2149::reset() {
    regs_.fill(0);
    regs_[7] = 0xFF;
    selected_ = 0;
    toneCount_.fill(0);
    toneOut_.fill(false);
    noiseCount_ = 0;
    lfsr_ = 1;
    noiseOut_ = false;
    noiseToggle_ = false;
    envCount_ = 0;
    envStep_ = 0;
    envHold_ = true;
    envUp_ = false;
    clockRemainder_ = 0;
    accum_ = 0;
    accumCount_ = 0;
    outPhase_ = 0;
    samples_.clear();
}

unsigned AtariYm2149::tonePeriod(unsigned ch) const {
    const unsigned p = regs_[ch * 2] | ((regs_[ch * 2 + 1] & 0x0F) << 8);
    return p ? p : 1;
}

unsigned AtariYm2149::envelopePeriod() const {
    const unsigned p = regs_[11] | (regs_[12] << 8);
    return p ? p : 1;
}

std::uint8_t AtariYm2149::read(std::uint32_t address) const {
    if ((address & 3) != 0) return 0xFF;
    static constexpr std::uint8_t masks[16] = {0xFF, 0x0F, 0xFF, 0x0F, 0xFF, 0x0F, 0x1F, 0xFF,
                                               0x1F, 0x1F, 0x1F, 0xFF, 0xFF, 0x0F, 0xFF, 0xFF};
    return regs_[selected_] & masks[selected_];
}

void AtariYm2149::write(std::uint32_t address, std::uint8_t value) {
    switch (address & 3) {
    case 0: selected_ = value & 0x0F; break;       // register select
    case 2:
        regs_[selected_] = value;
        if (selected_ == 13) restartEnvelope();
        break;
    default: break;
    }
}

void AtariYm2149::restartEnvelope() {
    const unsigned shape = regs_[13] & 0x0F;
    const bool attack = (shape & 4) != 0;
    envUp_ = attack;
    envStep_ = attack ? 0 : 31;
    envHold_ = false;
    envCount_ = 0;
}

void AtariYm2149::stepEnvelope() {
    if (envHold_) return;
    const unsigned shape = regs_[13] & 0x0F;
    envStep_ += envUp_ ? 1 : -1;
    if (envStep_ >= 0 && envStep_ <= 31) return;
    // End of a ramp: continue, hold, or alternate per the shape bits.
    const bool cont = (shape & 8) != 0;
    const bool attack = (shape & 4) != 0;
    const bool alternate = (shape & 2) != 0;
    const bool hold = (shape & 1) != 0;
    if (!cont) {                                    // shapes 0-7: one ramp then silence
        envStep_ = 0;
        envHold_ = true;
        return;
    }
    if (hold) {
        envStep_ = (attack != alternate) ? 31 : 0;  // hold at final level
        envHold_ = true;
        return;
    }
    if (alternate) envUp_ = !envUp_;                // reverse direction
    envStep_ = envUp_ ? 0 : 31;
}

void AtariYm2149::chipStep() {
    for (unsigned c = 0; c < 3; ++c) {
        if (++toneCount_[c] >= tonePeriod(c)) { toneCount_[c] = 0; toneOut_[c] = !toneOut_[c]; }
    }
    if (++noiseCount_ >= noisePeriod() * 2) {
        noiseCount_ = 0;
        const std::uint32_t bit = (lfsr_ ^ (lfsr_ >> 3)) & 1;   // 17-bit LFSR
        lfsr_ = (lfsr_ >> 1) | (bit << 16);
        noiseOut_ = (lfsr_ & 1) != 0;
    }
    if (++envCount_ >= envelopePeriod()) { envCount_ = 0; stepEnvelope(); }

    const std::uint8_t mixer = regs_[7];
    float sum = 0;
    for (unsigned c = 0; c < 3; ++c) {
        const bool tone = toneOut_[c] || (mixer >> c & 1);
        const bool noise = noiseOut_ || (mixer >> (c + 3) & 1);
        if (!(tone && noise)) continue;
        const std::uint8_t v = regs_[8 + c];
        const unsigned level = (v & 0x10) ? static_cast<unsigned>(envStep_) : ((v & 0x0F) ? (v & 0x0F) * 2 + 1 : 0u);
        sum += volume_[level & 31];
    }
    accum_ += sum / 3.0f;
    ++accumCount_;
}

void AtariYm2149::tick(std::uint64_t cpuCycles) {
    // YM clock 2 MHz; chip step every 8 YM clocks => 250 kHz; CPU 8.021247 MHz.
    constexpr std::uint64_t kCpuHz = 8021247, kStepHz = 250000;
    clockRemainder_ += cpuCycles * kStepHz;
    std::uint64_t steps = clockRemainder_ / kCpuHz;
    clockRemainder_ %= kCpuHz;
    while (steps--) {
        chipStep();
        outPhase_ += kSampleRate;
        if (outPhase_ >= kStepHz) {                 // emit one box-filtered sample
            outPhase_ -= kStepHz;
            const double avg = accumCount_ ? accum_ / accumCount_ : 0.0;
            accum_ = 0;
            accumCount_ = 0;
            if (samples_.size() >= kSampleRate) samples_.pop_front();
            samples_.push_back(static_cast<std::int16_t>(avg * 12000));
        }
    }
}

std::size_t AtariYm2149::drain(std::int16_t* out, std::size_t max) {
    std::size_t n = 0;
    while (n < max && !samples_.empty()) { out[n++] = samples_.front(); samples_.pop_front(); }
    return n;
}

} // namespace wst
