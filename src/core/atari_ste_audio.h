#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>

namespace wst {

// STE DMA sound ($FF8900-$FF8925): 8-bit signed PCM, mono/stereo, 6258/12517/25033/50066 Hz,
// frame start/end/counter, loop mode, end-of-frame event (-> MFP Timer A input / GPIP7), Microwire volume.
class AtariSteAudio {
public:
    static constexpr unsigned kOutputRate = 48000;
    void setTt(bool t) { tt_ = t; }

    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);

    // Advances by CPU cycles. `ram` is read for samples. Returns true if a frame ended (event pulse).
    bool tick(std::uint64_t cpuCycles, const std::uint8_t* ram, std::size_t ramSize);
    // Stereo interleaved output at kOutputRate, after Microwire volume.
    std::size_t drain(std::int16_t* out, std::size_t maxFrames);
    std::size_t available() const { return samples_.size() / 2; }

    bool playing() const { return control_ & 1; }
    std::uint32_t counter() const { return counter_; }
    std::uint32_t frameStart() const { return start_; }
    std::uint32_t frameEnd() const { return end_; }
    unsigned sampleRate() const { return 6258u << (mode_ & 3); }
    unsigned volumeMaster() const { return masterVol_; }

private:
    std::uint8_t control_ = 0, mode_ = 0;
    std::uint32_t start_ = 0, end_ = 0, counter_ = 0, latchedStart_ = 0, latchedEnd_ = 0;
    std::uint16_t mwData_ = 0, mwMask_ = 0;
    unsigned mwShift_ = 0;               // remaining cycles of a Microwire transfer
    static constexpr unsigned kMwCycles = 128;
    unsigned masterVol_ = 40, leftVol_ = 20, rightVol_ = 20;
    float gainL_ = 1.0f, gainR_ = 1.0f;
    bool tt_ = false;                       // TT030: 32 MHz-derived DMA sample rates (Hatari dmaSnd.c)
    void updateGains();
    std::uint64_t phase_ = 0;            // output-rate accumulator in CPU-cycle units
    std::uint64_t srPhase_ = 0;
    std::int8_t curL_ = 0, curR_ = 0;
    std::deque<std::int16_t> samples_;

    void applyMicrowire();
    void fetch(const std::uint8_t* ram, std::size_t ramSize);
    bool advanceFrame();
};

} // namespace wst
