#pragma once

#include <cstdint>
#include <deque>
#include <vector>

namespace wst {

// High-level emulation of the HD6301 Intelligent Keyboard (IKBD) command protocol.
// Command set/packet formats follow the Atari IKBD manual; behaviour cross-checked
// against Hatari's HLE (reference only, no code copied).
class AtariIkbd {
public:
    void reset();
    void receive(std::uint8_t byte);        // byte written by the ST to the keyboard ACIA
    bool hasOutput() const { return !out_.empty(); }
    std::uint8_t pop();

    // Host input.
    void keyEvent(std::uint8_t scancode, bool down);
    void mouseMove(int dx, int dy);
    void mouseButtons(bool left, bool right);
    void joystick(unsigned port, std::uint8_t state);   // bit0 up,1 down,2 left,3 right,7 fire

    bool mouseEnabled() const { return mouseEnabled_; }
    bool joystickEvents() const { return joyMode_ == 0x14; }

private:
    std::deque<std::uint8_t> out_;
    std::vector<std::uint8_t> cmd_;
    unsigned need_ = 0;
    bool mouseEnabled_ = true, joyEnabled_ = true, paused_ = false;
    std::uint8_t joyMode_ = 0x14;           // 0x14 events, 0x15 interrogation, 0x17 monitoring
    std::uint8_t buttons_ = 0;
    std::uint8_t joy_[2] = {0, 0};
    bool yInverted_ = false;

    void dispatch();
    void push(std::uint8_t b) { out_.push_back(b); }
    void sendMouse(int dx, int dy);
    static unsigned paramCount(std::uint8_t cmd);
};

} // namespace wst
