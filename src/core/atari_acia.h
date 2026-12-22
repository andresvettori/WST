#pragma once
#include <cstdint>

namespace wst {
class AtariAcia {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address);
    void write(std::uint32_t address, std::uint8_t value);
private:
    std::uint8_t keyboardStatus_ = 0x02;
    std::uint8_t keyboardControl_ = 0;
    std::uint8_t keyboardRx_ = 0;
    std::uint8_t midiStatus_ = 0x02;
};
}
