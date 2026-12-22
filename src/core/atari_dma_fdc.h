#pragma once
#include <cstdint>

namespace wst {
class AtariDmaFdc {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);
private:
    std::uint32_t dmaAddress_ = 0;
    std::uint8_t sectorCount_ = 0;
    std::uint16_t mode_ = 0;
};
}
