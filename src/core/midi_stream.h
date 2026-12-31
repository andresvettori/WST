#pragma once
// Splits a MIDI byte stream (running status, real-time bytes inside messages, SysEx) into messages.
#include <cstdint>
#include <functional>
#include <vector>

namespace wst {

class MidiStreamParser {
public:
    std::function<void(std::uint8_t, std::uint8_t, std::uint8_t)> onShort;   // status, data1, data2 (unused data = 0)
    std::function<void(const std::vector<std::uint8_t>&)> onSysex;           // F0 ... F7

    static int dataLen(std::uint8_t st) {
        if (st >= 0x80 && st < 0xF0) return (st >= 0xC0 && st < 0xE0) ? 1 : 2;
        switch (st) { case 0xF1: case 0xF3: return 1; case 0xF2: return 2; default: return 0; }
    }

    void push(std::uint8_t b) {
        if (b >= 0xF8) { emit(b, 0, 0); return; }                       // real-time bytes can sit inside any other message
        if (inSysex_) {
            if (b < 0x80) { if (sysex_.size() < (1u << 20)) sysex_.push_back(b); return; }
            if (b == 0xF7) { sysex_.push_back(b); inSysex_ = false; if (onSysex) onSysex(sysex_); sysex_.clear(); return; }
            inSysex_ = false; sysex_.clear();                           // any other status ends (and drops) the SysEx
        }
        if (b >= 0x80) {
            if (b == 0xF0) { inSysex_ = true; sysex_.assign(1, b); running_ = 0; have_ = need_ = 0; return; }
            if (b == 0xF7) return;                                      // stray end-of-SysEx
            running_ = b >= 0xF0 ? 0 : b;                               // common messages cancel running status
            const int n = dataLen(b);
            if (n == 0) { emit(b, 0, 0); have_ = need_ = 0; return; }
            msg_[0] = b; have_ = 1; need_ = n + 1;
            return;
        }
        if (!need_) { if (!running_) return; msg_[0] = running_; have_ = 1; need_ = dataLen(running_) + 1; }
        msg_[have_++] = b;
        if (have_ >= need_) { emit(msg_[0], msg_[1], need_ > 2 ? msg_[2] : 0); have_ = 0; need_ = 0; }
    }

private:
    void emit(std::uint8_t a, std::uint8_t b, std::uint8_t c) { if (onShort) onShort(a, b, c); }
    std::uint8_t running_ = 0, msg_[3] = {0, 0, 0};
    int have_ = 0, need_ = 0;
    bool inSysex_ = false;
    std::vector<std::uint8_t> sysex_;
};

}
