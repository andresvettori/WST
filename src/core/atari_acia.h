#pragma once
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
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

    // MIDI line (31250 baud, 10 bits per byte). Bytes the program transmits go to `tx` (called from the emulation thread);
    // midiReceive may be called from any thread and queues a byte for the receiver (false when the queue is full).
    void setMidiTx(std::function<void(std::uint8_t)> tx) { midiTx_ = std::move(tx); }
    bool midiReceive(std::uint8_t byte);

    AtariIkbd& ikbd() { return ikbd_; }
    const Acia6850& keyboard() const { return kbd_; }

private:
    Acia6850 kbd_, midi_;
    AtariIkbd ikbd_;
    unsigned rxDelay_ = 0;               // cycles until next IKBD byte lands in RDR
    std::uint8_t pendingTx_ = 0;
    bool txPending_ = false;
    static constexpr unsigned kByteCycles = 10260;   // 7812.5 baud, 10 bits @ 8.021 MHz
    static constexpr int kMidiByteCycles = 2567;      // 10 bits @ 31250 baud, 8.021 MHz
    static constexpr std::size_t kMidiQueue = 65536;
    std::function<void(std::uint8_t)> midiTx_;
    std::uint8_t midiTdr_ = 0, midiShift_ = 0;
    bool midiTdrFull_ = false, midiShifting_ = false;
    int midiTxDelay_ = 0, midiRxDelay_ = 0;
    std::mutex midiMutex_;
    std::deque<std::uint8_t> midiRx_;
    std::atomic<std::size_t> midiRxCount_{0};
    void midiAdvance(int cycles);
};

}
