#include "atari_ikbd.h"

#include <ctime>

namespace wst {

void AtariIkbd::reset() {
    out_.clear();
    cmd_.clear();
    need_ = 0;
    mouseEnabled_ = joyEnabled_ = true;
    paused_ = false;
    joyMode_ = 0x14;
    buttons_ = 0;
    joy_[0] = joy_[1] = 0;
    yInverted_ = false;
}

std::uint8_t AtariIkbd::pop() {
    const std::uint8_t b = out_.front();
    out_.pop_front();
    return b;
}

unsigned AtariIkbd::paramCount(std::uint8_t c) {
    switch (c) {
    case 0x80: return 1;
    case 0x07: return 1;
    case 0x09: return 4;
    case 0x0A: return 2;
    case 0x0B: return 2;
    case 0x0C: return 2;
    case 0x0E: return 5;
    case 0x17: return 1;
    case 0x19: return 6;
    case 0x1B: return 6;
    case 0x20: return 3;
    case 0x21: return 2;
    case 0x22: return 2;
    default: return 0;
    }
}

void AtariIkbd::receive(std::uint8_t b) {
    if (cmd_.empty()) {
        cmd_.push_back(b);
        need_ = paramCount(b);
    } else {
        cmd_.push_back(b);
    }
    if (cmd_.size() > need_) {
        dispatch();
        cmd_.clear();
    }
}

void AtariIkbd::dispatch() {
    switch (cmd_[0]) {
    case 0x80:                       // RESET (0x80 0x01)
        if (cmd_[1] == 0x01) { reset(); push(0xF1); }
        break;
    case 0x08: case 0x09: case 0x0A: mouseEnabled_ = true; break;   // relative/abs/keycode (relative HLE)
    case 0x12: mouseEnabled_ = false; break;
    case 0x0F: yInverted_ = true; break;
    case 0x10: yInverted_ = false; break;
    case 0x11: paused_ = false; break;
    case 0x13: paused_ = true; break;
    case 0x14: joyMode_ = 0x14; joyEnabled_ = true; break;
    case 0x15: joyMode_ = 0x15; joyEnabled_ = true; break;
    case 0x16:                       // joystick interrogation
        push(0xFD); push(joy_[0]); push(joy_[1]);
        break;
    case 0x17: joyMode_ = 0x17; break;
    case 0x1A: joyEnabled_ = false; break;
    case 0x1C: {                     // read clock: 0xFC + YY MM DD hh mm ss (BCD, host time)
        std::time_t t = std::time(nullptr);
        std::tm* tm = std::localtime(&t);
        auto bcd = [](int v) { return static_cast<std::uint8_t>(((v / 10) << 4) | (v % 10)); };
        push(0xFC);
        push(bcd(tm->tm_year % 100)); push(bcd(tm->tm_mon + 1)); push(bcd(tm->tm_mday));
        push(bcd(tm->tm_hour)); push(bcd(tm->tm_min)); push(bcd(tm->tm_sec));
        break;
    }
    case 0x87: case 0x88: case 0x89: case 0x8A: case 0x8B: case 0x8C: case 0x8F: case 0x90: case 0x92:
    case 0x94: case 0x99: case 0x9A:
        break;                       // status inquiries: not answered in this HLE
    default: break;                  // 0x07/0x0B/0x0C/0x0D/0x0E/0x18/0x19/0x1B/0x20-0x22: accepted, no effect
    }
}

void AtariIkbd::keyEvent(std::uint8_t scancode, bool down) {
    push(down ? (scancode & 0x7F) : (scancode | 0x80));
}

void AtariIkbd::sendMouse(int dx, int dy) {
    // Relative packet: 0xF8 | left<<1 | right, dx, dy (signed 8-bit). Split large moves.
    do {
        const int sx = dx > 127 ? 127 : dx < -128 ? -128 : dx;
        const int sy = dy > 127 ? 127 : dy < -128 ? -128 : dy;
        push(0xF8 | buttons_);
        push(static_cast<std::uint8_t>(sx));
        push(static_cast<std::uint8_t>(yInverted_ ? -sy : sy));
        dx -= sx; dy -= sy;
    } while (dx || dy);
}

void AtariIkbd::mouseMove(int dx, int dy) {
    if (!mouseEnabled_ || paused_ || (!dx && !dy)) return;
    sendMouse(dx, dy);
}

void AtariIkbd::mouseButtons(bool left, bool right) {
    const std::uint8_t b = (left ? 2 : 0) | (right ? 1 : 0);
    if (b == buttons_) return;
    buttons_ = b;
    if (mouseEnabled_ && !paused_) { push(0xF8 | buttons_); push(0); push(0); }
}

void AtariIkbd::joystick(unsigned port, std::uint8_t state) {
    if (port > 1 || joy_[port] == state) return;
    joy_[port] = state;
    if (joyEnabled_ && joyMode_ == 0x14) { push(0xFE + port); push(state); }
}

} // namespace wst
