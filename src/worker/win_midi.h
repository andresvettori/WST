#pragma once
// Windows MIDI (winmm) bridge for the ACIA MIDI port: bytes the guest sends become MIDI messages on a Windows output
// device (the default is the built-in synthesizer), and messages from a Windows input device arrive as bytes at the guest.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wst {

std::vector<std::string> midiDevices(bool input);   // names, index = device id

class WinMidi {
public:
    WinMidi();
    ~WinMidi();
    WinMidi(const WinMidi&) = delete;
    WinMidi& operator=(const WinMidi&) = delete;

    // spec: "none", "default" (output: the Windows mapper) or a part of a device name (case-insensitive). Returns a message.
    // The output opens on the first byte the guest sends, so a program that never uses MIDI costs nothing.
    std::string configureOut(const std::string& spec);
    // `rx` is called from a Windows thread for every byte that arrives.
    std::string configureIn(const std::string& spec, std::function<void(std::uint8_t)> rx);

    void sendByte(std::uint8_t b);                     // one byte of the guest's stream (running status, SysEx, real-time bytes)

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}
