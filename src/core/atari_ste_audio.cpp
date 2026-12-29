#include "atari_ste_audio.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace wst {

void AtariSteAudio::reset() {
    control_ = mode_ = 0;
    start_ = end_ = counter_ = latchedStart_ = latchedEnd_ = 0;
    mwData_ = mwMask_ = 0;
    mwShift_ = 0;
    masterVol_ = 40; leftVol_ = rightVol_ = 20;
    updateGains();
    phase_ = srPhase_ = 0;
    curL_ = curR_ = 0;
    samples_.clear();
}

bool AtariSteAudio::handles(std::uint32_t a) const { return a >= 0xFF8900 && a <= 0xFF8925; }

std::uint8_t AtariSteAudio::read(std::uint32_t a) const {
    switch (a) {
    case 0xFF8901: return control_;
    case 0xFF8903: return (start_ >> 16) & 0xFF;
    case 0xFF8905: return (start_ >> 8) & 0xFF;
    case 0xFF8907: return start_ & 0xFE;
    case 0xFF8909: return (counter_ >> 16) & 0xFF;
    case 0xFF890B: return (counter_ >> 8) & 0xFF;
    case 0xFF890D: return counter_ & 0xFE;
    case 0xFF890F: return (end_ >> 16) & 0xFF;
    case 0xFF8911: return (end_ >> 8) & 0xFF;
    case 0xFF8913: return end_ & 0xFE;
    case 0xFF8921: return mode_;
    case 0xFF8922: case 0xFF8923: case 0xFF8924: case 0xFF8925: {
        // Transfer: 16 us, a bit per us (8 cycles). Data shifts left (zeros in) and reads 0 when done;
        // the mask rotates left and reads itself again when done.
        const bool isData = a < 0xFF8924;
        std::uint16_t v;
        if (!mwShift_) v = isData ? 0 : mwMask_;
        else {
            const unsigned n = (kMwCycles - mwShift_) / 8;
            v = isData ? static_cast<std::uint16_t>(mwData_ << n)
                       : static_cast<std::uint16_t>((mwMask_ << n) | (n ? mwMask_ >> (16 - n) : 0));
        }
        return (a & 1) ? (v & 0xFF) : (v >> 8);
    }
    default: return 0;
    }
}

void AtariSteAudio::write(std::uint32_t a, std::uint8_t v) {
    static const bool trace = std::getenv("WST_DMATRACE") != nullptr;
    if (trace) std::fprintf(stderr, "DMA w %06X=%02X (start=%06X end=%06X cnt=%06X ctl=%u mode=%02X)\n", a, v, start_, end_, counter_, control_, mode_);
    switch (a) {
    case 0xFF8901:
        {
            // A frame starts only on the 0->1 edge of the play bit (ASE SetControl, real STE): rewriting
            // $01 while playing changes nothing, which VBL-driven replayers rely on.
            const std::uint8_t old = control_;
            control_ = v & 3;
            if (!(old & 1) && (control_ & 1)) {
                counter_ = start_; latchedEnd_ = end_;
                if (counter_ == latchedEnd_ && !(control_ & 2)) control_ &= ~1;   // start==end, no repeat: off at once
            }
        }
        break;
    case 0xFF8903: start_ = (start_ & 0x00FFFF) | (std::uint32_t(v & 0x3F) << 16); break;
    case 0xFF8905: start_ = (start_ & 0xFF00FF) | (std::uint32_t(v) << 8); break;
    case 0xFF8907: start_ = (start_ & 0xFFFF00) | (v & 0xFE); break;
    case 0xFF890F: end_ = (end_ & 0x00FFFF) | (std::uint32_t(v & 0x3F) << 16); break;
    case 0xFF8911: end_ = (end_ & 0xFF00FF) | (std::uint32_t(v) << 8); break;
    case 0xFF8913: end_ = (end_ & 0xFFFF00) | (v & 0xFE); break;
    case 0xFF8921: mode_ = v & 0x83; break;
    case 0xFF8922: mwData_ = (mwData_ & 0x00FF) | (std::uint16_t(v) << 8); break;
    case 0xFF8923: mwData_ = (mwData_ & 0xFF00) | v; mwShift_ = kMwCycles; break;   // low byte write starts it
    case 0xFF8924: mwMask_ = (mwMask_ & 0x00FF) | (std::uint16_t(v) << 8); break;
    case 0xFF8925:
        mwMask_ = (mwMask_ & 0xFF00) | v;
        break;
    default: break;
    }
}

