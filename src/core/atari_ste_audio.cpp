#include "atari_ste_audio.h"

namespace wst {
void AtariSteAudio::reset() { control_ = mode_ = 0; start_ = end_ = 0; }
bool AtariSteAudio::handles(std::uint32_t address) const {
    return address >= 0xFF8900 && address <= 0xFF8943;
}
std::uint8_t AtariSteAudio::read(std::uint32_t address) const {
    if (address == 0xFF8901) return control_;
    if (address == 0xFF8907) return mode_;
    return 0;
}
void AtariSteAudio::write(std::uint32_t address, std::uint8_t value) {
    if (address == 0xFF8901) control_ = value;
    else if (address == 0xFF8907) mode_ = value;
    else if (address >= 0xFF8902 && address <= 0xFF8905) {
        const unsigned shift = (address - 0xFF8902) * 8;
        start_ = (start_ & ~(0xFFu << shift)) | (static_cast<std::uint32_t>(value) << shift);
    } else if (address >= 0xFF8912 && address <= 0xFF8915) {
        const unsigned shift = (address - 0xFF8912) * 8;
        end_ = (end_ & ~(0xFFu << shift)) | (static_cast<std::uint32_t>(value) << shift);
    }
}

void AtariYm2149::reset() { registers_[0] = {}; for (auto& r : registers_) r = 0; selected_ = 0; }
bool AtariYm2149::handles(std::uint32_t address) const { return address >= 0xFF8800 && address <= 0xFF8802; }
std::uint8_t AtariYm2149::read(std::uint32_t address) const { return address == 0xFF8800 ? registers_[selected_] : 0; }
void AtariYm2149::write(std::uint32_t address, std::uint8_t value) {
    if (address == 0xFF8800) selected_ = value & 0x0F;
    else if (address == 0xFF8802 && selected_ < 16) registers_[selected_] = value;
}
}
