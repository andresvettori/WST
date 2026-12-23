#pragma once

#include <array>
#include <cstdint>

// STE blitter ($FF8A00-$FF8A3D). Algorithm and register semantics adapted from the MIT-licensed
// esp32ste blitter.c (Copyright (c) 2026 Robert Lucencic; see THIRD_PARTY_NOTICES.md), which
// follows Hatari's measured behaviour. The blit's data is done as soon as BUSY is set; its bus
// time (4 cycles per access) is returned to the caller to charge to the 68000.
namespace wst {

struct BlitterBus {
    virtual std::uint16_t read16(std::uint32_t address) = 0;
    virtual void write16(std::uint32_t address, std::uint16_t value) = 0;
    virtual ~BlitterBus() = default;
};

class AtariBlitter {
public:
    void reset();
    bool handles(std::uint32_t a) const { return a >= 0xFF8A00 && a <= 0xFF8A3F; }
    std::uint8_t read(std::uint32_t a) const;
    // Returns the CPU cycles to charge (0 unless a blit ran).
    unsigned write(std::uint32_t a, std::uint8_t v, BlitterBus& bus);
    unsigned write16(std::uint32_t a, std::uint16_t v, BlitterBus& bus);

private:
    std::array<std::uint8_t, 0x40> regs_{};
    std::uint16_t reg16(int off) const { return static_cast<std::uint16_t>(regs_[off] << 8 | regs_[off + 1]); }
    void setReg16(int off, std::uint16_t v) { regs_[off] = v >> 8; regs_[off + 1] = static_cast<std::uint8_t>(v); }
    std::uint32_t regAddr(int off) const {
        return ((std::uint32_t(regs_[off + 1]) << 16) | (regs_[off + 2] << 8) | regs_[off + 3]) & 0xFFFFFE;
    }
    void setRegAddr(int off, std::uint32_t a) {
        regs_[off] = 0; regs_[off + 1] = a >> 16; regs_[off + 2] = a >> 8; regs_[off + 3] = static_cast<std::uint8_t>(a);
    }
    unsigned checkStart(int off, BlitterBus& bus);
    unsigned blit(BlitterBus& bus);
};

} // namespace wst