void AtariSteAudio::applyMicrowire() {
    // Extract the bits selected by the mask (MSB first) into a command word.
    std::uint32_t cmd = 0; unsigned bits = 0;
    for (int i = 15; i >= 0; --i)
        if (mwMask_ >> i & 1) { cmd = (cmd << 1) | ((mwData_ >> i) & 1); ++bits; }
    if (bits < 11) return;
    cmd &= 0x7FF;
    if ((cmd >> 9) != 2) return;                      // device address 10 = LMC1992
    const unsigned fn = (cmd >> 6) & 7, data = cmd & 0x3F;
    if (std::getenv("WST_DMATRACE")) std::fprintf(stderr, "DMA microwire fn=%u data=%u\n", fn, data);
    if (fn == 3) masterVol_ = data > 40 ? 40 : data;  // 0..40, 2 dB steps
    else if (fn == 4) leftVol_ = data > 20 ? 20 : data;
    else if (fn == 5) rightVol_ = data > 20 ? 20 : data;
    updateGains();
}

bool AtariSteAudio::advanceFrame() {
    static const bool trace = std::getenv("WST_DMATRACE") != nullptr;
    if (trace) std::fprintf(stderr, "DMA frame-end ctl=%u start=%06X end=%06X\n", control_, start_, end_);
    // End of frame: loop or stop; both raise the end-of-frame event.
    if (control_ & 2) counter_ = start_, latchedEnd_ = end_;
    else control_ &= ~1;
    return true;
}

void AtariSteAudio::fetch(const std::uint8_t* ram, std::size_t ramSize) {
    const bool mono = (mode_ & 0x80) != 0;
    auto at = [&](std::uint32_t a) -> std::int8_t { return a < ramSize ? static_cast<std::int8_t>(ram[a]) : 0; };
    curL_ = at(counter_);
    curR_ = mono ? curL_ : at(counter_ + 1);
    counter_ += mono ? 1 : 2;
}

bool AtariSteAudio::tick(std::uint64_t cycles, const std::uint8_t* ram, std::size_t ramSize) {
    constexpr std::uint64_t kCpuHz = 8021247;
    bool frameEnded = false;
    if (mwShift_) {
        if (cycles >= mwShift_) { mwShift_ = 0; applyMicrowire(); }
        else mwShift_ -= static_cast<unsigned>(cycles);
    }
    static const unsigned kSte[4] = {6258, 12517, 25033, 50066}, kTt[4] = {6292, 12584, 25168, 50337};   // STE vs TT030 DMA sample rates
    const unsigned rate = (tt_ ? kTt : kSte)[mode_ & 3];
    static const bool dmaTrace = std::getenv("WST_DMATRACE") != nullptr;
    if (dmaTrace) {                // buffer content when a frame starts: peak per 1 KB block
        static bool prev = false;
        if ((control_ & 1) && !prev) {
            std::fprintf(stderr, "DMA buffer %06X..%06X peaks/1KB:", counter_, latchedEnd_);
            for (std::uint32_t b = counter_; b < latchedEnd_ && b < ramSize; b += 1024) { int mx = 0; for (std::uint32_t i = b; i < b + 1024 && i < latchedEnd_ && i < ramSize; ++i) { int v = std::abs(static_cast<std::int8_t>(ram[i])); if (v > mx) mx = v; } std::fprintf(stderr, " %d", mx); }
            std::fprintf(stderr, "\n");
        }
        prev = (control_ & 1) != 0;
    }
    std::uint64_t remaining = cycles;
    while (remaining) {
        const std::uint64_t step = remaining;         // process in one chunk; loops below handle events
        remaining = 0;
        srPhase_ += step * rate;
        while (srPhase_ >= kCpuHz) {                  // a DMA sample frame is due
            srPhase_ -= kCpuHz;
            if (control_ & 1) {
                if (counter_ >= latchedEnd_) { frameEnded |= advanceFrame(); if (!(control_ & 1)) { curL_ = curR_ = 0; continue; } }
                fetch(ram, ramSize);
            } else { curL_ = curR_ = 0; }
        }
        phase_ += step * kOutputRate;
        while (phase_ >= kCpuHz) {
            phase_ -= kCpuHz;
            if (samples_.size() >= 2 * kOutputRate) { samples_.pop_front(); samples_.pop_front(); }
            samples_.push_back(static_cast<std::int16_t>(curL_ * 128 * gainL_ * 0.5f));
            samples_.push_back(static_cast<std::int16_t>(curR_ * 128 * gainR_ * 0.5f));
        }
    }
    return frameEnded;
}

std::size_t AtariSteAudio::drain(std::int16_t* out, std::size_t maxFrames) {
    std::size_t n = 0;
    while (n < maxFrames && samples_.size() >= 2) {
        out[2 * n] = samples_.front(); samples_.pop_front();
        out[2 * n + 1] = samples_.front(); samples_.pop_front();
        ++n;
    }
    return n;
}

} // namespace wst

namespace wst {
void AtariSteAudio::updateGains() {
    auto db = [](unsigned v, unsigned maxv) { return v ? std::pow(10.0f, -(float(maxv) - float(v)) * 2.0f / 20.0f) : 0.0f; };
    const float master = db(masterVol_, 40);
    gainL_ = master * db(leftVol_, 20);
    gainR_ = master * db(rightVol_, 20);
}
}
