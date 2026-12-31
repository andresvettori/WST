#pragma once
// Roland MT-32 / CM-32L emulation (Munt libmt32emu, LGPL 2.1, shipped as mt32emu-2.dll and loaded at run time) for the ACIA MIDI port:
// the guest's MIDI bytes are parsed into messages and rendered into the same 48 kHz stereo stream as the YM2149 and the STE DMA sound.
// The ROM images (control + PCM) are the user's: WST does not ship them.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace wst {

class Mt32Synth {
public:
    Mt32Synth();
    ~Mt32Synth();
    Mt32Synth(const Mt32Synth&) = delete;
    Mt32Synth& operator=(const Mt32Synth&) = delete;

    // romDir: folder holding the control and PCM ROM files (any names: they are identified by content). Returns a message; ok() tells the result.
    std::string open(const std::string& romDir, unsigned sampleRate);
    bool ok() const;
    void sendByte(std::uint8_t b);                                          // one byte of the guest's MIDI stream
    void mixInto(std::int16_t* stereo, std::size_t frames);                 // adds `frames` rendered frames to an interleaved stereo buffer (saturating)

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

}
