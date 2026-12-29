#include "st_machine.h"
#include "atari_ste_audio.h"
#include "atari_shifter.h"

#include <cstdio>
#include <vector>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static void w24(wst::AtariSteAudio& a, std::uint32_t base, std::uint32_t v) {
    a.write(base, (v >> 16) & 0xFF); a.write(base + 2, (v >> 8) & 0xFF); a.write(base + 4, v & 0xFE);
}

// Frame-end rate of a 1 KB loop in every mode, STE and TT030 clocks: events/s = bytes/s / 1024 (mono: rate, stereo: 2 x rate).
static int testDmaRates() {
    std::vector<std::uint8_t> ram(0x10000, 0x20);
    static const unsigned kSte[4] = {6258, 12517, 25033, 50066}, kTt[4] = {6292, 12584, 25168, 50337};
    for (int tt = 0; tt < 2; ++tt)
        for (unsigned mode = 0; mode < 8; ++mode) {
            wst::AtariSteAudio a; a.reset(); a.setTt(tt != 0);
            w24(a, 0xFF8903, 0x2000); w24(a, 0xFF890F, 0x2400);
            a.write(0xFF8921, std::uint8_t(((mode & 4) ? 0x80 : 0) | (mode & 3)));
            a.write(0xFF8901, 0x03);
            unsigned events = 0;
            for (int i = 0; i < 1000; ++i) events += a.tick(8021247 / 1000, ram.data(), ram.size());
            const unsigned rate = (tt ? kTt : kSte)[mode & 3];
            const double expect = double(rate) * ((mode & 4) ? 1 : 2) / 1024.0;
            REQUIRE(events + 1 >= unsigned(expect) && events <= unsigned(expect) + 1);
        }
    // A frame start above ST-RAM (TT-RAM is not reachable by the 22-bit DMA address) plays silence, never reads outside the buffer.
    wst::AtariSteAudio b; b.reset();
    w24(b, 0xFF8903, 0x3FFC00); w24(b, 0xFF890F, 0x3FFFFE);   // top of the 4 MB address space, RAM only 64 KB here
    b.write(0xFF8921, 0x81); b.write(0xFF8901, 0x01);
    b.tick(200000, ram.data(), ram.size());
    std::vector<std::int16_t> o(2 * 20000); const std::size_t n = b.drain(o.data(), 20000);
    for (std::size_t i = 0; i < 2 * n; ++i) REQUIRE(o[i] == 0);
    return 0;
}

