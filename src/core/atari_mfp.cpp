#include "atari_mfp.h"

namespace wst {

void AtariMfp::reset() {
    registers_.fill(0);
}

unsigned AtariMfp::registerIndex(std::uint32_t address) const {
    return (address - kBase) / 2;
}

bool AtariMfp::handles(std::uint32_t address) const {
    return address >= kBase && address <= kBase + 2 * 23 && (address & 1) == 1;
}

std::uint8_t AtariMfp::read(std::uint32_t address) const {
    if (!handles(address)) return 0;
    return registers_[registerIndex(address)];
}

void AtariMfp::write(std::uint32_t address, std::uint8_t value) {
    if (!handles(address)) return;
    registers_[registerIndex(address)] = value;
}

bool AtariMfp::interruptPending() const {
    const std::uint8_t enabledA = registers_[3] & registers_[9];
    const std::uint8_t enabledB = registers_[4] & registers_[10];
    return enabledA != 0 || enabledB != 0;
}

} // namespace wst
