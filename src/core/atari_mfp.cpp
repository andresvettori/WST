#include "atari_mfp.h"

namespace wst {

void AtariMfp::reset() {
    registers_.fill(0);
    timerCounter_.fill(0);
    timerReload_.fill(0);
    timerPrescalerAccumulator_.fill(0);
    timerMode_.fill(0);
    mfpClockRemainder_ = 0;
    gpipIn_ = gpipOut_ = 0;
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
        const unsigned timer = index == 15 ? 0 : index == 16 ? 1 : index == 17 ? 2 : 3;
        return static_cast<std::uint8_t>(timerCounter_[timer] & 0xff);
    }
    return registers_[registerIndex(address)];
}

void AtariMfp::write(std::uint32_t address, std::uint8_t value) {
    if (!handles(address)) return;
    const unsigned index = registerIndex(address);
    registers_[index] = value;
    if (index == 0) gpipOut_ = value;
    if (index == 12) { timerMode_[0] = value & 0x0F; if (!value) timerCounter_[0] = timerReload_[0]; }
    if (index == 13) { timerMode_[1] = value & 0x0F; if (!value) timerCounter_[1] = timerReload_[1]; }
    if (index == 14) {
        timerMode_[2] = (value >> 4) & 0x0F;
        timerMode_[3] = value & 0x0F;
    }
    if (index == 15) timerReload_[0] = timerCounter_[0] = value ? value : 256;
    if (index == 16) timerReload_[1] = timerCounter_[1] = value ? value : 256;
    if (index == 17) timerReload_[2] = timerCounter_[2] = value ? value : 256;
    if (index == 18) timerReload_[3] = timerCounter_[3] = value ? value : 256;
    if (index == 3) { /* IERA upper 8 */ registers_[3] = value; }
    if (index == 4) { /* IERB lower 8 */ registers_[4] = value; }
    if (index == 9) registers_[9] = value;
    if (index == 10) registers_[10] = value;
}

void AtariMfp::setGPIPLine(unsigned line, bool level) {
    if (line > 7) return;
    const std::uint8_t mask = static_cast<std::uint8_t>(1u << line);
    const bool old = (gpipIn_ & mask) != 0;
    if (old == level) return;
    if (level) gpipIn_ |= mask;
    else gpipIn_ &= static_cast<std::uint8_t>(~mask);

    const bool aerActiveHigh = (registers_[1] & mask) == 0;
    if ((level && aerActiveHigh) || (!level && !aerActiveHigh)) {
        constexpr std::uint8_t channels[8] = {0,1,2,3,6,7,14,15};
        const unsigned channel = channels[line];
        if (channel < 8) registers_[6] |= static_cast<std::uint8_t>(1u << channel);
        else registers_[5] |= static_cast<std::uint8_t>(1u << (channel - 8));
    }
}

bool AtariMfp::interruptPending() const {
    const std::uint16_t enabledA = static_cast<std::uint16_t>(registers_[3]) << 8;
    const std::uint16_t enabledB = registers_[4];
    const std::uint16_t maskedA = enabledA & (static_cast<std::uint16_t>(registers_[9]) << 8);
    const std::uint16_t maskedB = enabledB & registers_[10];
    const std::uint16_t pendingA = static_cast<std::uint16_t>(registers_[5]) << 8;
    const std::uint16_t pendingB = registers_[6];
    if ((pendingA & maskedA) != 0 || (pendingB & maskedB) != 0) return true;
    const std::uint8_t enabled = registers_[3] & registers_[9];
    const std::uint8_t enabledB8 = registers_[4] & registers_[10];
    (void)enabled;
    (void)enabledB8;
    return false;
}

void AtariMfp::acknowledge() {
    registers_[5] = 0;
    registers_[6] = 0;
}

std::uint8_t AtariMfp::acknowledgeVector() {
    const std::uint16_t pendingA = static_cast<std::uint16_t>(registers_[5]) << 8;
    const std::uint16_t pendingB = registers_[6];
    const std::uint16_t pending = pendingA | pendingB;
    int channel = -1;
    for (int candidate = 15; candidate >= 0; --candidate) {
        if (pending & (1u << candidate)) {
            channel = candidate;
            break;
        }
    }
    if (channel < 0) return 24;
    if (channel < 8) registers_[6] &= static_cast<std::uint8_t>(~(1u << channel));
    else registers_[5] &= static_cast<std::uint8_t>(~(1u << (channel - 8)));
    const std::uint8_t vr = registers_[11];
    if (vr & 0x08) {
        if (channel >= 8) registers_[7] |= static_cast<std::uint8_t>(1u << (channel - 8));
        else registers_[8] |= static_cast<std::uint8_t>(1u << channel);
    }
    return static_cast<std::uint8_t>((vr & 0xF0) | (channel & 0x0F));
}

void AtariMfp::timerUnderflow(unsigned timer) {
    timerCounter_[timer] = timerReload_[timer];
    constexpr std::uint8_t channels[4] = {13, 8, 5, 4};
    const unsigned channel = channels[timer];
    if (channel < 8) registers_[6] |= static_cast<std::uint8_t>(1u << channel);
    else registers_[5] |= static_cast<std::uint8_t>(1u << (channel - 8));
}

void AtariMfp::tick(std::uint64_t cpuCycles) {
    const std::uint64_t scaled = mfpClockRemainder_ + cpuCycles * 2457600;
    const std::uint64_t clocks = scaled / 8021247;
    mfpClockRemainder_ = scaled % 8021247;
    constexpr std::uint16_t prescale[8] = {0,4,10,16,50,64,100,200};
    for (unsigned t = 0; t < 4; ++t) {
        if (timerMode_[t] == 0 || timerMode_[t] == 8) continue;
        const unsigned div = prescale[timerMode_[t] & 7];
        if (div == 0) continue;
        timerPrescalerAccumulator_[t] += static_cast<std::uint16_t>(clocks);
        while (timerPrescalerAccumulator_[t] >= div) {
            timerPrescalerAccumulator_[t] -= div;
            if (timerCounter_[t] == 0) timerCounter_[t] = timerReload_[t] ? timerReload_[t] : 256;
            if (--timerCounter_[t] == 0) timerUnderflow(t);
        }
    }
}

} // namespace wst