static int testDmaSound() {
    std::vector<std::uint8_t> ram(0x10000, 0);
    for (unsigned i = 0; i < 0x1000; ++i) ram[0x2000 + i] = (i & 1) ? 0x40 : 0xC0;   // +64/-64 square
    wst::AtariSteAudio a; a.reset();
    w24(a, 0xFF8903, 0x2000);
    w24(a, 0xFF890F, 0x2400);                    // 1 KB frame
    a.write(0xFF8921, 0x81);                     // mono, 12.5 kHz
    REQUIRE(a.sampleRate() == 12516);
    a.write(0xFF8901, 0x01);                     // play once
    REQUIRE(a.playing() && a.counter() == 0x2000);
    bool ended = false;
    for (int i = 0; i < 100 && !ended; ++i) ended = a.tick(8021247 / 100, ram.data(), ram.size());
    REQUIRE(ended && !a.playing());              // single-shot stops at frame end
    REQUIRE(a.counter() == 0x2400);

    // Loop mode keeps playing and re-raises the end-of-frame event.
    a.write(0xFF8901, 0x03);
    unsigned events = 0;
    for (int i = 0; i < 100; ++i) events += a.tick(8021247 / 100, ram.data(), ram.size());
    REQUIRE(events >= 10 && a.playing());        // 1 KB @ 12.5 kHz => ~12 frames per second

    // Output is stereo at 48 kHz and carries the signal.
    std::vector<std::int16_t> out(2 * 60000);
    const std::size_t n = a.drain(out.data(), 60000);
    REQUIRE(n >= 47000 && n <= 49500);
    int peak = 0; for (std::size_t i = 0; i < 2 * n; ++i) peak = std::max<int>(peak, std::abs(out[i]));
    REQUIRE(peak > 1000);

    // Stereo data: L from even byte, R from odd byte.
    wst::AtariSteAudio s; s.reset();
    for (unsigned i = 0; i < 64; i += 2) { ram[0x3000 + i] = 0x40; ram[0x3001 + i] = 0x00; }
    w24(s, 0xFF8903, 0x3000); w24(s, 0xFF890F, 0x3040);
    s.write(0xFF8921, 0x03);                     // stereo 50 kHz
    s.write(0xFF8901, 0x03);
    s.tick(100000, ram.data(), ram.size());
    const std::size_t m = s.drain(out.data(), 60000);
    bool lOk = false, rSilent = true;
    for (std::size_t i = 0; i < m; ++i) { lOk |= out[2 * i] > 1000; rSilent &= out[2 * i + 1] == 0; }
    REQUIRE(lOk && rSilent);

    // Microwire master volume: write command (device 10, fn 011, data 0 = -80 dB) => silence.
    const std::uint16_t cmd = (2u << 9) | (3u << 6) | 0u;
    s.write(0xFF8924, 0x07); s.write(0xFF8925, 0xFF);   // mask 0x07FF first: the data write starts the transfer
    s.write(0xFF8922, cmd >> 8); s.write(0xFF8923, cmd & 0xFF);
    s.tick(100000, ram.data(), ram.size());
    REQUIRE(s.volumeMaster() == 0);
    (void)s.drain(out.data(), 60000);
    s.tick(100000, ram.data(), ram.size());
    const std::size_t q = s.drain(out.data(), 60000);
    for (std::size_t i = 0; i < 2 * q; ++i) REQUIRE(out[i] == 0);
    return 0;
}

static int testStePath(const char* rom) {
    // STE machine: Timer A event input fed by DMA frame end.
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    m.write8(0xFF8903, 0x00); m.write8(0xFF8905, 0x20); m.write8(0xFF8907, 0x00);
    m.write8(0xFF890F, 0x00); m.write8(0xFF8911, 0x20); m.write8(0xFF8913, 0x40);
    m.write8(0xFF8921, 0x83);
    m.write8(0xFFFA07, 0x20); m.write8(0xFFFA13, 0x20);   // IERA/IMRA timer A
    m.write8(0xFFFA1F, 1); m.write8(0xFFFA19, 0x08);      // TADR=1, event count mode
    m.write8(0xFF8901, 0x01);
    for (int i = 0; i < 2000 && !m.mfpInterruptPending(); ++i) m.executeInstructions(1);
    REQUIRE(m.mfpInterruptPending());
    return 0;
}

static int testBlitter() {
    wst::StMachine m;                                  // ST: no blitter -> bus error
    bool fault = false;
    try { (void)m.read8(0xFF8A3A); } catch (const moira::BusError&) { fault = true; }
    REQUIRE(fault);
    return 0;
}

static int testBlitterSte(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    for (unsigned i = 0; i < 8; ++i) m.write16(0x10000 + 2 * i, static_cast<std::uint16_t>(0x1100 + i));
    for (unsigned i = 0; i < 8; ++i) m.write16(0x20000 + 2 * i, 0);
    // Copy 4 words x 2 lines: src $10000 -> dst $20000, HOP=2 (source), OP=3 (S).
    m.write16(0xFF8A20, 2);  m.write16(0xFF8A22, 2);   // src x/y inc
    m.write16(0xFF8A28, 0xFFFF); m.write16(0xFF8A2A, 0xFFFF); m.write16(0xFF8A2C, 0xFFFF);
    m.write16(0xFF8A2E, 2);  m.write16(0xFF8A30, 2);
    m.write32(0xFF8A24, 0x10000); m.write32(0xFF8A32, 0x20000);
    m.write16(0xFF8A36, 4);  m.write16(0xFF8A38, 2);
    m.write16(0xFF8A3A, 0x0203);                       // HOP 2, OP 3
    m.write16(0xFF8A3C, 0x8000);                       // BUSY, skew 0
    REQUIRE((m.read8(0xFF8A3C) & 0x80) == 0);          // done
    for (unsigned i = 0; i < 8; ++i) REQUIRE(m.read16(0x20000 + 2 * i) == 0x1100 + i);
    REQUIRE(m.read16(0xFF8A38) == 0);                  // lines done
    return 0;
}

