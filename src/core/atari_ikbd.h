#pragma once

#include <cstdint>
#include <ctime>
#include <deque>
#include <vector>

namespace wst {

// High-level emulation of the HD6301 Intelligent Keyboard (IKBD) command protocol.
// Command set/packet formats follow the Atari IKBD manual; behaviour cross-checked
// against Hatari's HLE (reference only, no code copied).
class AtariIkbd {
public:
    void reset();
    void tickFrame() { ++clockFrames_; }    // the IKBD clock runs on emulated time (50 frames = 1 s), not on the host clock
    void receive(std::uint8_t byte);        // byte written by the ST to the keyboard ACIA
    bool hasOutput() const { return !out_.empty(); }
    std::uint8_t pop();

    // Host input.
    void keyEvent(std::uint8_t scancode, bool down);
    void mouseMove(int dx, int dy);
    void mouseAbsolute(int x, int y);       // host pointer in ST coordinates (only meaningful in absolute mode)
    void mouseAbsoluteNormalized(double nx, double ny) { mouseAbsolute(int(nx * absMaxX_), int(ny * absMaxY_)); }
    void mouseButtons(bool left, bool right);
    void joystick(unsigned port, std::uint8_t state);   // bit0 up,1 down,2 left,3 right,7 fire

    enum class MouseMode { Relative, Absolute, Keycode, Off };
    MouseMode mouseMode() const { return mouseMode_; }
    bool mouseEnabled() const { return mouseMode_ != MouseMode::Off; }
    int absX() const { return absX_; }
    int absY() const { return absY_; }
    bool joystickEvents() const { return joyMode_ == 0x14; }

private:
    std::time_t clockBase_ = 0; bool clockSet_ = false; std::uint64_t clockFrames_ = 0;
    std::deque<std::uint8_t> out_;
    std::vector<std::uint8_t> cmd_;
    unsigned need_ = 0;
    MouseMode mouseMode_ = MouseMode::Relative;
    bool joyEnabled_ = true, paused_ = false;
    int absX_ = 0, absY_ = 0, absMaxX_ = 320, absMaxY_ = 200;
    std::uint8_t buttonAction_ = 0;        // 0x07: bit0 report on press, bit1 on release (absolute mode)
    std::uint8_t absButtons_ = 0;          // transitions since the last report: 1 R press, 2 R release, 4 L press, 8 L release
    void sendAbsolute();
    std::uint8_t joyMode_ = 0x14;           // 0x14 events, 0x15 interrogation, 0x17 monitoring
    std::uint8_t buttons_ = 0;
    std::uint8_t joy_[2] = {0, 0};        // as the IKBD reports them
    std::uint8_t joyRaw_[2] = {0, 0};     // as the host sets them
    bool hostL_ = false, hostR_ = false;
    void applyButtons();
    bool yInverted_ = false;
    int pendDx_ = 0, pendDy_ = 0;          // relative motion accumulated while the serial queue is busy (sent as one packet when it drains)
    void flushMotion();

    void dispatch();
    void push(std::uint8_t b) { out_.push_back(b); }
    void sendMouse(int dx, int dy);
    static unsigned paramCount(std::uint8_t cmd);
};

} // namespace wst
