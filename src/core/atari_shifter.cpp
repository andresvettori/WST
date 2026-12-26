#include "atari_shifter.h"

namespace wst {

void AtariShifter::reset() {
    palette_.fill(0);
    baseHigh_ = baseMid_ = baseLow_ = 0;
    sync_ = 2;
    mode_ = 0;
    lineWidth_ = hscroll_ = 0;
    frameBase_ = lineAddr_ = counter_ = 0;
    back_ = Framebuffer{};
    front_ = Framebuffer{};
    backWidth_ = 320;
    backHeight_ = 200;
}

bool AtariShifter::handlesRead(std::uint32_t a) const {
    return a >= 0xFF8200 && a <= 0xFF8265;
}
bool AtariShifter::handlesWrite(std::uint32_t a) const { return handlesRead(a); }

std::uint32_t AtariShifter::baseAddress() const {
    return (std::uint32_t(baseHigh_) << 16) | (std::uint32_t(baseMid_) << 8) | (ste_ ? baseLow_ & 0xFE : 0);
}

std::uint32_t AtariShifter::videoCounter() const { return counter_; }

void AtariShifter::setScanPosition(unsigned displayLine, unsigned lineCycle, bool deActive) {
    const unsigned bytesPerLine = (mode_ & 3) >= 2 ? 80 : 160;
    const unsigned stride = bytesPerLine + (ste_ ? lineWidth_ * 2u : 0u);
    const unsigned lines = (mode_ & 3) >= 2 ? 2 : 1;  // mono: 2 rows per PAL line
    (void)lines;
    std::uint32_t c = frameBase_ + displayLine * stride;
    if (deActive && lineCycle >= 56) {
        const unsigned done = (lineCycle - 56) / 2 & ~1u;  // bytes fetched so far (2 cycles/byte pair)
        c += done < bytesPerLine ? done : bytesPerLine;
    }
    counter_ = c;
    scanLine_ = displayLine; scanDone_ = c - (frameBase_ + displayLine * stride);
}

std::uint8_t AtariShifter::read(std::uint32_t a) const {
    if (a >= 0xFF8240 && a <= 0xFF825F) {
        const std::uint16_t v = palette_[(a - 0xFF8240) / 2];
        return (a & 1) ? v & 0xFF : v >> 8;
    }
    switch (a) {
    case 0xFF8201: return baseHigh_;
    case 0xFF8203: return baseMid_;
    case 0xFF8205: return (counter_ >> 16) & 0xFF;
    case 0xFF8207: return (counter_ >> 8) & 0xFF;
    case 0xFF8209: return counter_ & 0xFE;
    case 0xFF820A: return sync_;
    case 0xFF820D: return ste_ ? baseLow_ : 0;
    case 0xFF820F: return ste_ ? lineWidth_ : 0;
    case 0xFF8260: return mode_;
    case 0xFF8265: return ste_ ? hscroll_ : 0;
    default: return 0;
    }
}

void AtariShifter::write(std::uint32_t a, std::uint8_t v) {
    if (a >= 0xFF8240 && a <= 0xFF825F) {
        auto& p = palette_[(a - 0xFF8240) / 2];
        const std::uint16_t mask = ste_ ? 0x0FFF : 0x0777;
        const std::uint16_t next = (a & 1) ? (p & 0xFF00) | v : (p & 0x00FF) | (std::uint16_t(v) << 8);
        p = next & mask;
        if (palEvents_.size() < 256) palEvents_.push_back({beamCycle_, static_cast<unsigned>((a - 0xFF8240) / 2), p});
        return;
    }
    switch (a) {
    case 0xFF8201: baseHigh_ = v; break;
    case 0xFF8203: baseMid_ = v; break;
    case 0xFF8205: case 0xFF8207: case 0xFF8209:
        if (ste_) {
            const unsigned sh = a == 0xFF8205 ? 16 : a == 0xFF8207 ? 8 : 0;
            std::uint32_t nc = (counter_ & ~(0xFFu << sh)) | (std::uint32_t(v) << sh);
            if (a == 0xFF8209) nc &= ~1u;
            const unsigned bytesPerLine = (mode_ & 3) >= 2 ? 80 : 160;
            lineAddr_ = nc - scanDone_;
            frameBase_ = lineAddr_ - scanLine_ * (bytesPerLine + lineWidth_ * 2u);
            counter_ = nc;
        }
        break;
    case 0xFF820A: sync_ = v & 3; break;
    case 0xFF820D: if (ste_) baseLow_ = v; break;
    case 0xFF820F: if (ste_) lineWidth_ = v; break;
    case 0xFF8260: mode_ = v & 3; break;
    case 0xFF8265: if (ste_) hscroll_ = v & 0x0F; break;
    default: break;
    }
}

std::uint32_t AtariShifter::paletteToRgba(std::uint16_t v) const {
    auto expand = [this](unsigned n) -> std::uint32_t {
        if (ste_) return (((n & 7) << 1) | ((n >> 3) & 1)) * 17;  // 4 bit, bit3 = LSB
        return (n & 7) * 255 / 7;
    };
    return 0xFF000000u | (expand(v >> 8) << 16) | (expand(v >> 4) << 8) | expand(v);
}

void AtariShifter::beginFrame() {
    linesRendered_ = 0;
    frameBase_ = lineAddr_ = baseAddress();
    if (std::getenv("WST_BLITSEQ")) std::fprintf(stderr, "SF %06X\n", frameBase_);
    counter_ = frameBase_;
}

void AtariShifter::renderLine(const std::uint8_t* ram, std::size_t ramSize, unsigned line) {
    const unsigned res = (mode_ & 3) >= 2 ? 2 : (mode_ & 3);
    const unsigned planes = res == 0 ? 4 : res == 1 ? 2 : 1;
    const unsigned width = res == 0 ? 320 : 640;
    const unsigned rows = res == 2 ? 2 : 1;
    backWidth_ = width;
    if (line + 1 > linesRendered_) linesRendered_ = line + 1;   // overscan: more than 200 lines when the bottom border is open
    backHeight_ = res == 2 ? 400 : (linesRendered_ > 200 ? linesRendered_ : 200);
    std::uint32_t colors[16];
    for (unsigned i = 0; i < 16; ++i) colors[i] = paletteToRgba(lineStartPal_[i]);
    std::size_t evIdx = 0;
    if (std::getenv("WST_PALDBG")) { std::fprintf(stderr, "PE %u n=%zu start0=%03X", line + 63, palEvents_.size(), lineStartPal_[0]); for (auto& e : palEvents_) std::fprintf(stderr, " [%u:%u=%03X]", e.cycle, e.index, e.value); std::fprintf(stderr, "\n"); }
    constexpr unsigned kDeStart = 56, kPaletteWriteLead = 27;   // ASE/Hatari: a write shows 27 pixels later (shifter pipeline)

    const unsigned bytesPerLine = res == 2 ? 80 : 160;
    if (std::getenv("WST_BLITSEQ") && res == 0) { std::uint32_t h = 2166136261u; for (unsigned o = 0; o < 160; ++o) { const std::uint32_t a = (lineAddr_ + o) & 0xFFFFFF; h = (h ^ (a < ramSize ? ram[a] : 0)) * 16777619u; } std::fprintf(stderr, "RL %u %06X %08X\n", line + 63, lineAddr_, h); if (line + 63 >= 150 && line + 63 <= 175) { std::fprintf(stderr, "RX %u ", line + 63); for (unsigned o = 0; o < 160; o += 2) { const std::uint32_t a = (lineAddr_ + o) & 0xFFFFFF; std::fprintf(stderr, "%02X%02X", a < ramSize ? ram[a] : 0, a + 1 < ramSize ? ram[a + 1] : 0); } std::fprintf(stderr, "\n"); } }
    // Mono: each PAL line yields two source scanlines (71 Hz approximated on 50 Hz timing).
    for (unsigned r = 0; r < rows; ++r) {
        const unsigned outRow = line * rows + r;
        if (outRow >= Framebuffer::kMaxHeight) break;
        std::uint32_t* out = &back_.pixels[outRow * Framebuffer::kMaxWidth];
        const std::uint32_t addr = lineAddr_;
        const unsigned skip = ste_ ? hscroll_ : 0;                   // STE pixel scroll
        const unsigned groups = bytesPerLine / (planes * 2) + (skip ? 1 : 0);
        unsigned x = 0;
        for (unsigned g = 0; g < groups; ++g) {
            std::uint16_t w[4] = {0, 0, 0, 0};
            for (unsigned p = 0; p < planes; ++p) {
                const std::uint32_t a = (addr + g * planes * 2 + p * 2) & 0xFFFFFF;
                w[p] = a + 1 < ramSize ? static_cast<std::uint16_t>(ram[a] << 8 | ram[a + 1]) : 0;
            }
            for (int bit = 15; bit >= 0; --bit, ++x) {
                while (evIdx < palEvents_.size() && palEvents_[evIdx].cycle <= kDeStart + (res == 0 ? x : x / 2) + kPaletteWriteLead) { colors[palEvents_[evIdx].index] = paletteToRgba(palEvents_[evIdx].value); ++evIdx; }
                unsigned idx = 0;
                for (unsigned p = 0; p < planes; ++p) idx |= ((w[p] >> bit) & 1u) << p;
                if (x >= skip && x - skip < width) out[x - skip] = colors[idx];
            }
        }
        lineAddr_ += bytesPerLine + (skip ? planes * 2u : 0u) + (ste_ ? lineWidth_ * 2u : 0u);
    }
}

void AtariShifter::endFrame() {
    back_.width = backWidth_;
    back_.height = backHeight_;
    back_.frameNumber = front_.frameNumber + 1;
    front_ = back_;
}

} // namespace wst