// Bus sharing: a 64-line x 4-word copy (512 accesses). HOG: BUSY clear at once; shared: BUSY
// stays set while its turns run, and clears after the 68000 has made enough instructions.
static void bigBlit(wst::StMachine& m, std::uint16_t ctrl) {
    m.write16(0xFF8A20, 2);  m.write16(0xFF8A22, 2);
    m.write16(0xFF8A28, 0xFFFF); m.write16(0xFF8A2A, 0xFFFF); m.write16(0xFF8A2C, 0xFFFF);
    m.write16(0xFF8A2E, 2);  m.write16(0xFF8A30, 2);
    m.write32(0xFF8A24, 0x10000); m.write32(0xFF8A32, 0x20000);
    m.write16(0xFF8A36, 4);  m.write16(0xFF8A38, 64);
    m.write16(0xFF8A3A, 0x0203);
    m.write16(0xFF8A3C, ctrl);
}

static int testBlitterSharing(const char* rom) {
    {
        wst::StMachine m;
        REQUIRE(m.loadRom(rom)); m.reset();
        bigBlit(m, 0xC000);                                // BUSY + HOG
        REQUIRE((m.read8(0xFF8A3C) & 0x80) == 0);
    }
    {
        wst::StMachine m;
        REQUIRE(m.loadRom(rom)); m.reset();
        bigBlit(m, 0x8000);                                // BUSY, shared
        REQUIRE((m.read8(0xFF8A3C) & 0x80) != 0);          // time still running
        unsigned guard = 0;
        while ((m.read8(0xFF8A3C) & 0x80) && guard++ < 100000) m.executeInstructions(10);
        REQUIRE((m.read8(0xFF8A3C) & 0x80) == 0);
        REQUIRE(guard > 0);
        REQUIRE(m.read16(0xFF8A38) == 0);
    }
    return 0;
}

static int testSteDesktop(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    while (m.vblCount() < 1800) m.executeInstructions(1000);
    const auto& fb = m.framebuffer();
    std::uint32_t first = fb.pixels[0]; unsigned diff = 0;
    for (unsigned i = 0; i < 320 * 200; ++i) diff += fb.pixels[(i / 320) * wst::Framebuffer::kMaxWidth + i % 320] != first;
    REQUIRE(diff > 1000);                                  // desktop drawn, no panic screen
    REQUIRE(m.vectorCount(2) < 40);                        // bus errors only from probing
    return 0;
}

// The STE video counter ($FF8205/07/09) is writable: games flip pages with it after the VBL, before the picture starts.
static int testVideoCounterWrite() {
    wst::AtariShifter s;
    s.setSte(true);
    s.write(0xFF8201, 0x1E); s.write(0xFF8203, 0x80);   // base
    s.beginFrame();
    s.setScanPosition(0, 0, false);
    s.write(0xFF8205, 0x1F); s.write(0xFF8207, 0x80); s.write(0xFF8209, 0x00);
    s.setScanPosition(0, 0, false);
    REQUIRE(s.read(0xFF8205) == 0x1F && s.read(0xFF8207) == 0x80 && s.read(0xFF8209) == 0x00);
    s.setScanPosition(10, 0, false);                      // later lines continue from the new address (10 * 160 = $640)
    REQUIRE(s.read(0xFF8205) == 0x1F && s.read(0xFF8207) == 0x86 && s.read(0xFF8209) == 0x40);
    return 0;
}

