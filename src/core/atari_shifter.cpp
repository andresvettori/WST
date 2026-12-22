#include "atari_shifter.h"

namespace wst {

void AtariShifter::reset() {
    palette_.fill(0);
    baseHigh_ = baseMid_ = baseLow_ = 0;
    lineOffset_ = 0;
    sync_ = 0;
    mode_ = 0;
    lineOffsetSte_ = hscroll_ = vscroll_ = 0;
}

bool AtariShifter::handlesRead(std::uint32_t address) const {
    return (address >= 0xFF8200 && address <= 0xFF8265) ||
           (address >= 0xFF8240 && address <= 0xFF825F);
}

bool AtariShifter::handlesWrite(std::uint32_t address) const {
    return handlesRead(address);
}

std::uint8_t AtariShifter::read(std::uint32_t address) const {
    if (address >= 0xFF8240 && address <= 0xFF825F) {
        const unsigned index = (address - 0xFF8240) / 2;
        const bool low = (address & 1) != 0;
        const std::uint8_t byte = palette_[index];
        return low ? byte : byte;
    }
    switch (address) {
    case 0xFF8201: return baseHigh_;
    case 0xFF8203: return baseMid_;
    case 0xFF820D: return baseLow_;
    case 0xFF820A: return sync_;
    case 0xFF820F: return lineOffset_;
    case 0xFF820E: return lineOffsetSte_;
    case 0xFF8260: return mode_;
    case 0xFF8264: return hscroll_;
    case 0xFF8265: return hscroll_;
    default: return 0;
    }
}

void AtariShifter::write(std::uint32_t address, std::uint8_t value) {
    if (address >= 0xFF8240 && address <= 0xFF825F) {
        const unsigned index = (address - 0xFF8240) / 2;
        const bool low = (address & 1) != 0;
        palette_[index] = low ? (palette_[index] & 0xF0u) | (value & 0x0Fu)
                              : (palette_[index] & 0x0Fu) | (value & 0xF0u);
        return;
    }
    switch (address) {
    case 0xFF8201: baseHigh_ = value; break;
    case 0xFF8203: baseMid_ = value; break;
    case 0xFF820D: baseLow_ = value; break;
    case 0xFF820A: sync_ = value; break;
    case 0xFF820F: lineOffset_ = value; break;
    case 0xFF820E: lineOffsetSte_ = value; break;
    case 0xFF8260: mode_ = value & 3; break;
    case 0xFF8264: hscroll_ = value & 0x0F; break;
    case 0xFF8265: hscroll_ = value & 0x0F; break;
    default: break;
    }
}

} // namespace wst
