#pragma once

#include <cstdint>

// TT030 SCSI initiator: an NCR 5380 at $FF8781-$FF878F (odd bytes; register = address >> 1 & 7) with no target on the bus.
// Enough for TOS 3 and HDDRIVER to scan the bus: a selection gets no BSY answer, so every ID reports "no device" at once.
// Register behaviour follows esp32ste tt_scsi.c (reimplemented): bus status shows RST/BSY/SEL as the initiator drives them,
// bus-and-status has phase match set (no target), the reset-parity-interrupt register clears the interrupt.
namespace wst {

class AtariNcr5380 {
public:
    void reset() { odr_ = icr_ = mode_ = tcr_ = 0; irq_ = false; }
    bool handles(std::uint32_t a) const { return a >= 0xFF8780 && a <= 0xFF878F; }
    std::uint8_t read(std::uint32_t a) {
        if (!(a & 1)) return 0xFF;
        switch ((a >> 1) & 7) {
        case 0: return (icr_ & 0x01) ? odr_ : 0;                   // current data (own data driven on the bus)
        case 1: return static_cast<std::uint8_t>(icr_ | ((mode_ & 0x01) ? 0x40 : 0));   // arbitration in progress once the mode arbitrate bit is set (bus free, nobody to contest)
        case 2: return mode_;
        case 3: return tcr_;
        case 4: return static_cast<std::uint8_t>(((icr_ & 0x80) ? 0x80 : 0) | ((icr_ & 0x08) ? 0x40 : 0) | ((icr_ & 0x04) ? 0x02 : 0));
        case 5: return static_cast<std::uint8_t>(0x08 | (irq_ ? 0x10 : 0) | ((icr_ & 0x02) ? 0x02 : 0) | ((icr_ & 0x10) ? 0x01 : 0));
        case 6: return 0;                                          // input data
        default: irq_ = false; return 0;                           // reset parity/interrupt
        }
    }
    void write(std::uint32_t a, std::uint8_t v) {
        if (!(a & 1)) return;
        switch ((a >> 1) & 7) {
        case 0: odr_ = v; break;
        case 1: icr_ = static_cast<std::uint8_t>(v & ~0x40); if (v & 0x80) { mode_ = 0; tcr_ = 0; } break;   // RST resets the chip's mode/target registers
        case 2: mode_ = v; break;
        case 3: tcr_ = v & 0x0F; break;
        default: break;                                            // select enable, DMA starts: nothing to start
        }
    }

private:
    std::uint8_t odr_ = 0, icr_ = 0, mode_ = 0, tcr_ = 0;
    bool irq_ = false;
};

} // namespace wst