// Raster palette: a register write in the middle of a line shows from the pixel where it happened (+27 pixel pipeline lead).
static int testRasterPalette() {
    wst::AtariShifter s;
    s.setSte(true);
    std::vector<std::uint8_t> ram(0x10000, 0);          // plane data all zero: every pixel is colour 0
    s.beginFrame();
    s.startLine();
    s.setBeamCycle(100);                                 // write at cycle 100 of the line
    s.write(0xFF8240, 0x00); s.write(0xFF8241, 0x07);    // colour 0 = $007 (blue)
    s.renderLine(ram.data(), ram.size(), 0);
    s.endFrame();
    const auto& px = s.framebuffer().pixels;
    REQUIRE(px[16] != px[17]);                           // 56 + x + 27 >= 100  ->  x >= 17
    REQUIRE(px[0] == px[16] && px[17] == px[100]);
    return 0;
}

// Overscan: lines beyond 200 (opened top/bottom border) grow the frame; 200 stays the default.
static int testOverscanHeight() {
    wst::AtariShifter s;
    std::vector<std::uint8_t> ram(0x10000, 0);
    s.beginFrame();
    for (unsigned l = 0; l < 200; ++l) s.renderLine(ram.data(), ram.size(), l);
    s.endFrame();
    REQUIRE(s.framebuffer().height == 200);
    s.beginFrame();
    for (unsigned l = 0; l < 274; ++l) s.renderLine(ram.data(), ram.size(), l);
    s.endFrame();
    REQUIRE(s.framebuffer().height == 274);
    return 0;
}

// DMA sound: rewriting play=1 while a frame is playing must not restart it (only the 0->1 edge starts a frame).
static int testDmaPlayEdge() {
    wst::AtariSteAudio a;
    a.reset();
    std::vector<std::uint8_t> ram(0x10000, 1);
    a.write(0xFF8903, 0); a.write(0xFF8905, 0x10); a.write(0xFF8907, 0);
    a.write(0xFF890F, 0); a.write(0xFF8911, 0x20); a.write(0xFF8913, 0);
    a.write(0xFF8921, 0x01);
    a.write(0xFF8901, 1);
    a.tick(20000, ram.data(), ram.size());
    const std::uint32_t c = a.counter();
    REQUIRE(c > 0x1000);
    a.write(0xFF8901, 1);                                  // already playing: no restart
    REQUIRE(a.counter() == c);
    return 0;
}

// Horizontal overscan, shifter level: a line fetched with the left (cycle 4) and right (cycle 464) borders open reads 230 bytes
// (186 / 204 with only one of them) and makes the published frame the full 416 px canvas; a normal frame is cropped to 320.
static int testSideBordersShifter() {
    wst::AtariShifter s;
    std::vector<std::uint8_t> ram(0x10000, 0);
    s.beginFrame();
    s.renderLine(ram.data(), ram.size(), 0, 56, 376);
    s.endFrame();
    REQUIRE(s.framebuffer().width == 320 && s.baseAddress() == 0);
    s.beginFrame();
    s.setScanPosition(0, 0, false);
    s.renderLine(ram.data(), ram.size(), 0, 4, 464);
    s.setScanPosition(1, 0, false);
    REQUIRE(s.videoCounter() == 230);                    // (464 - 4) / 2 bytes were fetched
    s.renderLine(ram.data(), ram.size(), 1, 56, 464);
    s.setScanPosition(2, 0, false);
    REQUIRE(s.videoCounter() == 230 + 204);
    s.endFrame();
    REQUIRE(s.framebuffer().width == 416);
    return 0;
}

