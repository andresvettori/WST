#include "atari_dma_fdc.h"

namespace wst {
void AtariDmaFdc::reset() {
    dmaAddress_ = 0;
    sectorCount_ = 0;
    mode_ = 0;
}

bool AtariDmaFdc::handles(std::uint32_t address) const {
    return (address >= 0xFF8604 && address <= 0xFF860D) ||
           address == 0xFF860E || address == 0xFF860F;
}

std::uint8_t AtariDmaFdc::read(std::uint32_t address) const {
    switch (address) {
    case 0xFF8605: return mode_ & 0x100 ? sectorCount_ : 0x04;
    case 0xFF8607: return 0x01 | (sectorCount_ ? 0x02 : 0);
    case 0xFF8609: return static_cast<std::uint8_t>(dmaAddress_ >> 16);
    case 0xFF860B: return static_cast<std::uint8_t>(dmaAddress_ >> 8);
    case 0xFF860D: return static_cast<std::uint8_t>(dmaAddress_ & 0xFE);
    default: return 0;
    }
}

void AtariDmaFdc::write(std::uint32_t address, std::uint8_t value) {
    switch (address) {
    case 0xFF8605:
        if (mode_ & 0x100) sectorCount_ = value;
        break;
    case 0xFF8606: mode_ = (mode_ & 0x00FF) | (static_cast<std::uint16_t>(value) << 8); break;
    case 0xFF8607: mode_ = (mode_ & 0xFF00) | value; break;
    case 0xFF8609: dmaAddress_ = (dmaAddress_ & 0x00FFFF) | ((value & 0x3F) << 16); break;
    case 0xFF860B: dmaAddress_ = (dmaAddress_ & 0xFF00FF) | (static_cast<std::uint32_t>(value) << 8); break;
    case 0xFF860D: dmaAddress_ = (dmaAddress_ & 0xFFFF00) | (value & 0xFE); break;
    }
}
}
