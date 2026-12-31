// wst_midi_probe: lists the Windows MIDI devices (the names go into the profile's midi.out / midi.in) and can play a test chord.
//   wst_midi_probe            list        wst_midi_probe play [device]       wst_midi_probe listen [device] [seconds]
#include "win_midi.h"

#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <thread>

int main(int argc, char** argv) {
    using namespace wst;
    if (argc < 2 || !std::strcmp(argv[1], "list")) {
        std::printf("MIDI out:\n"); int i = 0; for (const auto& n : midiDevices(false)) std::printf("  %d  %s\n", i++, n.c_str());
        std::printf("MIDI in:\n"); i = 0; for (const auto& n : midiDevices(true)) std::printf("  %d  %s\n", i++, n.c_str());
        return 0;
    }
    WinMidi m;
    if (!std::strcmp(argv[1], "play")) {
        std::printf("%s\n", m.configureOut(argc > 2 ? argv[2] : "default").c_str());
        for (unsigned char b : {0xC0, 0x00, 0x90, 60, 100, 64, 100, 67, 100}) m.sendByte(b);   // piano chord, second and third notes through running status
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        for (unsigned char b : {0x80, 60, 0, 64, 0, 67, 0}) m.sendByte(b);
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        return 0;
    }
    if (!std::strcmp(argv[1], "listen")) {
        std::printf("%s\n", m.configureIn(argc > 2 ? argv[2] : "default", [](std::uint8_t b) { std::printf("%02X ", b); std::fflush(stdout); }).c_str());
        std::this_thread::sleep_for(std::chrono::seconds(argc > 3 ? std::atoi(argv[3]) : 10));
        std::printf("\n");
        return 0;
    }
    return 2;
}
