#include "atari_ikbd.h"

#include <algorithm>
#include <ctime>
#include <cstdio>
#include <cstdlib>

namespace wst {

void AtariIkbd::reset() {
    out_.clear();
    cmd_.clear();
    need_ = 0;
    mouseMode_ = MouseMode::Relative;
    joyEnabled_ = true;
    absX_ = absY_ = 0; absMaxX_ = 320; absMaxY_ = 200; buttonAction_ = 0; absButtons_ = 0;
    paused_ = false;
    joyMode_ = 0x14;
    buttons_ = 0;
    joy_[0] = joy_[1] = 0; joyRaw_[0] = joyRaw_[1] = 0; hostL_ = hostR_ = false;
    yInverted_ = false;
    pendDx_ = pendDy_ = 0;
}

std::uint8_t AtariIkbd::pop() {
    const std::uint8_t b = out_.front();
    out_.pop_front();
    if (out_.empty()) flushMotion();
    return b;
}

void AtariIkbd::flushMotion() {
    if (!pendDx_ && !pendDy_) return;
    const int dx = pendDx_, dy = pendDy_;
    pendDx_ = pendDy_ = 0;
    sendMouse(dx, dy);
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
        { static const bool tr = std::getenv("WST_IKBD_TRACE") != nullptr; if (tr) std::fprintf(stderr, "  -> mouseMode=%d paused=%d joyEnabled=%d yInv=%d outQ=%zu\n", int(mouseMode_), int(paused_), int(joyEnabled_), int(yInverted_), out_.size()); }
        cmd_.clear();
    }
}

