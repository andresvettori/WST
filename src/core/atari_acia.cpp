#include "atari_acia.h"

namespace wst {
void AtariAcia::reset() {
    keyboardStatus_ = midiStatus_ = 0x02;
    keyboardControl_ = keyboardRx_ = 0;
}

bool AtariAcia::handles(std::uint32_t address) const {
    return address >= 0xFFFC00 && address <= 0xFFFC3F;
}

std::uint8_t AtariAcia::read(std::uint32_t address) {
    const bool midi = (address & 4) != 0 && address < 0xFFFC10;
    if ((address & 1) != 0) return 0xFF;
    auto& status = midi ? midiStatus_ : keyboardStatus_;
    if ((address & 2) == 0) return status;
    status &= ~0x01;
    return midi ? 0 : keyboardRx_;
}

void AtariAcia::write(std::uint32_t address, std::uint8_t value) {
    const bool midi = (address & 4) != 0 && address < 0xFFFC10;
    if ((address & 1) != 0) return;
    if ((address & 2) == 0) {
        if ((value & 3) == 3) {
            if (midi) midiStatus_ = 0x02;
            else keyboardStatus_ = 0x02;
        } else if (!midi) {
            keyboardControl_ = value;
        }
    } else if (!midi) {
        keyboardStatus_ |= 0x02;
    }
}
}
