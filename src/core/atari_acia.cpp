#include "atari_acia.h"

#include <cstdio>
#include <cstdlib>

namespace wst {

void AtariAcia::reset() {
    kbd_ = Acia6850{};
    midi_ = Acia6850{};
    ikbd_.reset();
    rxDelay_ = 0;
    txPending_ = false;
    // The IKBD announces itself after power-on reset.
    ikbd_.receive(0x80); ikbd_.receive(0x01);
}

bool AtariAcia::handles(std::uint32_t a) const { return a >= 0xFFFC00 && a <= 0xFFFC07; }

std::uint8_t AtariAcia::read(std::uint32_t a) {
    if (a & 1) return 0xFF;                       // data bus on even byte only
    Acia6850& d = (a & 4) ? midi_ : kbd_;
    if ((a & 2) == 0) return d.status();
    const std::uint8_t v = d.rx;
    { static const bool tr = std::getenv("WST_ACIA_TRACE") != nullptr; if (tr && &d == &kbd_) std::fprintf(stderr, "ACIA kbd rx %02X\n", v); }
    d.rdrf = false;
    d.overrun = false;
    return v;
}

void AtariAcia::write(std::uint32_t a, std::uint8_t v) {
    if (a & 1) return;
    Acia6850& d = (a & 4) ? midi_ : kbd_;
    if ((a & 2) == 0) {
        if ((v & 3) == 3) { d = Acia6850{}; if (&d == &kbd_) { rxDelay_ = 0; txPending_ = false; } }  // master reset
        else d.control = v;
        return;
    }
    if (&d == &kbd_) { pendingTx_ = v; txPending_ = true; }
    d.txBusy = kByteCycles;
}

void AtariAcia::tick(std::uint64_t cycles) {
    auto step = [cycles](unsigned& v) { v = cycles >= v ? 0 : v - static_cast<unsigned>(cycles); };
    const bool kbdBusy = kbd_.txBusy != 0;
    step(kbd_.txBusy);
    step(midi_.txBusy);
    if (kbdBusy && kbd_.txBusy == 0 && txPending_) {   // byte reached the IKBD
        txPending_ = false;
        ikbd_.receive(pendingTx_);
    }
    if (ikbd_.hasOutput() && !kbd_.rdrf) {
        if (rxDelay_ == 0) rxDelay_ = kByteCycles;
        if (cycles >= rxDelay_) {
            rxDelay_ = 0;
            kbd_.rx = ikbd_.pop();
            kbd_.rdrf = true;
        } else rxDelay_ -= static_cast<unsigned>(cycles);
    }
}

}