void AtariIkbd::dispatch() {
    static const bool trace = std::getenv("WST_IKBD_TRACE") != nullptr;
    if (trace) { std::fprintf(stderr, "IKBD cmd %02X", cmd_[0]); for (std::size_t i = 1; i < cmd_.size(); ++i) std::fprintf(stderr, " %02X", cmd_[i]); std::fputc(10, stderr); }
    switch (cmd_[0]) {
    case 0x80:                       // RESET (0x80 0x01)
        if (cmd_[1] == 0x01) { reset(); push(0xF1); }
        break;
    case 0x08: mouseMode_ = MouseMode::Relative; break;
    case 0x09:                       // absolute mode, max X/Y
        mouseMode_ = MouseMode::Absolute;
        absMaxX_ = cmd_[1] << 8 | cmd_[2];
        absMaxY_ = cmd_[3] << 8 | cmd_[4];
        absX_ = std::min(absX_, absMaxX_); absY_ = std::min(absY_, absMaxY_);
        break;
    case 0x0A: mouseMode_ = MouseMode::Keycode; break;   // mouse as cursor keys: not generated
    case 0x07: buttonAction_ = cmd_[1]; break;
    case 0x0D: sendAbsolute(); break;
    case 0x0E:                       // load absolute position
        absX_ = std::min<int>(cmd_[2] << 8 | cmd_[3], absMaxX_);
        absY_ = std::min<int>(cmd_[4] << 8 | cmd_[5], absMaxY_);
        break;
    case 0x12: mouseMode_ = MouseMode::Off; break;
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
    case 0x1B: {                     // set clock: YY MM DD hh mm ss (BCD)
        auto d = [&](std::size_t i) { return (cmd_[i] >> 4) * 10 + (cmd_[i] & 15); };
        std::tm f{}; f.tm_year = 100 + d(1); f.tm_mon = d(2) - 1; f.tm_mday = d(3); f.tm_hour = d(4); f.tm_min = d(5); f.tm_sec = d(6); f.tm_isdst = -1;
        const std::time_t t = std::mktime(&f);
        if (t != std::time_t(-1)) { clockBase_ = t - static_cast<std::time_t>(clockFrames_ / 50); clockSet_ = true; }
        break;
    }
    case 0x1C: {                     // read clock: 0xFC + YY MM DD hh mm ss (BCD, host time)
        if (!clockSet_) { clockBase_ = std::time(nullptr); clockSet_ = true; if (const char* fc = std::getenv("WST_CLOCK")) { std::tm f{}; int Y, Mo, D, h, mi, s; if (std::sscanf(fc, "%d-%d-%d %d:%d:%d", &Y, &Mo, &D, &h, &mi, &s) == 6) { f.tm_year = Y - 1900; f.tm_mon = Mo - 1; f.tm_mday = D; f.tm_hour = h; f.tm_min = mi; f.tm_sec = s; f.tm_isdst = -1; clockBase_ = std::mktime(&f); } } }
        std::time_t t = clockBase_ + static_cast<std::time_t>(clockFrames_ / 50);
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

void AtariIkbd::sendAbsolute() {
    // 0xF7, button transitions since the last report, X.w, Y.w (Y from the bottom when so set).
    const int y = yInverted_ ? absMaxY_ - absY_ : absY_;
    push(0xF7);
    push(absButtons_);
    absButtons_ = 0;
    push(static_cast<std::uint8_t>(absX_ >> 8)); push(static_cast<std::uint8_t>(absX_));
    push(static_cast<std::uint8_t>(y >> 8)); push(static_cast<std::uint8_t>(y));
}

void AtariIkbd::mouseMove(int dx, int dy) {
    if (paused_ || (!dx && !dy)) return;
    if (mouseMode_ == MouseMode::Relative) {
        // The real IKBD sums motion between serial packets: while bytes are still queued, accumulate instead of piling up packets (a deep backlog delays button events).
        if (!out_.empty()) { pendDx_ += dx; pendDy_ += dy; } else sendMouse(dx, dy);
        return;
    }
    if (mouseMode_ == MouseMode::Absolute) {
        absX_ = std::clamp(absX_ + dx, 0, absMaxX_);
        absY_ = std::clamp(absY_ + dy, 0, absMaxY_);
    }
}

void AtariIkbd::mouseAbsolute(int x, int y) {
    if (mouseMode_ == MouseMode::Absolute) { absX_ = std::clamp(x, 0, absMaxX_); absY_ = std::clamp(y, 0, absMaxY_); }
}

void AtariIkbd::mouseButtons(bool left, bool right) {
    hostL_ = left; hostR_ = right;
    applyButtons();
}

// Mouse buttons seen by the mouse logic: the host's, with joystick 1's fire as the right button while the
// mouse is on (the IKBD wires them together; Hatari's IKBD_DuplicateMouseFireButtons).
void AtariIkbd::applyButtons() {
    const bool mouseOn = mouseMode_ != MouseMode::Off;
    const std::uint8_t b = (hostL_ ? 2 : 0) | ((hostR_ || (mouseOn && (joyRaw_[1] & 0x80))) ? 1 : 0);
    if (b == buttons_) return;
    const std::uint8_t changed = b ^ buttons_;
    buttons_ = b;
    if (paused_) return;
    if (mouseMode_ == MouseMode::Relative) { flushMotion(); push(0xF8 | buttons_); push(0); push(0); return; }
    if (mouseMode_ != MouseMode::Absolute) return;
    bool report = false;
    if (changed & 1) { const bool down = b & 1; absButtons_ |= down ? 1 : 2; report |= down ? (buttonAction_ & 1) : (buttonAction_ & 2); }
    if (changed & 2) { const bool down = b & 2; absButtons_ |= down ? 4 : 8; report |= down ? (buttonAction_ & 1) : (buttonAction_ & 2); }
    if (report) sendAbsolute();
}

// Joystick 0 is not connected while the mouse is on; joystick 1's fire goes to the mouse's right button then.
void AtariIkbd::joystick(unsigned port, std::uint8_t state) {
    if (port > 1) return;
    joyRaw_[port] = state;
    const bool mouseOn = mouseMode_ != MouseMode::Off;
    for (unsigned p = 0; p < 2; ++p) {
        std::uint8_t s = joyRaw_[p];
        if (mouseOn && p == 0) s = 0;
        if (mouseOn && p == 1) s &= ~0x80;
        if (s == joy_[p]) continue;
        joy_[p] = s;
        if (joyEnabled_ && joyMode_ == 0x14) { push(0xFE + p); push(s); }
    }
    applyButtons();
}

} // namespace wst
