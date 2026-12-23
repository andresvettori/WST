#pragma once
#include <cstdint>
#include "atari_ikbd.h"

namespace wst {

// MC6850 ACIA. Status: b0 RDRF, b1 TDRE, b2 /DCD, b3 /CTS, b4 FE, b5 OVRN, b6 PE, b7 IRQ.
struct Acia6850 {
    std::uint8_t control = 0x03;
    std::uint8_t rx = 0;
    bool rdrf = false, overrun = false;
    unsigned txBusy = 0;                 // CPU cycles until TDRE
    bool tdre() const { return txBusy == 0; }
    bool irq() const {
        const bool rxIrq = (control & 0x80) && (rdrf || overrun);
        const bool txIrq = ((control >> 5) & 3) == 1 && tdre();
        return rxIrq || txIrq;
    }
    std::uint8_t status() const {
        return (rdrf ? 1 : 0) | (tdre() ? 2 : 0) | (overrun ? 0x20 : 0) | (irq() ? 0x80 : 0);
    }
};

// Keyboard ACIA at $FFFC00/02 (connected to the IKBD), MIDI ACIA at $FFFC04/06.
class AtariAcia {
public:
    void reset();
    bool handles(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address);
    void write(std::uint32_t address, std::uint8_t value);
    void tick(std::uint64_t cpuCycles);
    // Shared open-collector IRQ line to MFP GPIP4 (true = asserted).
    bool irq() const { return kbd_.irq() || midi_.irq(); }

    AtariIkbd& ikbd() { return ikbd_; }
    const Acia6850& keyboard() const { return kbd_; }

private:
    Acia6850 kbd_, midi_;
    AtariIkbd ikbd_;
    unsigned rxDelay_ = 0;               // cycles until next IKBD byte lands in RDR
    std::uint8_t pendingTx_ = 0;
    bool txPending_ = false;
    static constexpr unsigned kByteCycles = 10260;   // 7812.5 baud, 10 bits @ 8.021 MHz
};

}