// Horizontal overscan, machine level: a loop that pulses 60 Hz / 50 Hz on $FF820A with a period of ~518 cycles sweeps over every
// cycle of the line, so some lines open a side border and the frame comes out 416 px wide.
static int testSideBordersMachine(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    const std::uint16_t code[] = {0x41F9, 0x00FF, 0x820A, 0x7200, 0x7402, 0x1081, 0x1082, 0x363C, 47, 0x51CB, 0xFFFE, 0x60F2};
    for (unsigned i = 0; i < sizeof(code) / 2; ++i) m.write16(0x10000 + 2 * i, code[i]);
    m.setSR(0x2700);
    m.jump(0x10000);
    unsigned wide = 0;
    std::uint64_t last = m.framebuffer().frameNumber;
    while (m.vblCount() < 8) {
        m.executeInstructions(200);
        if (m.framebuffer().frameNumber != last) { last = m.framebuffer().frameNumber; if (m.framebuffer().width == 416) ++wide; }
    }
    REQUIRE(wide >= 1);
    return 0;
}

// GLUE: 60 Hz latched at cycle 56 gives 508-cycle lines; a hi-res pulse (end of the previous line .. cycle 6) opens the left border;
// a 60 Hz pulse around 374..382 opens the right one; $FF8264 = 0 right after a non-zero $FF8265 adds the 16 STE pixels.
static int testGlueBorders() {
    {   // 508-cycle lines
        wst::StMachine m;
        m.write8(0xFF820A, 0x00);                      // 60 Hz from cycle 0 of line 0: the latch at 56 sees it
        m.advanceGlueCycles(508 * 3);
        REQUIRE(m.hblCount() == 3);
        wst::StMachine n;                               // 50 Hz: 512-cycle lines
        n.advanceGlueCycles(508 * 3);
        REQUIRE(n.hblCount() == 2);
    }
    {   // left border by a hi-res pulse
        wst::StMachine m;
        m.advanceGlueCycles(100 * 512 + 506);
        m.write8(0xFF8260, 0x02);
        m.advanceGlueCycles(12);                       // line 101, cycle 6
        m.write8(0xFF8260, 0x00);
        m.advanceGlueCycles(313 * 512 - (101 * 512 + 6));
        REQUIRE(m.framebuffer().width == 416);
        wst::StMachine plain;                          // no pulse: plain 320 picture
        plain.advanceGlueCycles(313 * 512);
        REQUIRE(plain.framebuffer().width == 320);
    }
    return 0;
}

// STE 16 extra pixels on the left: $FF8264 = 0 within 40 cycles of a non-zero $FF8265; the line starts 16 cycles earlier.
static int testWideLeftSte(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    m.write8(0xFF8265, 0x03);
    m.write8(0xFF8264, 0x00);
    m.advanceGlueCycles(2 * 313 * 512);
    REQUIRE(m.framebuffer().width == 416);
    return 0;
}

int main(int argc, char** argv) {
    if (int rc = testDmaSound()) return rc;
    if (int rc = testDmaRates()) return rc;
    if (int rc = testBlitter()) return rc;
    if (int rc = testVideoCounterWrite()) return rc;
    if (int rc = testRasterPalette()) return rc;
    if (int rc = testOverscanHeight()) return rc;
    if (int rc = testDmaPlayEdge()) return rc;
    if (int rc = testSideBordersShifter()) return rc;
    if (int rc = testGlueBorders()) return rc;
    if (argc > 1) if (int rc = testWideLeftSte(argv[1])) return rc;
    if (argc > 1) if (int rc = testSideBordersMachine(argv[1])) return rc;
    if (argc > 1) if (int rc = testStePath(argv[1])) return rc;
    if (argc > 1) if (int rc = testBlitterSte(argv[1])) return rc;
    if (argc > 1) if (int rc = testBlitterSharing(argv[1])) return rc;
    if (argc > 1) if (int rc = testSteDesktop(argv[1])) return rc;
    std::puts("PASS phase G");
    return 0;
}
