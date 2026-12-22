#pragma once
#include <cstdint>

namespace wst {
class AtariSteAudio {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);
private:
    std::uint8_t control_ = 0;
    std::uint8_t mode_ = 0;
    std::uint32_t start_ = 0;
    std::uint32_t end_ = 0;
};

class AtariYm2149 {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);
private:
    std::uint8_t registers_[16]{};
    std::uint8_t selected_ = 0;
};
}
