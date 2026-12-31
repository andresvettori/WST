#include "atari_acia.h"

#include <cstdio>
#include <cstdlib>

namespace wst {

void AtariAcia::reset() {
    kbd_ = Acia6850{};
    midi_ = Acia6850{};
    midiTdrFull_ = midiShifting_ = false;
    midiTxDelay_ = midiRxDelay_ = 0;
    { std::lock_guard<std::mutex> lk(midiMutex_); midiRx_.clear(); midiRxCount_ = 0; }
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
        if ((v & 3) == 3) { d = Acia6850{}; if (&d == &kbd_) { rxDelay_ = 0; txPending_ = false; } else midiTdrFull_ = midiShifting_ = false; }  // master reset
        else d.control = v;
        return;
    }
    if (&d == &kbd_) { pendingTx_ = v; txPending_ = true; d.txBusy = kByteCycles; return; }
    // MIDI: the byte goes to the shift register at once when it is free, else it waits in TDR (and TDRE stays clear).
    midiTdr_ = v; midiTdrFull_ = true; d.txBusy = 1;
    if (!midiShifting_) { midiShift_ = midiTdr_; midiTdrFull_ = false; midiShifting_ = true; midiTxDelay_ = kMidiByteCycles; d.txBusy = 0; }
}

bool AtariAcia::midiReceive(std::uint8_t byte) {
    std::lock_guard<std::mutex> lk(midiMutex_);
    if (midiRx_.size() >= kMidiQueue) return false;
    midiRx_.push_back(byte);
    midiRxCount_ = midiRx_.size();
    return true;
}

// One byte at a time on the line (Hatari midi.c, esp32ste acia.c): the shifter finishes, the next waiting byte starts; a received byte lands every 10 bit times.
void AtariAcia::midiAdvance(int cycles) {
    if (midiShifting_ && (midiTxDelay_ -= cycles) <= 0) {
        if (midiTx_) midiTx_(midiShift_);
        if (midiTdrFull_) { midiShift_ = midiTdr_; midiTdrFull_ = false; midiTxDelay_ += kMidiByteCycles; midi_.txBusy = 0; }
        else midiShifting_ = false;
    }
    if (midiRxDelay_ > 0) midiRxDelay_ -= cycles;
    if (midiRxDelay_ <= 0 && !midi_.rdrf && midiRxCount_.load() != 0) {   // (a byte waits in the queue until the program has read the previous one: nothing is lost to a late handler)
        std::uint8_t b = 0;
        {
            std::lock_guard<std::mutex> lk(midiMutex_);
            if (midiRx_.empty()) return;
            b = midiRx_.front(); midiRx_.pop_front(); midiRxCount_ = midiRx_.size();
        }
        midi_.rx = b; midi_.rdrf = true;
        midiRxDelay_ = kMidiByteCycles;
    }
}

void AtariAcia::tick(std::uint64_t cycles) {
    auto step = [cycles](unsigned& v) { v = cycles >= v ? 0 : v - static_cast<unsigned>(cycles); };
    const bool kbdBusy = kbd_.txBusy != 0;
    step(kbd_.txBusy);
    midiAdvance(static_cast<int>(cycles > 100000 ? 100000 : cycles));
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
