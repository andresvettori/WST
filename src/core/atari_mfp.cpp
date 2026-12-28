#include "atari_mfp.h"

namespace wst {

void AtariMfp::reset() {
    registers_.fill(0);
    timerCounter_.fill(0);
    timerReload_.fill(0);
    timerPrescalerAccumulator_.fill(0);
    timerMode_.fill(0);
    timerInput_.fill(false);
    mfpClockRemainder_ = 0;
    gpipIn_ = mono_ ? 0x7E : 0xFE;  // idle ST lines: mono-detect=1 (colour), FDC/ACIA inactive (high)
    gpipOut_ = 0;
}

unsigned AtariMfp::registerIndex(std::uint32_t address) const {
    return (address - kBase) / 2;
}

bool AtariMfp::handles(std::uint32_t address) const {
    return address >= kBase && address <= kBase + 2 * 23 && (address & 1) == 1;
}

std::uint8_t AtariMfp::read(std::uint32_t address) const {
    if (!handles(address)) return 0;
    const unsigned index = registerIndex(address);
    if (index == 0) return (gpipIn_ & ~registers_[2]) | (gpipOut_ & registers_[2]);
    if (index >= 15 && index <= 18) {
        return static_cast<std::uint8_t>(timerCounter_[index - 15] & 0xff);
    }
    return registers_[index];
}

void AtariMfp::write(std::uint32_t address, std::uint8_t value) {
    if (!handles(address)) return;
    const unsigned index = registerIndex(address);
    switch (index) {
    case 3: case 4:  // IERA/IERB: disabling a channel also clears its pending bit
        registers_[index] = value;
        registers_[index + 2] &= value;
        return;
    case 5: case 6: case 7: case 8:  // IPR/ISR: writing 0 clears, 1 leaves unchanged
        registers_[index] &= value;
        return;
    case 11:
        registers_[11] = value;
        if (!(value & 0x08)) { registers_[7] = 0; registers_[8] = 0; }  // auto EOI: no in-service
        return;
    case 12: case 13: {  // TACR/TBCR
        const unsigned t = index - 12;
        registers_[index] = value;
        timerMode_[t] = value & 0x0F;
        if (value & 0x10) timerCounter_[t] = timerReload_[t];  // reset bit
        return;
    }
    case 14:  // TCDCR: C bits 6-4, D bits 2-0 (delay mode only)
        registers_[index] = value & 0x77;
        timerMode_[2] = (value >> 4) & 7;
        timerMode_[3] = value & 7;
        return;
    case 15: case 16: case 17: case 18: {
        const unsigned t = index - 15;
        const std::uint16_t v = value ? value : 256;
        timerReload_[t] = v;
        if (timerMode_[t] == 0) timerCounter_[t] = v;  // loads at once only while stopped
        registers_[index] = value;
        return;
    }
    default:
        registers_[index] = value;
        if (index == 0) gpipOut_ = value;
    }
}

void AtariMfp::raise(unsigned channel) {
    // A channel only latches pending while enabled in IER.
    const std::uint8_t bit = static_cast<std::uint8_t>(1u << (channel & 7));
    if (channel >= 8) { if (registers_[3] & bit) registers_[5] |= bit; }
    else { if (registers_[4] & bit) registers_[6] |= bit; }
}

void AtariMfp::setGPIPLine(unsigned line, bool level) {
    if (line > 7) return;
    const std::uint8_t mask = static_cast<std::uint8_t>(1u << line);
    const bool old = (gpipIn_ & mask) != 0;
    if (old == level) return;
    if (level) gpipIn_ |= mask;
    else gpipIn_ &= static_cast<std::uint8_t>(~mask);

    // AER bit set = interrupt on low->high, clear = high->low.
    const bool aerRising = (registers_[1] & mask) != 0;
    if (level == aerRising) {
        constexpr std::uint8_t channels[8] = {0,1,2,3,6,7,14,15};
        raise(channels[line]);
    }
}

bool AtariMfp::inService(unsigned channel) const {
    return ((channel >= 8 ? registers_[7] >> (channel - 8) : registers_[8] >> channel) & 1) != 0;
}

int AtariMfp::highestPending() const {
    for (int channel = 15; channel >= 0; --channel) {
        // An in-service channel (software EOI) blocks itself and every lower priority.
        if ((registers_[11] & 0x08) && inService(channel)) return -1;
        const std::uint8_t bit = static_cast<std::uint8_t>(1u << (channel & 7));
        const bool pending = channel >= 8 ? (registers_[5] & registers_[9] & bit)
                                          : (registers_[6] & registers_[10] & bit);
        if (pending) return channel;
    }
    return -1;
}

bool AtariMfp::interruptPending() const { return highestPending() >= 0; }

std::uint8_t AtariMfp::acknowledgeVector() {
    const int channel = highestPending();
    if (channel < 0) return 24;  // spurious
    if (channel < 8) registers_[6] &= static_cast<std::uint8_t>(~(1u << channel));
    else registers_[5] &= static_cast<std::uint8_t>(~(1u << (channel - 8)));
    const std::uint8_t vr = registers_[11];
    if (vr & 0x08) {
        if (channel >= 8) registers_[7] |= static_cast<std::uint8_t>(1u << (channel - 8));
        else registers_[8] |= static_cast<std::uint8_t>(1u << channel);
    }
    return static_cast<std::uint8_t>((vr & 0xF0) | channel);
}

void AtariMfp::timerUnderflow(unsigned timer) {
    timerCounter_[timer] = timerReload_[timer];
    constexpr std::uint8_t channels[4] = {13, 8, 5, 4};
    raise(channels[timer]);
}

void AtariMfp::decrementTimer(unsigned t) {
    if (timerCounter_[t] == 0) timerCounter_[t] = timerReload_[t] ? timerReload_[t] : 256;
    if (--timerCounter_[t] == 0) timerUnderflow(t);
}

void AtariMfp::timerEvent(unsigned timer) {
    if (timer < 2 && timerMode_[timer] == 8) decrementTimer(timer);
}

void AtariMfp::setTimerInput(unsigned timer, bool level) {
    if (timer < 2) timerInput_[timer] = level;
}

void AtariMfp::tick(std::uint64_t cpuCycles) {
    const std::uint64_t scaled = mfpClockRemainder_ + cpuCycles * 2457600;
    const std::uint64_t clocks = scaled / 8021247;
    mfpClockRemainder_ = scaled % 8021247;
    constexpr std::uint16_t prescale[8] = {0,4,10,16,50,64,100,200};
    for (unsigned t = 0; t < 4; ++t) {
        const std::uint8_t mode = timerMode_[t];
        if (mode == 0 || mode == 8) continue;
        // Modes 1-7 delay; A/B modes 9-15 pulse-width (count only while input high).
        if (mode > 7 && !timerInput_[t]) continue;
        const unsigned div = prescale[mode & 7];
        if (div == 0) continue;
        timerPrescalerAccumulator_[t] += static_cast<std::uint16_t>(clocks);
        while (timerPrescalerAccumulator_[t] >= div) {
            timerPrescalerAccumulator_[t] -= div;
            decrementTimer(t);
        }
    }
}

} // namespace wst
