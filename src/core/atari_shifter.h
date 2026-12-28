#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

// Adapted from the MIT-licensed esp32ste Atari ST/STE video implementation.
// Copyright (c) 2026 Robert Lucencic. See THIRD_PARTY_NOTICES.md.

namespace wst {

// Host-neutral frame: RGBA8888 (0xAARRGGBB in a uint32_t), emitted once per frame.
struct Framebuffer {
    static constexpr unsigned kMaxWidth = 832;   // 416 px of colour canvas (cycles 8..424) at 2 px per cycle in medium res
    static constexpr unsigned kMaxHeight = 400;
    unsigned width = 320;
    unsigned height = 200;
    std::uint64_t frameNumber = 0;
    unsigned stride = kMaxWidth;   // pixels per row of `pixels` (TT modes: the picture width)
    std::vector<std::uint32_t> pixels = std::vector<std::uint32_t>(kMaxWidth * kMaxHeight, 0xFF000000u);
};

class AtariShifter {
public:
    enum Resolution : std::uint8_t { Low = 0, Medium = 1, High = 2 };

    void reset();
    void setSte(bool ste) { ste_ = ste; }
    bool handlesRead(std::uint32_t address) const;
    bool handlesWrite(std::uint32_t address) const;
    std::uint8_t read(std::uint32_t address) const;
    void write(std::uint32_t address, std::uint8_t value);

    // Called by GLUE. Frame start latches the base address (vertical retrace).
    void beginFrame();
    // Renders displayed line `line` (0..199) from the palette/mode in force right now,
    // which makes mid-frame palette/resolution (raster) changes visible.
    // deStart/deStop: the GLUE display-enable window of this line in cycles (56..376 normally; 4 / 464 with the left / right border opened).
    void renderLine(const std::uint8_t* ram, std::size_t ramSize, unsigned line, unsigned deStart = 56, unsigned deStop = 376);
    std::uint8_t syncReg() const { return sync_; }
    std::uint8_t modeReg() const { return mode_; }
    // Publishes the finished frame; returns true (a new frame is available).
    void endFrame();
    // Video counter as seen by the CPU (FF8205/07/09) for a given displayed line.
    void setScanPosition(unsigned displayLine, unsigned lineCycle, bool deActive, unsigned deStart = 56);
    // Raster palette: the line's start palette and its register writes, replayed at the pixel where each happened.
    void startLine() { lineStartPal_ = palette_; palEvents_.clear(); }
    // Overscan pixel tricks (Hatari DisplayPixelShift): picture shift in pixels (>0 skips pixels at the left, <0 adds blanks); the frame shift stays until the frame ends, the line shift only for the next rendered line.
    // Hatari/hardware: the video counter reloads from the base registers at line 310 (50 Hz) / 260 (60 Hz), not at the vertical sync.
    void restartCounter() { restartBase_ = baseAddress(); counterRestarted_ = restartLatched_ = true; counter_ = restartBase_; }
    void setFrameShift(int px) { frameShift_ = px; }
    void setLineShift(int px) { lineShift_ = px; }
    void adjustCounter(int bytes) { lineAddr_ = static_cast<std::uint32_t>(static_cast<int>(lineAddr_) + bytes); }
    void setBeamCycle(unsigned cycleInLine) { beamCycle_ = cycleInLine; }

    const Framebuffer& framebuffer() const { return front_; }
    Resolution resolution() const { return static_cast<Resolution>((mode_ & 3) > 2 ? 2 : (mode_ & 3)); }
    std::uint16_t palette(unsigned index) const { return palette_[index & 15]; }
    std::uint32_t baseAddress() const;
    std::uint32_t videoCounter() const;
    std::uint32_t paletteToRgba(std::uint16_t value) const;

private:
    bool ste_ = false;
    std::array<std::uint16_t, 16> palette_{};
    std::uint8_t baseHigh_ = 0, baseMid_ = 0, baseLow_ = 0;
    std::uint8_t sync_ = 2;          // bit1: 50 Hz
    std::uint8_t mode_ = 0;
    std::uint8_t lineWidth_ = 0;     // STE FF820F, extra words per line
    std::uint8_t hscroll_ = 0;       // STE FF8265
    std::uint32_t frameBase_ = 0;
    std::uint32_t lineAddr_ = 0;
    int frameShift_ = 0, lineShift_ = 0;
    bool counterRestarted_ = false, restartLatched_ = false; std::uint32_t restartBase_ = 0;
    std::uint32_t counter_ = 0;
    unsigned scanLine_ = 0, scanDone_ = 0;   // display line and bytes fetched when the counter was last sampled
    struct PalEvent { unsigned cycle; unsigned index; std::uint16_t value; };
    std::array<std::uint16_t, 16> lineStartPal_{};
    std::vector<PalEvent> palEvents_;
    unsigned beamCycle_ = 0;
    Framebuffer back_, front_;
    unsigned backWidth_ = 320, backHeight_ = 200;
    unsigned linesRendered_ = 0;
    bool wide_ = false;                   // a border was opened on some line of this frame
    unsigned frameRes_ = 0;
    std::vector<std::uint32_t> lineStart_;   // video address at the start of each displayed line of this frame
    std::vector<unsigned> lineBytes_;        // bytes fetched on each
    bool scanRendered_ = false;
    bool hscrollPrefetch_ = false;        // $FF8265 (prefetches an extra word per plane) vs $FF8264
};

} // namespace wst
