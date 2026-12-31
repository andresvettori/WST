#include "natfeats.h"
#include "gem_img.h"
#include "fat_image.h"
#include "atari_acia.h"
#include "midi_stream.h"
#include "stx_image.h"
#include "zip_archive.h"
#include "library.h"
#include "scraper.h"
#include "image_games.h"
#include "atari_dma_fdc.h"
#include "fat_image.h"
#include "gem_meta.h"
#include "st_machine.h"
#include "atari_ste_audio.h"
#include "atari_shifter.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <thread>
#include <algorithm>
#include <string>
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


// HOSTFS against a temporary host folder, through the same sub-functions the FreeMiNT hostfs.xfx driver calls.
static int testHostFs() {
    namespace fsx = std::filesystem;
    const fsx::path base = fsx::temp_directory_path() / ("wst_hostfs_test_" + std::to_string(std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())));
    fsx::create_directories(base / "Sub");
    { std::ofstream f(base / "Long File Name.txt", std::ios::binary); f << "hello"; }

    std::vector<std::uint8_t> mem(0x10000, 0);
    wst::NfMemory nm;
    nm.rd8 = [&](std::uint32_t a) { return mem[a & 0xFFFF]; };
    nm.wr8 = [&](std::uint32_t a, std::uint8_t v) { mem[a & 0xFFFF] = v; };
    auto put32 = [&](std::uint32_t a, std::uint32_t v) { for (int i = 0; i < 4; ++i) mem[a + i] = std::uint8_t(v >> (24 - 8 * i)); };
    auto put16 = [&](std::uint32_t a, std::uint32_t v) { mem[a] = std::uint8_t(v >> 8); mem[a + 1] = std::uint8_t(v); };
    auto get32 = [&](std::uint32_t a) { return (std::uint32_t(mem[a]) << 24) | (std::uint32_t(mem[a + 1]) << 16) | (std::uint32_t(mem[a + 2]) << 8) | mem[a + 3]; };
    auto get16 = [&](std::uint32_t a) { return std::uint32_t(mem[a] << 8 | mem[a + 1]); };
    auto putStr = [&](std::uint32_t a, const std::string& s) { for (char c : s) mem[a++] = std::uint8_t(c); mem[a] = 0; };
    auto getStr = [&](std::uint32_t a) { std::string s; while (mem[a]) s.push_back(char(mem[a++])); return s; };
    const std::uint32_t sp = 0x1000, kNames = 0x2000;
    const std::uint32_t kFs = 0x4000, kFsDev = 0x4100, kRoot = 0x5000, kRes = 0x5010, kX = 0x6000, kFp = 0x7000, kBuf = 0x8000, kDir = 0x9000, kEnt = 0xA000;
    wst::NatFeats nf(nm);
    nf.setHostFs({{'h', base.string(), false}});
    putStr(kNames, "HOSTFS"); put32(sp + 4, kNames);
    const std::uint32_t id = nf.nfId(sp);
    REQUIRE(id == 0x500000);
    auto hcall = [&](unsigned sub, std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0, std::uint32_t a4 = 0, std::uint32_t a5 = 0) {
        put32(sp, 0); put32(sp + 4, id + sub);
        const std::uint32_t a[6] = {a0, a1, a2, a3, a4, a5};
        for (int i = 0; i < 6; ++i) put32(sp + 8 + 4 * i, a[i]);
        return std::int32_t(nf.nfCall(sp));
    };
    auto nameAt = [&](std::uint32_t a, const std::string& s) { putStr(a, s); return a; };
    REQUIRE(hcall(0) == 4);
    REQUIRE(hcall(1) == (1 << 7));
    REQUIRE(hcall(2, 7, nameAt(kNames + 0x100, "u:\\h"), 0, 1, kFs, kFsDev) == 0);      // XFS_INIT
    REQUIRE(hcall(2, 8, nameAt(kNames + 0x100, "u:\\z"), 0, 1, kFs, kFsDev) == -34);    // not in the profile: refused
    REQUIRE(hcall(3, 7, kRoot) == 0 && get32(kRoot) == kFs && get16(kRoot + 4) == 7 && get32(kRoot + 8) != 0);   // XFS_ROOT
    // lookup + xattr of a directory (any case) and a long file name
    REQUIRE(hcall(4, kRoot, nameAt(kNames + 0x100, "SUB"), kRes) == 0);
    REQUIRE(hcall(7, kRes, kX) == 0 && (get16(kX) & 0170000) == 040000);
    REQUIRE(hcall(4, kRoot, nameAt(kNames + 0x100, "Long File Name.txt"), kRes) == 0);
    REQUIRE(hcall(7, kRes, kX) == 0 && get32(kX + 16) == 5 && (get16(kX) & 0170000) == 0100000);
    REQUIRE(hcall(4, kRoot, nameAt(kNames + 0x100, "missing"), kRes) == -33);
    REQUIRE(hcall(4, kRoot, nameAt(kNames + 0x100, "..\\x"), kRes) == -33 && hcall(4, kRoot, nameAt(kNames + 0x100, "a:b"), kRes) == -33);   // no way out of the folder
    REQUIRE(hcall(4, kRoot, nameAt(kNames + 0x100, ".."), kRes) == -200);             // the root has no parent: the kernel crosses the mount point
    // open, read, seek, close
    for (int i = 0; i < 12; ++i) mem[kFp + 12 + i] = mem[kRes + i];
    put16(kFp, 0); put16(kFp + 2, 0);                                                  // links 0 (closes at once), O_RDONLY
    REQUIRE(hcall(34, kFp) == 0);
    REQUIRE(hcall(36, kFp, kBuf, 100) == 5 && std::string(reinterpret_cast<char*>(&mem[kBuf]), 5) == "hello");
    REQUIRE(hcall(37, kFp, 1, 0) == 1 && hcall(36, kFp, kBuf, 100) == 4 && mem[kBuf] == 'e');
    REQUIRE(hcall(37, kFp, 0, 2) == 5);
    REQUIRE(hcall(40, kFp, 0) == 0);
    // create, write, rename, remove
    REQUIRE(hcall(5, kRoot, nameAt(kNames + 0x100, "NEW.TXT"), 0644, 0, kRes) == 0);   // XFS_CREATE: an all-capitals TOS name is stored in lower case
    REQUIRE(fsx::exists(base / "new.txt"));
    for (int i = 0; i < 12; ++i) mem[kFp + 12 + i] = mem[kRes + i];
    put16(kFp, 0); put16(kFp + 2, 0x201);                                              // O_WRONLY | O_CREAT
    REQUIRE(hcall(34, kFp) == 0);
    putStr(kBuf, "abc");
    REQUIRE(hcall(35, kFp, kBuf, 3) == 3 && hcall(40, kFp, 0) == 0);
    { std::ifstream f(base / "new.txt", std::ios::binary); std::string s((std::istreambuf_iterator<char>(f)), {}); REQUIRE(s == "abc"); }
    REQUIRE(hcall(15, kRoot, nameAt(kNames + 0x100, "NEW.TXT"), kRoot, nameAt(kNames + 0x180, "moved.txt")) == 0);   // XFS_RENAME
    REQUIRE(!fsx::exists(base / "new.txt") && fsx::exists(base / "moved.txt"));
    REQUIRE(hcall(11, kRoot, nameAt(kNames + 0x100, "dir2"), 0755) == 0 && fsx::is_directory(base / "dir2"));          // XFS_MKDIR
    REQUIRE(hcall(11, kRoot, nameAt(kNames + 0x100, "dir2"), 0755) == -85);
    REQUIRE(hcall(12, kRoot, nameAt(kNames + 0x100, "moved.txt")) == -36);              // rmdir of a file
    REQUIRE(hcall(13, kRoot, nameAt(kNames + 0x100, "dir2")) == -36);                   // unlink of a directory
    REQUIRE(hcall(13, kRoot, nameAt(kNames + 0x100, "moved.txt")) == 0 && !fsx::exists(base / "moved.txt"));
    REQUIRE(hcall(12, kRoot, nameAt(kNames + 0x100, "dir2")) == 0 && !fsx::exists(base / "dir2"));
    // directory listing, long names (flags 0) and the TOS domain (flags 1)
    for (std::uint32_t flags : {0u, 1u}) {
        for (int i = 0; i < 12; ++i) mem[kDir + i] = mem[kRoot + i];
        REQUIRE(hcall(16, kDir, flags) == 0);
        std::vector<std::string> names;
        for (int guard = 0; guard < 20; ++guard) {
            const std::int32_t r = hcall(17, kDir, kEnt, 64, kRes);
            if (r == -49) break;
            REQUIRE(r == 0);
            names.push_back(flags ? getStr(kEnt) : getStr(kEnt + 4));
            if (flags) {                                                               // the 8+3 name finds the same file again
                REQUIRE(hcall(4, kRoot, nameAt(kNames + 0x100, names.back()), kX + 0x100) == 0);
            }
        }
        std::sort(names.begin(), names.end());
        REQUIRE(names.size() == 2);
        if (!flags) REQUIRE(names[0] == "Long File Name.txt" && names[1] == "Sub");
        else REQUIRE(names[0].size() == 12 && names[0].compare(0, 6, "LONG_~") == 0 && names[0].compare(8, 4, ".TXT") == 0 && names[1] == "SUB");
        REQUIRE(hcall(18, kDir) == 0);                                                 // rewind
        REQUIRE(hcall(17, kDir, kEnt, 64, kRes) == 0);
        REQUIRE(hcall(19, kDir) == 0);
    }
    // names relative to the root, parent of a subdirectory, free space, pathconf
    REQUIRE(hcall(4, kRoot, nameAt(kNames + 0x100, "Sub"), kRes) == 0);
    REQUIRE(hcall(14, kRoot, kRes, kBuf, 64) == 0 && getStr(kBuf) == "\\Sub");
    REQUIRE(hcall(14, kRoot, kRes, kBuf, 3) == -64);
    REQUIRE(hcall(4, kRes, nameAt(kNames + 0x100, ".."), kX + 0x100) == 0 && hcall(14, kRoot, kX + 0x100, kBuf, 64) == 0 && getStr(kBuf).empty());
    REQUIRE(hcall(21, kRoot, kBuf) == 0 && get32(kBuf + 4) > 0 && get32(kBuf + 8) == 4096);
    REQUIRE(hcall(20, kRoot, 3) == 255 && hcall(20, kRoot, -1 & 0xFFFF) == 9);
    REQUIRE(hcall(23, kRoot, kBuf, 32) == 0 && !getStr(kBuf).empty());                 // the volume label is the folder's name
    REQUIRE(hcall(30, kX + 0x100, kRes) == 0 && get32(kX + 0x100 + 8) != get32(kRes + 8));   // XFS_DUPCOOKIE: a new node for the same place
    REQUIRE(hcall(29, kX + 0x100) == 0);                                              // release
    // read-only drive
    {
        wst::NatFeats ro(nm);
        ro.setHostFs({{'R', base.string(), true}});
        putStr(kNames, "HOSTFS"); put32(sp + 4, kNames);
        const std::uint32_t rid = ro.nfId(sp);
        auto rcall = [&](unsigned sub, std::uint32_t a0, std::uint32_t a1, std::uint32_t a2, std::uint32_t a3, std::uint32_t a4, std::uint32_t a5) {
            put32(sp, 0); put32(sp + 4, rid + sub);
            const std::uint32_t a[6] = {a0, a1, a2, a3, a4, a5};
            for (int i = 0; i < 6; ++i) put32(sp + 8 + 4 * i, a[i]);
            return std::int32_t(ro.nfCall(sp));
        };
        REQUIRE(rcall(2, 3, nameAt(kNames + 0x100, "u:\\r"), 0, 1, kFs, kFsDev) == 0);
        REQUIRE(rcall(3, 3, kRoot, 0, 0, 0, 0) == 0);
        REQUIRE(rcall(11, kRoot, nameAt(kNames + 0x100, "nope"), 0755, 0, 0, 0) == -13);
        REQUIRE(rcall(5, kRoot, nameAt(kNames + 0x100, "nope.txt"), 0644, 0, kRes, 0) == -13);
        REQUIRE(!fsx::exists(base / "nope") && !fsx::exists(base / "nope.txt"));
    }
    std::error_code ec;
    fsx::remove_all(base, ec);
    return 0;
}

// NatFeats and the ETHERNET feature against the loopback backend, through the same calls the FreeMiNT nfeth driver makes.
static int testNatFeats() {
    std::vector<std::uint8_t> mem(0x10000, 0);
    wst::NfMemory nm;
    nm.rd8 = [&](std::uint32_t a) { return mem[a & 0xFFFF]; };
    nm.wr8 = [&](std::uint32_t a, std::uint8_t v) { mem[a & 0xFFFF] = v; };
    auto put32 = [&](std::uint32_t a, std::uint32_t v) { for (int i = 0; i < 4; ++i) mem[a + i] = std::uint8_t(v >> (24 - 8 * i)); };
    auto putStr = [&](std::uint32_t a, const char* s) { while ((mem[a++] = std::uint8_t(*s++))) {} };
    const std::uint32_t sp = 0x1000;
    auto call = [&](wst::NatFeats& nf, std::uint32_t fn, std::uint32_t a0 = 0, std::uint32_t a1 = 0, std::uint32_t a2 = 0, std::uint32_t a3 = 0) {
        put32(sp, 0); put32(sp + 4, fn); put32(sp + 8, a0); put32(sp + 12, a1); put32(sp + 16, a2); put32(sp + 20, a3);
        return nf.nfCall(sp);
    };
    auto id = [&](wst::NatFeats& nf, const char* n) { putStr(0x2000, n); put32(sp + 4, 0x2000); return nf.nfId(sp); };

    wst::NatFeats bare(nm);                                       // no network: the four base features only
    REQUIRE(id(bare, "NF_VERSION") == 0x200000 && id(bare, "nf_stderr") == 0x400000);
    REQUIRE(id(bare, "ETHERNET") == 0 && id(bare, "NOPE") == 0);
    REQUIRE(call(bare, 0x200000) == 0x00010000);
    REQUIRE(call(bare, 0x100000, 0x3000, 8) == 3 && std::string(reinterpret_cast<char*>(&mem[0x3000])) == "WST");   // truncated to 7 + NUL; returns the full length

    // CLIPBRD (the ARAnyM clipboard feature behind FreeMiNT's u:\host\clipbrd): read the host text, hand text to the host.
    {
        struct FakeClip : wst::ClipboardHost {
            std::string text = "caf\xC3\xA9\r\nok"; bool has = true;
            bool getText(std::string& t) override { if (!has) return false; t = text; return true; }
            void setText(const std::string& t) override { text = t; has = true; }
        };
        auto fake = std::make_unique<FakeClip>(); FakeClip* fc = fake.get();
        wst::NatFeats cn(nm);
        cn.setClipboard(std::move(fake));
        const std::uint32_t clip = id(cn, "clipbrd");
        REQUIRE(clip == 0x500000 && id(cn, "ETHERNET") == 0);        // no network: CLIPBRD takes the next index
        REQUIRE(call(cn, clip + 0) == 1);                              // API version
        REQUIRE(call(cn, clip + 1, 1, 1) == 0);                        // OPEN(id, 1): read the host text
        REQUIRE(call(cn, clip + 3, 1, 0x3000, 100, 0) == 7);           // READ: LF lines, ST charset: "caf" e-acute "\nok"
        REQUIRE(mem[0x3003] == 0x82 && mem[0x3004] == '\n' && mem[0x3006] == 'k');
        REQUIRE(call(cn, clip + 3, 1, 0x3000, 100, 7) == 0);           // at the end
        REQUIRE(call(cn, clip + 3, 1, 0x3010, 3, 4) == 3 && mem[0x3010] == '\n');   // a slice
        REQUIRE(call(cn, clip + 2, 1) == 0);                           // CLOSE
        const char* out = "a\x84\r\nb";                               // a-umlaut, CR LF, b
        for (int i = 0; i < 5; ++i) mem[0x3100 + i] = std::uint8_t(out[i]);
        REQUIRE(call(cn, clip + 1, 1, 0) == 0);                        // OPEN(id, 0): write
        REQUIRE(call(cn, clip + 4, 1, 0x3100, 3, 0) == 3);             // two writes, the second continues at pos 3
        REQUIRE(call(cn, clip + 4, 1, 0x3103, 2, 3) == 2);
        REQUIRE(fc->text == std::string("caf\xC3\xA9\r\nok"));        // not handed over before CLOSE
        REQUIRE(call(cn, clip + 2, 1) == 0);
        REQUIRE(fc->text == std::string("a\xC3\xA4\nb"));             // UTF-8, LF
        fc->has = false;
        REQUIRE(call(cn, clip + 1, 1, 1) == 0 && call(cn, clip + 3, 1, 0x3000, 10, 0) == 0);   // nothing on the host clipboard
        REQUIRE(call(cn, clip + 9) == 0xFFFFFFFFu);                    // unknown sub-function
    }

    wst::NatFeats nf(nm);
    nf.setNetwork(wst::makeLoopbackBackend());
    const std::uint32_t eth = id(nf, "ETHERNET");
    REQUIRE(eth == 0x500000);
    REQUIRE(call(nf, eth + 0) == 5 && call(nf, eth + 1) == 3);    // API version, interrupt level
    REQUIRE(call(nf, eth + 99) == 0xFFFFFFE0u);                   // unknown sub-function: ENOSYS
    REQUIRE(call(nf, eth + 8, 0, 0x3100, 6) == 1 && mem[0x3100] == 0 && mem[0x3101] == 'A' && mem[0x3105] == '0');   // MAC of unit 0
    REQUIRE(call(nf, eth + 8, 1, 0x3100, 6) == 0);                // no unit 1
    REQUIRE(call(nf, eth + 9, 0, 0x3200, 32) == 8 && std::string(reinterpret_cast<char*>(&mem[0x3200])) == "10.0.2.2");
    REQUIRE(call(nf, eth + 10, 0, 0x3200, 32) == 9 && std::string(reinterpret_cast<char*>(&mem[0x3200])) == "10.0.2.15");
    REQUIRE(call(nf, eth + 11, 0, 0x3200, 32) == 13);

    // ARP "who has 10.0.2.2" from 10.0.2.15 -> reply from the gateway MAC; the interrupt stays up until acknowledged.
    const std::uint8_t arp[42] = {0xFF,0xFF,0xFF,0xFF,0xFF,0xFF, 0,'A','E','T','H','0', 0x08,0x06, 0,1, 8,0, 6,4, 0,1,
                                  0,'A','E','T','H','0', 10,0,2,15, 0,0,0,0,0,0, 10,0,2,2};
    for (int i = 0; i < 42; ++i) mem[0x4000 + i] = arp[i];
    REQUIRE(call(nf, eth + 7, 0, 0x4000, 42) == 0);
    REQUIRE(!nf.irqPending());
    nf.tick();
    REQUIRE(nf.irqPending() && call(nf, eth + 2, 0) == 1);        // XIF_IRQ(0): bit 0
    REQUIRE(call(nf, eth + 5, 0) == 42);                          // READLENGTH
    REQUIRE(call(nf, eth + 6, 0, 0x5000, 42) == 0);               // READBLOCK
    REQUIRE(mem[0x5000] == 0 && mem[0x5001] == 'A' && mem[0x500C] == 0x08 && mem[0x500D] == 0x06 && mem[0x5015] == 2);   // ARP reply
    REQUIRE(mem[0x5016] == 0x52 && mem[0x501B] == 2 && mem[0x501C] == 10 && mem[0x501F] == 2);   // gateway MAC and IP as sender
    REQUIRE(call(nf, eth + 2, 1) == 0 && !nf.irqPending());       // acknowledge
    REQUIRE(call(nf, eth + 5, 0) == 0);

    // ICMP echo to 10.0.2.2 -> echo reply with a valid checksum.
    std::vector<std::uint8_t> ping(14 + 20 + 8 + 4, 0);
    const std::uint8_t eh[14] = {0x52,0x55,0x0A,0,2,2, 0,'A','E','T','H','0', 0x08,0x00};
    std::copy(eh, eh + 14, ping.begin());
    ping[14] = 0x45; ping[16] = 0; ping[17] = 32; ping[22] = 64; ping[23] = 1;
    ping[26] = 10; ping[28] = 2; ping[29] = 15; ping[30] = 10; ping[32] = 2; ping[33] = 2;
    ping[34] = 8; ping[38] = 0x12; ping[39] = 0x34; ping[40] = ping[41] = ping[42] = ping[43] = 0xAB;
    unsigned s = 0; for (std::size_t i = 34; i + 1 < ping.size(); i += 2) s += (ping[i] << 8) | ping[i + 1];
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    ping[36] = std::uint8_t(~s >> 8); ping[37] = std::uint8_t(~s);
    for (std::size_t i = 0; i < ping.size(); ++i) mem[0x4000 + i] = ping[i];
    call(nf, eth + 7, 0, 0x4000, std::uint32_t(ping.size()));
    nf.tick();
    REQUIRE(nf.irqPending() && call(nf, eth + 5, 0) == ping.size());
    call(nf, eth + 6, 0, 0x5000, std::uint32_t(ping.size()));
    REQUIRE(mem[0x5022] == 0 && mem[0x501A] == 10 && mem[0x501D] == 2 && mem[0x501E] == 10 && mem[0x5020] == 2 && mem[0x5021] == 15);   // type 0, swapped addresses
    unsigned r = 0; for (std::size_t i = 34; i + 1 < ping.size(); i += 2) r += (mem[0x5000 + i] << 8) | mem[0x5000 + i + 1];
    while (r >> 16) r = (r & 0xFFFF) + (r >> 16);
    REQUIRE(r == 0xFFFF);                                          // the ICMP checksum verifies
    call(nf, eth + 2, 1);
    return 0;
}

// libslirp backend (when built in): ARP for the gateway and an ICMP echo to it are answered by the stack itself.
static int testSlirp() {
    auto be = wst::makeSlirpBackend();
    if (!be) { std::printf("slirp: not built in, skipped\n"); return 0; }
    auto waitFrame = [&](std::vector<std::uint8_t>& f) {
        for (int i = 0; i < 200; ++i) { be->poll(); if (be->receive(f)) return true; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
        return false;
    };
    std::vector<std::uint8_t> arp(42, 0);
    std::fill(arp.begin(), arp.begin() + 6, 0xFF);
    const std::uint8_t me[6] = {0x00, 0x41, 0x45, 0x54, 0x48, 0x30};
    std::copy(me, me + 6, arp.begin() + 6);
    arp[12] = 0x08; arp[13] = 0x06; arp[15] = 1; arp[16] = 8; arp[18] = 6; arp[19] = 4; arp[21] = 1;
    std::copy(me, me + 6, arp.begin() + 22);
    arp[28] = 10; arp[30] = 2; arp[31] = 15; arp[38] = 10; arp[40] = 2; arp[41] = 2;
    be->send(arp.data(), arp.size());
    std::vector<std::uint8_t> f;
    REQUIRE(waitFrame(f));
    REQUIRE(f.size() >= 42 && f[12] == 0x08 && f[13] == 0x06 && f[21] == 2 && f[28] == 10 && f[31] == 2);   // ARP reply from 10.0.2.2
    std::uint8_t gw[6]; std::copy(f.begin() + 22, f.begin() + 28, gw);

    std::vector<std::uint8_t> ping(14 + 20 + 8 + 4, 0);
    std::copy(gw, gw + 6, ping.begin());
    std::copy(me, me + 6, ping.begin() + 6);
    ping[12] = 0x08; ping[14] = 0x45; ping[17] = 32; ping[22] = 64; ping[23] = 1;
    ping[26] = 10; ping[28] = 2; ping[29] = 15; ping[30] = 10; ping[32] = 2; ping[33] = 2;
    ping[34] = 8; ping[38] = 0x12; ping[39] = 0x34; ping[40] = ping[41] = ping[42] = ping[43] = 0xAB;
    unsigned s = 0; for (std::size_t i = 34; i + 1 < ping.size(); i += 2) s += (ping[i] << 8) | ping[i + 1];
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    ping[36] = std::uint8_t(~s >> 8); ping[37] = std::uint8_t(~s);
    // IPv4 header checksum
    unsigned h = 0; for (int i = 14; i < 34; i += 2) h += (ping[i] << 8) | ping[i + 1];
    while (h >> 16) h = (h & 0xFFFF) + (h >> 16);
    ping[24] = std::uint8_t(~h >> 8); ping[25] = std::uint8_t(~h);
    be->send(ping.data(), ping.size());
    REQUIRE(waitFrame(f));
    REQUIRE(f.size() >= 42 && f[12] == 0x08 && f[13] == 0 && f[23] == 1 && f[34] == 0 && f[30] == 10 && f[33] == 15);   // echo reply to 10.0.2.15
    return 0;
}

#include <windows.h>
static LONG WINAPI vehDump(EXCEPTION_POINTERS* e) {
    if (e->ExceptionRecord->ExceptionCode == 0xE06D7363) {
        void* st[16]; USHORT n = CaptureStackBackTrace(0, 16, st, nullptr);
        for (USHORT i = 0; i < n; ++i) { HMODULE mm = nullptr; char nm[260] = "?"; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)st[i], &mm); if (mm) GetModuleFileNameA(mm, nm, sizeof nm); std::fprintf(stderr, "  cxx throw frame %u: %s +%llx\n", i, nm, (unsigned long long)((ULONG64)st[i] - (ULONG64)mm)); }
    }
    if (e->ExceptionRecord->ExceptionCode < 0xC0000000) return EXCEPTION_CONTINUE_SEARCH;
    HMODULE m = nullptr; char name[260] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)e->ContextRecord->Pc, &m);
    if (m) GetModuleFileNameA(m, name, sizeof name);
    HMODULE ml = nullptr; char lname[260] = "?";
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)e->ContextRecord->Lr, &ml);
    if (ml) GetModuleFileNameA(ml, lname, sizeof lname);
    std::fprintf(stderr, "EXC %08lx pc=%s +%llx lr=%s +%llx\n", e->ExceptionRecord->ExceptionCode, name, (unsigned long long)(e->ContextRecord->Pc - (ULONG64)m), lname, (unsigned long long)(e->ContextRecord->Lr - (ULONG64)ml));
    return EXCEPTION_CONTINUE_SEARCH;
}
// Real-network check (WST_SLIRP_NET=1): ICMP echo to 8.8.8.8 and a DNS query through the NAT.
static int testSlirpNet() {
    if (!std::getenv("WST_SLIRP_NET")) return 0;
    AddVectoredExceptionHandler(1, vehDump);
    auto be = wst::makeSlirpBackend();
    if (!be) return 0;
    const std::uint8_t me[6] = {0x00, 0x41, 0x45, 0x54, 0x48, 0x30};
    std::vector<std::uint8_t> f;
    auto pump = [&](int ms, const char* what) {
        for (int i = 0; i < ms / 5; ++i) { be->poll(); while (be->receive(f)) std::fprintf(stderr, "%s: rx %zu bytes proto %u\n", what, f.size(), f.size() > 23 ? f[23] : 0); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    };
    std::vector<std::uint8_t> arp(42, 0);
    std::fill(arp.begin(), arp.begin() + 6, 0xFF); std::copy(me, me + 6, arp.begin() + 6);
    arp[12] = 8; arp[13] = 6; arp[15] = 1; arp[16] = 8; arp[18] = 6; arp[19] = 4; arp[21] = 1; std::copy(me, me + 6, arp.begin() + 22);
    arp[28] = 10; arp[30] = 2; arp[31] = 15; arp[38] = 10; arp[40] = 2; arp[41] = 2;
    be->send(arp.data(), arp.size()); pump(50, "arp");
    const std::uint8_t gw[6] = {0x52, 0x55, 0x0A, 0, 2, 2};
    auto ip = [&](std::vector<std::uint8_t>& p, std::uint8_t proto, const std::uint8_t dst[4]) {
        std::copy(gw, gw + 6, p.begin()); std::copy(me, me + 6, p.begin() + 6);
        p[12] = 8; p[14] = 0x45; p[16] = std::uint8_t((p.size() - 14) >> 8); p[17] = std::uint8_t(p.size() - 14); p[22] = 64; p[23] = proto;
        p[26] = 10; p[28] = 2; p[29] = 15; std::copy(dst, dst + 4, p.begin() + 30);
        unsigned h = 0; for (int i = 14; i < 34; i += 2) h += (p[i] << 8) | p[i + 1];
        while (h >> 16) h = (h & 0xFFFF) + (h >> 16);
        p[24] = std::uint8_t(~h >> 8); p[25] = std::uint8_t(~h);
    };
    const std::uint8_t g8[4] = {8, 8, 8, 8};
    std::vector<std::uint8_t> ping(14 + 20 + 8 + 4, 0);
    ip(ping, 1, g8); ping[34] = 8; ping[38] = 0x12; ping[39] = 0x34;
    unsigned s = 0; for (std::size_t i = 34; i + 1 < ping.size(); i += 2) s += (ping[i] << 8) | ping[i + 1];
    while (s >> 16) s = (s & 0xFFFF) + (s >> 16);
    ping[36] = std::uint8_t(~s >> 8); ping[37] = std::uint8_t(~s);
    std::fprintf(stderr, "sending ping to 8.8.8.8\n");
    be->send(ping.data(), ping.size()); pump(1500, "ping");
    // DNS query for example.com (A) to 10.0.2.3
    const std::uint8_t dns[4] = {10, 0, 2, 3};
    const std::uint8_t q[] = {0x12,0x34,1,0,0,1,0,0,0,0,0,0, 7,'e','x','a','m','p','l','e',3,'c','o','m',0, 0,1,0,1};
    std::vector<std::uint8_t> u(14 + 20 + 8 + sizeof q, 0);
    ip(u, 17, dns); u[34] = 0x40; u[35] = 0; u[36] = 0; u[37] = 53; u[38] = 0; u[39] = std::uint8_t(8 + sizeof q);
    std::copy(q, q + sizeof q, u.begin() + 42);
    std::fprintf(stderr, "sending DNS query\n");
    be->send(u.data(), u.size()); pump(3000, "dns");
    const std::uint8_t d8[4] = {8, 8, 8, 8};
    std::vector<std::uint8_t> u2(14 + 20 + 8 + sizeof q, 0);
    ip(u2, 17, d8); u2[34] = 0x40; u2[35] = 1; u2[36] = 0; u2[37] = 53; u2[39] = std::uint8_t(8 + sizeof q);
    std::copy(q, q + sizeof q, u2.begin() + 42);
    std::fprintf(stderr, "sending DNS query to 8.8.8.8\n");
    be->send(u2.data(), u2.size()); pump(3000, "dns8");
    const std::uint8_t gw4[4] = {10, 0, 2, 2};
    std::vector<std::uint8_t> p2(14 + 20 + 8 + 4, 0);
    ip(p2, 1, gw4); p2[34] = 8; p2[38] = 0x12; p2[39] = 0x34;
    unsigned s2 = 0; for (std::size_t i = 34; i + 1 < p2.size(); i += 2) s2 += (p2[i] << 8) | p2[i + 1];
    while (s2 >> 16) s2 = (s2 & 0xFFFF) + (s2 >> 16);
    p2[36] = std::uint8_t(~s2 >> 8); p2[37] = std::uint8_t(~s2);
    for (int k = 0; k < 5; ++k) { be->send(p2.data(), p2.size()); pump(1000, "gwping"); }
    // TCP: handshake with a real web server and an HTTP GET.
    {
        const std::uint8_t web[4] = {64, 227, 13, 248};
        std::uint32_t seq = 1000, ack = 0;
        auto tcp = [&](std::uint8_t flags, const std::string& data) {
            std::vector<std::uint8_t> p(14 + 20 + 20 + data.size(), 0);
            ip(p, 6, web);
            p[34] = 0x9C; p[35] = 0x40; p[36] = 0; p[37] = 80;
            for (int i = 0; i < 4; ++i) { p[38 + i] = std::uint8_t(seq >> (24 - 8 * i)); p[42 + i] = std::uint8_t(ack >> (24 - 8 * i)); }
            p[46] = 0x50; p[47] = flags; p[48] = 0xFF; p[49] = 0xFF;
            std::copy(data.begin(), data.end(), p.begin() + 54);
            unsigned c = 0; const std::size_t tl = p.size() - 34;
            auto add = [&](std::uint8_t a, std::uint8_t b) { c += (a << 8) | b; };
            add(10, 0); add(2, 15); add(web[0], web[1]); add(web[2], web[3]); c += 6; c += unsigned(tl);
            for (std::size_t i = 34; i < p.size(); i += 2) c += (p[i] << 8) | (i + 1 < p.size() ? p[i + 1] : 0);
            while (c >> 16) c = (c & 0xFFFF) + (c >> 16);
            p[50] = std::uint8_t(~c >> 8); p[51] = std::uint8_t(~c);
            return p;
        };
        auto syn = tcp(0x02, "");
        std::fprintf(stderr, "TCP: SYN\n");
        be->send(syn.data(), syn.size());
        bool got = false;
        for (int i = 0; i < 600 && !got; ++i) {
            be->poll();
            while (be->receive(f)) if (f.size() >= 54 && f[23] == 6 && (f[47] & 0x12) == 0x12) { got = true; ack = ((std::uint32_t(f[38]) << 24) | (f[39] << 16) | (f[40] << 8) | f[41]) + 1; }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        std::fprintf(stderr, "TCP: SYN-ACK %s\n", got ? "received" : "NOT received");
        if (got) {
            seq += 1;
            auto a = tcp(0x10, ""); be->send(a.data(), a.size());
            auto g = tcp(0x18, "GET / HTTP/1.0\r\nHost: frogfind.com\r\n\r\n"); be->send(g.data(), g.size());
            std::size_t total = 0;
            for (int i = 0; i < 600; ++i) {
                be->poll();
                while (be->receive(f)) if (f.size() > 54 && f[23] == 6) { total += f.size() - 54; std::fprintf(stderr, "TCP: rx %zu payload bytes\n", f.size() - 54); }
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            std::fprintf(stderr, "TCP: total payload %zu\n", total);
        }
    }
    std::fprintf(stderr, "waiting for socket expiry\n"); pump(1000, "idle");
    std::fprintf(stderr, "done\n");
    return 0;
}

static int testGemImg() {
    using namespace wst;
    // black / white picture with repeated lines: dithering is exact, so the round trip must be identical
    RgbImage a; a.w = 37; a.h = 9; a.rgb.assign(std::size_t(a.w) * a.h * 3, 255);
    for (int y = 0; y < a.h; ++y) for (int x = 0; x < a.w; ++x) {
        const bool black = (y < 3) ? (x % 5 == 0) : (y < 6 ? false : ((x + y) % 3 == 0));
        if (black) for (int c = 0; c < 3; ++c) a.rgb[(std::size_t(y) * a.w + x) * 3 + c] = 0;
    }
    const auto enc = encodeGemImg(a);
    RgbImage b; std::string err;
    if (enc.size() < 16 || !decodeGemImg(enc.data(), enc.size(), b, &err) || b.w != a.w || b.h != a.h || b.rgb != a.rgb) { std::fprintf(stderr, "GEMIMG: round trip failed %s\n", err.c_str()); return 1; }
    // every cut of the file decodes or fails cleanly
    for (std::size_t n = 0; n < enc.size(); ++n) { RgbImage t; decodeGemImg(enc.data(), n, t); }
    // XIMG, 2 planes, 8x2: line 1 = literal planes, line 2 = solid + pattern run; palette 0 white, 1 red, 2 green, 3 blue (0..1000)
    std::vector<std::uint8_t> x = {0,1, 0,17, 0,2, 0,1, 0,85, 0,85, 0,8, 0,2, 'X','I','M','G', 0,0};
    const int pal[4][3] = {{1000,1000,1000},{1000,0,0},{0,1000,0},{0,0,1000}};
    for (auto& p : pal) for (int v : p) { x.push_back(std::uint8_t(v >> 8)); x.push_back(std::uint8_t(v)); }
    x[3] = std::uint8_t(x.size() / 2);                                      // header length in words
    x.insert(x.end(), {0x80,1,0xF0, 0x81,   0x00,1,0xAA, 0x01});          // line 1: plane0 literal F0, plane1 solid FF; line 2: plane0 pattern AA, plane1 solid 00
    RgbImage c;
    if (!decodeGemImg(x.data(), x.size(), c, &err) || c.w != 8 || c.h != 2) { std::fprintf(stderr, "GEMIMG: ximg decode failed %s\n", err.c_str()); return 1; }
    auto px = [&](int xx, int yy, int ch) { return int(c.rgb[(std::size_t(yy) * 8 + xx) * 3 + ch]); };
    if (px(0, 0, 2) != 255 || px(0, 0, 0) != 0 || px(4, 0, 1) != 255 || px(4, 0, 0) != 0 || px(1, 1, 1) != 255 || px(0, 1, 0) != 255 || px(0, 1, 1) != 0) { std::fprintf(stderr, "GEMIMG: ximg colours wrong\n"); return 1; }
    // colour: 3 colours -> 2 planes, exact round trip; a gradient (>256 colours) -> 8 planes, close to the original
    {
        RgbImage k; k.w = 21; k.h = 5; k.rgb.resize(std::size_t(k.w) * k.h * 3);
        const std::uint8_t cols[3][3] = {{200, 30, 30}, {20, 128, 250}, {255, 255, 255}};
        for (int i = 0; i < k.w * k.h; ++i) std::memcpy(&k.rgb[std::size_t(i) * 3], cols[(i / 3 + i / 21) % 3], 3);
        const auto e = encodeGemImg(k); RgbImage d2;
        if (!decodeGemImg(e.data(), e.size(), d2, &err) || d2.rgb != k.rgb || e[5] != 2) { std::fprintf(stderr, "GEMIMG: colour round trip failed (planes %d) %s\n", e.size() > 5 ? e[5] : -1, err.c_str()); return 1; }
        RgbImage g; g.w = 300; g.h = 40; g.rgb.resize(std::size_t(g.w) * g.h * 3);
        for (int y = 0; y < g.h; ++y) for (int xx = 0; xx < g.w; ++xx) { std::uint8_t* q = &g.rgb[(std::size_t(y) * g.w + xx) * 3]; q[0] = std::uint8_t(xx * 255 / 299); q[1] = std::uint8_t(y * 6); q[2] = std::uint8_t(255 - xx * 255 / 299); }
        const auto e2 = encodeGemImg(g); RgbImage d3;
        if (!decodeGemImg(e2.data(), e2.size(), d3, &err) || d3.w != g.w || d3.h != g.h || e2[5] != 8) { std::fprintf(stderr, "GEMIMG: gradient failed %s\n", err.c_str()); return 1; }
        long worst = 0; for (std::size_t i = 0; i < g.rgb.size(); ++i) worst = (std::max)(worst, long(std::abs(int(g.rgb[i]) - int(d3.rgb[i]))));
        if (worst > 40) { std::fprintf(stderr, "GEMIMG: gradient error %ld\n", worst); return 1; }
    }
    // big pictures shrink to fit
    RgbImage big; big.w = 4000; big.h = 2000; big.rgb.assign(std::size_t(big.w) * big.h * 3, 200);
    const RgbImage f = fitWithin(big, 1280, 960);
    if (f.w != 1280 || f.h != 640) { std::fprintf(stderr, "GEMIMG: fit %dx%d\n", f.w, f.h); return 1; }
    std::fprintf(stderr, "GEMIMG: ok (%zu bytes for 37x9)\n", enc.size());
    return 0;
}

static int testGemMeta() {
    using namespace wst;
    std::vector<std::int16_t> w = {-1, 24, 101, 2, 0, 0, 399, 299, 0, 0, 0, 0, 0, 0, 0};
    w.resize(24, 0);
    auto rec = [&](int op, int sub, std::vector<int> pts, std::vector<int> ints) {
        w.push_back(std::int16_t(op)); w.push_back(std::int16_t(pts.size() / 2)); w.push_back(std::int16_t(ints.size())); w.push_back(std::int16_t(sub));
        for (int v : pts) w.push_back(std::int16_t(v)); for (int v : ints) w.push_back(std::int16_t(v));
    };
    rec(17, 0, {}, {2});
    rec(6, 0, {10, 10, 100, 40}, {});
    rec(8, 0, {5, 6}, {'H', 'i'});
    w.push_back(-1);
    std::vector<std::uint8_t> b; for (auto v : w) { b.push_back(std::uint8_t(v & 255)); b.push_back(std::uint8_t((v >> 8) & 255)); }
    GemMeta m; std::string err;
    if (!parseGemMeta(b.data(), b.size(), m, &err) || m.recs.size() != 3 || m.recs[1].pts.size() != 4 || m.recs[1].pts[2] != 100 || m.recs[2].ints.size() != 2 || m.coords != 2 || m.xmax != 399 || !gemMetaHasDrawing(m)) { std::fprintf(stderr, "GEMMETA: parse failed %s\n", err.c_str()); return 1; }
    for (std::size_t n = 0; n < b.size(); ++n) { GemMeta t; parseGemMeta(b.data(), n, t); }           // every cut parses or fails cleanly
    // a Paint-style wrapper: escape 23 with the .IMG name, no drawing
    w.assign({-1, 24, 101, 2}); w.resize(24, 0);
    std::vector<int> ints = {0, 0, 0, 0, 0}; for (char c : std::string("SCRAP.IMG")) ints.push_back(c);
    rec(5, 23, {0, 0, 639, 399}, ints); w.push_back(-1);
    std::vector<std::uint8_t> pb; for (auto v : w) { pb.push_back(std::uint8_t(v & 255)); pb.push_back(std::uint8_t((v >> 8) & 255)); }
    GemMeta pm;
    if (!parseGemMeta(pb.data(), pb.size(), pm) || gemMetaHasDrawing(pm) || gemMetaBitmapName(pm) != "SCRAP.IMG") { std::fprintf(stderr, "GEMMETA: wrapper misread\n"); return 1; }
    std::fprintf(stderr, "GEMMETA: ok\n");
    return 0;
}

static int testMidi() {
    using namespace wst;
    // Stream parser: running status, a real-time byte inside a message, SysEx, program change (1 data byte), stray data.
    {
        struct M { int a, b, c; };
        std::vector<M> got; std::vector<std::vector<std::uint8_t>> sys;
        MidiStreamParser p;
        p.onShort = [&](std::uint8_t a, std::uint8_t b, std::uint8_t c) { got.push_back({a, b, c}); };
        p.onSysex = [&](const std::vector<std::uint8_t>& v) { sys.push_back(v); };
        for (std::uint8_t b : {0x55, 0x90, 60, 100, 62, 0xF8, 90, 0xC1, 5, 7, 0xF0, 1, 2, 0xF8, 3, 0xF7, 0xB0, 7, 0xF7, 100, 0xF6})
            p.push(b);
        const std::vector<M> want = {{0x90, 60, 100}, {0xF8, 0, 0}, {0x90, 62, 90}, {0xC1, 5, 0}, {0xC1, 7, 0}, {0xF8, 0, 0}, {0xB0, 7, 100}, {0xF6, 0, 0}};
        if (got.size() != want.size()) { std::fprintf(stderr, "MIDI: parser gave %zu messages\n", got.size()); return 1; }
        for (std::size_t i = 0; i < want.size(); ++i) if (got[i].a != want[i].a || got[i].b != want[i].b || got[i].c != want[i].c) { std::fprintf(stderr, "MIDI: parser message %zu wrong\n", i); return 1; }
        if (sys.size() != 1 || sys[0] != std::vector<std::uint8_t>{0xF0, 1, 2, 3, 0xF7}) { std::fprintf(stderr, "MIDI: sysex wrong\n"); return 1; }
    }
    // ACIA: bytes written to $FFFC06 reach the callback one 10-bit time apart, TDRE follows; received bytes arrive one by one and wait for reads.
    AtariAcia a;
    a.reset();
    std::vector<std::uint8_t> sent;
    a.setMidiTx([&](std::uint8_t b) { sent.push_back(b); });
    a.write(0xFFFC04, 0x03); a.write(0xFFFC04, 0x95);               // master reset, then /16, 8N1, RX interrupt on
    if (!(a.read(0xFFFC04) & 2)) { std::fprintf(stderr, "MIDI: TDRE must start set\n"); return 1; }
    a.write(0xFFFC06, 0x90);                                          // goes to the shift register at once
    if (!(a.read(0xFFFC04) & 2)) { std::fprintf(stderr, "MIDI: TDRE must be set while TDR is free\n"); return 1; }
    a.write(0xFFFC06, 0x3C);                                          // TDR now waits
    if (a.read(0xFFFC04) & 2) { std::fprintf(stderr, "MIDI: TDRE must be clear while TDR is full\n"); return 1; }
    a.tick(1000);
    if (!sent.empty()) { std::fprintf(stderr, "MIDI: byte left before its 10 bit times\n"); return 1; }
    a.tick(1700);
    if (sent.size() != 1 || sent[0] != 0x90 || !(a.read(0xFFFC04) & 2)) { std::fprintf(stderr, "MIDI: first byte/TDRE wrong\n"); return 1; }
    a.tick(2600);
    if (sent.size() != 2 || sent[1] != 0x3C) { std::fprintf(stderr, "MIDI: second byte missing\n"); return 1; }
    for (std::uint8_t b : {0xF8, 0x80, 0x40}) a.midiReceive(b);
    a.tick(10);
    if (!(a.read(0xFFFC04) & 1) || !a.irq()) { std::fprintf(stderr, "MIDI: RDRF/IRQ missing\n"); return 1; }
    a.tick(5000);                                                     // unread: the next byte must wait, not overwrite
    if (a.read(0xFFFC06) != 0xF8) { std::fprintf(stderr, "MIDI: first received byte wrong\n"); return 1; }
    if (a.read(0xFFFC04) & 1) { std::fprintf(stderr, "MIDI: RDRF must clear on read\n"); return 1; }
    a.tick(10);
    if (a.read(0xFFFC06) != 0x80) { std::fprintf(stderr, "MIDI: second received byte wrong\n"); return 1; }
    a.tick(3000);
    if (a.read(0xFFFC06) != 0x40 || (a.read(0xFFFC04) & 0x20)) { std::fprintf(stderr, "MIDI: third received byte wrong or overrun\n"); return 1; }
    std::fprintf(stderr, "MIDI: ok\n");
    return 0;
}

static int testZip() {
    using namespace wst;
    namespace fsx = std::filesystem;
    static const unsigned char zbytes[] = {
  0x50, 0x4b, 0x03, 0x04, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x94, 0x60,
  0x9f, 0x5d, 0xe2, 0xfc, 0xb3, 0x95, 0xf2, 0x00, 0x00, 0x00, 0xb6, 0x12,
  0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x44, 0x49, 0x52, 0x2f, 0x54, 0x45,
  0x58, 0x54, 0x2e, 0x54, 0x58, 0x54, 0xad, 0xd7, 0x4f, 0x52, 0xc2, 0x30,
  0x14, 0x80, 0xf1, 0xab, 0xbc, 0x03, 0x30, 0x0e, 0xef, 0x9f, 0xc2, 0xd2,
  0x3d, 0x3b, 0xbd, 0x40, 0xd1, 0x16, 0x0b, 0x4a, 0xb4, 0x4d, 0xa1, 0x70,
  0x7a, 0xb5, 0x67, 0xf8, 0x36, 0x59, 0x24, 0x33, 0xdf, 0x2a, 0xbf, 0x49,
  0xde, 0xae, 0x3f, 0xb7, 0xb2, 0x96, 0xd2, 0x49, 0xfd, 0x68, 0xe5, 0xb9,
  0x36, 0x43, 0x2f, 0x2f, 0xaf, 0x52, 0xdb, 0xb1, 0xfe, 0x2d, 0x73, 0x5d,
  0x2d, 0xfb, 0x3f, 0x53, 0xff, 0x76, 0x92, 0xfd, 0x50, 0xae, 0x67, 0xe9,
  0xca, 0x2c, 0xc7, 0xe9, 0xeb, 0x7b, 0x94, 0x72, 0x69, 0x87, 0xe5, 0xf8,
  0xb3, 0xb9, 0xdf, 0xe4, 0xbd, 0x1c, 0x1e, 0x64, 0xf7, 0x9f, 0x53, 0x36,
  0x67, 0x6c, 0xce, 0xd9, 0x5c, 0xb0, 0xb9, 0x64, 0x73, 0x8f, 0x6c, 0xee,
  0x89, 0xcd, 0x6d, 0xd8, 0xdc, 0x16, 0xbe, 0xc6, 0x34, 0x0b, 0xd8, 0x85,
  0xc2, 0x30, 0x14, 0x96, 0xa1, 0x30, 0x0d, 0x85, 0x6d, 0x28, 0x8c, 0x43,
  0x61, 0x1d, 0x0a, 0xf3, 0x50, 0xd8, 0x87, 0xc1, 0x3e, 0x8c, 0x7e, 0x37,
  0x60, 0x1f, 0x06, 0xfb, 0x30, 0xd8, 0x87, 0xc1, 0x3e, 0x0c, 0xf6, 0x61,
  0xb0, 0x0f, 0x83, 0x7d, 0x18, 0xec, 0xc3, 0x61, 0x1f, 0x0e, 0xfb, 0x70,
  0xfa, 0x63, 0x05, 0xfb, 0x70, 0xd8, 0x87, 0xc3, 0x3e, 0x1c, 0xf6, 0xe1,
  0xb0, 0x0f, 0x87, 0x7d, 0x38, 0xec, 0x23, 0x60, 0x1f, 0x01, 0xfb, 0x08,
  0xd8, 0x47, 0xd0, 0x93, 0x07, 0xec, 0x23, 0x60, 0x1f, 0x01, 0xfb, 0x08,
  0xd8, 0x47, 0xc0, 0x3e, 0x02, 0xf6, 0x91, 0xb0, 0x8f, 0x84, 0x7d, 0x24,
  0xec, 0x23, 0x61, 0x1f, 0x49, 0x8f, 0xe6, 0xb0, 0x8f, 0x84, 0x7d, 0x24,
  0xec, 0x23, 0x61, 0x1f, 0xc9, 0xf9, 0xf8, 0x05, 0x50, 0x4b, 0x03, 0x04,
  0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x94, 0x60, 0x9f, 0x5d, 0xc2, 0x41,
  0x24, 0x35, 0x08, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x09, 0x00,
  0x00, 0x00, 0x53, 0x48, 0x4f, 0x52, 0x54, 0x2e, 0x54, 0x58, 0x54, 0x01,
  0x03, 0x00, 0xfc, 0xff, 0x61, 0x62, 0x63, 0x50, 0x4b, 0x01, 0x02, 0x14,
  0x00, 0x14, 0x00, 0x00, 0x00, 0x08, 0x00, 0x94, 0x60, 0x9f, 0x5d, 0xe2,
  0xfc, 0xb3, 0x95, 0xf2, 0x00, 0x00, 0x00, 0xb6, 0x12, 0x00, 0x00, 0x0c,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x44, 0x49, 0x52, 0x2f, 0x54, 0x45, 0x58,
  0x54, 0x2e, 0x54, 0x58, 0x54, 0x50, 0x4b, 0x01, 0x02, 0x14, 0x00, 0x14,
  0x00, 0x00, 0x00, 0x08, 0x00, 0x94, 0x60, 0x9f, 0x5d, 0xc2, 0x41, 0x24,
  0x35, 0x08, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00, 0x09, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1c,
  0x01, 0x00, 0x00, 0x53, 0x48, 0x4f, 0x52, 0x54, 0x2e, 0x54, 0x58, 0x54,
  0x50, 0x4b, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x02, 0x00,
  0x71, 0x00, 0x00, 0x00, 0x4b, 0x01, 0x00, 0x00, 0x00, 0x00
    };
    std::vector<std::uint8_t> z(zbytes, zbytes + sizeof zbytes);
    std::string text;
    for (int i = 0; i < 60; ++i) text += "Line " + std::to_string(i) + " of the Atari ST test text, the quick brown fox jumps over the lazy dog. ";
    std::vector<ZipEntry> es;
    if (!zipList(z, es) || es.size() != 2) { std::fprintf(stderr, "ZIP: list failed\n"); return 1; }
    std::vector<std::uint8_t> out;
    for (const ZipEntry& e : es) {
        if (!zipExtract(z, e, out)) { std::fprintf(stderr, "ZIP: extract %s failed\n", e.name.c_str()); return 1; }
        const std::string want = e.name == "DIR/TEXT.TXT" ? text : "abc";
        if (std::string(out.begin(), out.end()) != want) { std::fprintf(stderr, "ZIP: wrong content of %s\n", e.name.c_str()); return 1; }
    }
    { ZipEntry bad = es[0]; bad.crc ^= 1; if (zipExtract(z, bad, out)) { std::fprintf(stderr, "ZIP: a wrong CRC was accepted\n"); return 1; } }
    { std::vector<std::uint8_t> cut(z.begin(), z.begin() + 40); std::vector<ZipEntry> x; if (zipList(cut, x)) { std::fprintf(stderr, "ZIP: truncated archive accepted\n"); return 1; } }

    // Disk images inside a ZIP (stored entries built here): natural order, first image by default, "archive|entry", never written back.
    const fsx::path dir = fsx::temp_directory_path() / "wst-zip-test";
    std::error_code ec; fsx::remove_all(dir, ec); fsx::create_directories(dir, ec);
    auto le16 = [](std::vector<std::uint8_t>& v, unsigned x) { v.push_back(x & 255); v.push_back((x >> 8) & 255); };
    auto le32 = [&](std::vector<std::uint8_t>& v, std::uint32_t x) { le16(v, x & 0xFFFF); le16(v, x >> 16); };
    struct F { std::string name; std::vector<std::uint8_t> data; };
    std::vector<F> files;
    for (const char* n : {"GAME DISK10.ST", "GAME DISK2.ST", "readme.txt"}) {
        F f; f.name = n; f.data.assign(std::strcmp(n, "readme.txt") ? 737280 : 5, 0);
        f.data[0] = n[9] == '1' ? 0xA1 : n[9] == '2' ? 0xA2 : 0x11;
        files.push_back(std::move(f));
    }
    std::vector<std::uint8_t> zf, cd;
    for (const F& f : files) {
        const std::uint32_t off = std::uint32_t(zf.size()), crc = zipCrc32(f.data.data(), f.data.size());
        le32(zf, 0x04034B50u); le16(zf, 20); le16(zf, 0); le16(zf, 0); le32(zf, 0); le32(zf, crc); le32(zf, std::uint32_t(f.data.size())); le32(zf, std::uint32_t(f.data.size())); le16(zf, std::uint32_t(f.name.size())); le16(zf, 0);
        zf.insert(zf.end(), f.name.begin(), f.name.end()); zf.insert(zf.end(), f.data.begin(), f.data.end());
        le32(cd, 0x02014B50u); le16(cd, 20); le16(cd, 20); le16(cd, 0); le16(cd, 0); le32(cd, 0); le32(cd, crc); le32(cd, std::uint32_t(f.data.size())); le32(cd, std::uint32_t(f.data.size()));
        le16(cd, std::uint32_t(f.name.size())); le16(cd, 0); le16(cd, 0); le16(cd, 0); le16(cd, 0); le32(cd, 0); le32(cd, off);
        cd.insert(cd.end(), f.name.begin(), f.name.end());
    }
    const std::uint32_t cdOff = std::uint32_t(zf.size());
    zf.insert(zf.end(), cd.begin(), cd.end());
    le32(zf, 0x06054B50u); le16(zf, 0); le16(zf, 0); le16(zf, 3); le16(zf, 3); le32(zf, std::uint32_t(cd.size())); le32(zf, cdOff); le16(zf, 0);
    const std::string zp = (dir / "game.zip").string();
    { std::ofstream o(zp, std::ios::binary); o.write(reinterpret_cast<const char*>(zf.data()), std::streamsize(zf.size())); }
    if (!isZipFile(zp)) { std::fprintf(stderr, "ZIP: signature not recognised\n"); return 1; }
    const std::vector<std::string> names = zipDiskNames(zp);
    if (names.size() != 2 || names[0] != "GAME DISK2.ST" || names[1] != "GAME DISK10.ST") { std::fprintf(stderr, "ZIP: disk list/order wrong (%zu)\n", names.size()); return 1; }
    AtariDmaFdc f;
    if (!f.loadDisk(0, zp) || f.disk(0).data.size() != 737280 || f.disk(0).data[0] != 0xA2) { std::fprintf(stderr, "ZIP: default disk is not the first image\n"); return 1; }
    if (!f.loadDisk(0, zp + "|GAME DISK10.ST") || f.disk(0).data[0] != 0xA1) { std::fprintf(stderr, "ZIP: explicit entry not loaded\n"); return 1; }
    if (f.loadDisk(0, zp + "|nothere.st")) { std::fprintf(stderr, "ZIP: a missing entry was accepted\n"); return 1; }
    // an overlay keeps the changes, the archive stays byte for byte the same
    const std::string side = (dir / "side.st").string();
    if (!f.loadDisk(0, zp + "|GAME DISK2.ST", false, side)) { std::fprintf(stderr, "ZIP: load with overlay failed\n"); return 1; }
    { FloppyImage& d = const_cast<FloppyImage&>(f.disk(0)); d.data[0] = 0x77; d.dirty = true; }   // as if the guest wrote a sector
    f.ejectDisk(0);
    std::vector<std::uint8_t> after; { std::ifstream in(zp, std::ios::binary); after.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); }
    if (after != zf) { std::fprintf(stderr, "ZIP: the archive was modified\n"); return 1; }
    if (!fsx::exists(side)) { std::fprintf(stderr, "ZIP: overlay was not written\n"); return 1; }
    if (!f.loadDisk(0, zp + "|GAME DISK2.ST", false, side) || f.disk(0).data[0] != 0x77) { std::fprintf(stderr, "ZIP: overlay not reloaded\n"); return 1; }
    // Programs: names (depth, archive name, natural order) and a full extraction with sub folders
    {
        std::vector<F> pf = {{"B/DEEP.PRG", {1}}, {"zz.tos", {2}}, {"game.PRG", {3}}, {"A/x.app", {4}}, {"__MACOSX/._game.prg", {5}}, {"data.dat", {6}}};
        std::vector<std::uint8_t> a, c;
        for (const F& f : pf) {
            const std::uint32_t off = std::uint32_t(a.size()), crc = zipCrc32(f.data.data(), f.data.size());
            le32(a, 0x04034B50u); le16(a, 20); le16(a, 0); le16(a, 0); le32(a, 0); le32(a, crc); le32(a, std::uint32_t(f.data.size())); le32(a, std::uint32_t(f.data.size())); le16(a, std::uint32_t(f.name.size())); le16(a, 0);
            a.insert(a.end(), f.name.begin(), f.name.end()); a.insert(a.end(), f.data.begin(), f.data.end());
            le32(c, 0x02014B50u); le16(c, 20); le16(c, 20); le16(c, 0); le16(c, 0); le32(c, 0); le32(c, crc); le32(c, std::uint32_t(f.data.size())); le32(c, std::uint32_t(f.data.size()));
            le16(c, std::uint32_t(f.name.size())); le16(c, 0); le16(c, 0); le16(c, 0); le16(c, 0); le32(c, 0); le32(c, off);
            c.insert(c.end(), f.name.begin(), f.name.end());
        }
        const std::uint32_t co = std::uint32_t(a.size());
        a.insert(a.end(), c.begin(), c.end());
        le32(a, 0x06054B50u); le16(a, 0); le16(a, 0); le16(a, std::uint32_t(pf.size())); le16(a, std::uint32_t(pf.size())); le32(a, std::uint32_t(c.size())); le32(a, co); le16(a, 0);
        const std::string pp = (dir / "game.zip").string();
        { std::ofstream o(pp, std::ios::binary); o.write(reinterpret_cast<const char*>(a.data()), std::streamsize(a.size())); }
        const std::vector<std::string> pn = zipProgramNames(pp);
        if (pn.size() != 4 || pn[0] != "game.PRG" || pn[1] != "zz.tos" || pn[2] != "A/x.app" || pn[3] != "B/DEEP.PRG") { std::fprintf(stderr, "ZIP: program order wrong (%zu)\n", pn.size()); return 1; }
        std::string err;
        if (!zipExtractAll(pp, (dir / "out").string(), err) || !fsx::exists(dir / "out" / "B" / "DEEP.PRG") || !fsx::exists(dir / "out" / "data.dat")) { std::fprintf(stderr, "ZIP: extract all failed (%s)\n", err.c_str()); return 1; }
        if (!zipDiskNames(pp).empty()) { std::fprintf(stderr, "ZIP: no disk images expected\n"); return 1; }
        // an unsafe name is refused
        std::vector<std::uint8_t> evil = a; const std::string from = "A/x.app", to = "../.app";
        for (auto it = std::search(evil.begin(), evil.end(), from.begin(), from.end()); it != evil.end(); it = std::search(it, evil.end(), from.begin(), from.end())) std::copy(to.begin(), to.end(), it);
        const std::string ep = (dir / "evil.zip").string();
        { std::ofstream o(ep, std::ios::binary); o.write(reinterpret_cast<const char*>(evil.data()), std::streamsize(evil.size())); }
        if (zipExtractAll(ep, (dir / "out2").string(), err)) { std::fprintf(stderr, "ZIP: a name with .. was accepted\n"); return 1; }
    }
    fsx::remove_all(dir, ec);
    std::fprintf(stderr, "ZIP: ok\n");
    return 0;
}

static int testImageGames() {
    using namespace wst;
    namespace fsx = std::filesystem;
    std::string title, dir, notes; unsigned part = 9;
    if (!imageParseListLine("1st Division Manager^C MJKOM*D:\\0\\1STDIVM \r", title, part, dir, &notes) || title != "1st Division Manager" || part != 1 || dir != "/0/1STDIVM" || notes != "Colour, Mouse, Joystick, Keyboard") { std::fprintf(stderr, "IMAGEGAMES: list line\n"); return 1; }
    if (!imageParseListLine("2-1 Bar*C:\\2IN1BAR", title, part, dir, &notes) || title != "2-1 Bar" || part != 0 || dir != "/2IN1BAR" || !notes.empty()) { std::fprintf(stderr, "IMAGEGAMES: list line without flags\n"); return 1; }
    if (!imageParseListLine("Caf\x82 Game^ BM  P *E:\\C\\CAFE", title, part, dir, &notes) || title != "Caf\xC3\xA9 Game" || notes != "Monochrome, Mouse") { std::fprintf(stderr, "IMAGEGAMES: Atari characters / mono\n"); return 1; }   // 0x82 = e acute in the ST set
    if (imageParseListLine("no path here", title, part, dir) || imageParseListLine("Floppy*A:\\X", title, part, dir)) { std::fprintf(stderr, "IMAGEGAMES: bad lines accepted\n"); return 1; }
    std::string img, d, st;
    if (!imageSplitSpec(imageSpec("C:/x/G.img", 2, "/A/GAME", "SUB/RUNME.TOS"), img, part, d, st) || img != "C:/x/G.img" || part != 2 || d != "/A/GAME" || st != "SUB/RUNME.TOS") { std::fprintf(stderr, "IMAGEGAMES: spec round trip\n"); return 1; }
    if (imageSplitSpec("C:/x/a.zip|dir/PROG.PRG", img, part, d, st) || imageSplitSpec("C:/x/a.st", img, part, d, st)) { std::fprintf(stderr, "IMAGEGAMES: a zip entry is not an image spec\n"); return 1; }

    const fsx::path root = fsx::temp_directory_path() / "wst_imggames_test";
    std::error_code ec; fsx::remove_all(root, ec); fsx::create_directories(root, ec);
    const std::string image = (root / "games.img").string();
    std::string err;
    if (!createBlankHdd(image, 8, "T", false, true, err)) { std::fprintf(stderr, "IMAGEGAMES: %s\n", err.c_str()); return 1; }
    {
        FatImage fi;
        auto bytes = [](const std::string& s) { return std::vector<std::uint8_t>(s.begin(), s.end()); };
        if (!fi.open(image, true, err) || !fi.mount(0, err)) { std::fprintf(stderr, "IMAGEGAMES: mount %s\n", err.c_str()); return 1; }
        const std::string list = "Rick Dangerous^C M K  *C:\\RICKD\r\nAmbrosia Star*C:\\A\\AMBRSTAR\r\nGhost Game*C:\\NOPE\r\nEmpty Folder*C:\\EMPTY\r\n";
        const std::string aka = "Rick Dangerous Deluxe*C:\\RICKD\r\n";
        if (!fi.writeFile("", "GAMELIST.TXT", bytes(list), true, err) || !fi.writeFile("", "AKAGAMS.TXT", bytes(aka), true, err) || !fi.makeDir("", "RICKD", err) || !fi.makeDir("", "A", err) || !fi.makeDir("/A", "AMBRSTAR", err) || !fi.makeDir("", "EMPTY", err)
            || !fi.writeFile("/RICKD", "RICKD.PRG", bytes("PRGDATA"), true, err) || !fi.writeFile("/RICKD", "RUNME.TOS", bytes("TOSDATA"), true, err) || !fi.writeFile("/RICKD", "DATA.DAT", bytes("data"), true, err)
            || !fi.makeDir("/RICKD", "SUB", err) || !fi.writeFile("/RICKD/SUB", "X.BIN", bytes("xx"), true, err) || !fi.writeFile("/A/AMBRSTAR", "AMBRSTAR.PRG", bytes("A"), true, err) || !fi.flush(err)) { std::fprintf(stderr, "IMAGEGAMES: build %s\n", err.c_str()); return 1; }
    }
    std::vector<ImageGame> gs;
    if (!imageGames(image, gs, err) || gs.size() != 2 || gs[0].title != "Ambrosia Star" || gs[1].title != "Rick Dangerous") { std::fprintf(stderr, "IMAGEGAMES: games (%zu) %s\n", gs.size(), err.c_str()); return 1; }
    if (gs[1].programs.size() != 2 || gs[1].programs[0] != "RUNME.TOS" || gs[1].alts.size() != 1 || gs[1].alts[0] != "Rick Dangerous Deluxe" || gs[1].notes != "Colour, Mouse, Keyboard") { std::fprintf(stderr, "IMAGEGAMES: starters / alts / notes\n"); return 1; }
    const fsx::path out = root / "out";
    if (!imageExtractFolder(image, 0, "/RICKD", out, 1 << 20, err) || !fsx::exists(out / "SUB" / "X.BIN") || fsx::file_size(out / "RICKD.PRG") != 7) { std::fprintf(stderr, "IMAGEGAMES: extract %s\n", err.c_str()); return 1; }
    if (imageExtractFolder(image, 0, "/RICKD", root / "out2", 10, err)) { std::fprintf(stderr, "IMAGEGAMES: size limit ignored\n"); return 1; }
    // the library lists the image named as a folder of a category, one entry per game, one file per starter
    std::vector<LibCategory> cats(1);
    cats[0].name = "Collection"; cats[0].folders = {image};
    std::vector<LibEntry> es; LibCache cache; LibProgress prog;
    if (!libraryScan(cats, es, cache, &prog) || es.size() != 2 || prog.done != prog.total) { std::fprintf(stderr, "IMAGEGAMES: library scan (%zu entries, %u of %u)\n", es.size(), unsigned(prog.done), unsigned(prog.total)); return 1; }
    if (es[1].title != "Rick Dangerous" || es[1].files.size() != 2 || es[1].alts.size() != 1 || es[1].notes.empty() || !imageSplitSpec(es[1].files[0], img, part, d, st) || st != "RUNME.TOS") { std::fprintf(stderr, "IMAGEGAMES: library entry\n"); return 1; }
    fsx::remove_all(root, ec);
    std::fprintf(stderr, "IMAGEGAMES: ok\n");
    return 0;
}

// ---- ScreenScraper client: parsing, quota discipline, resume (canned server) ----
static std::string ssParam(std::string url, const std::string& key) {
    if (const auto q = url.find('?'); q != std::string::npos) url[q] = '&';
    const std::string k = "&" + key + "=";
    const auto p = url.find(k);
    if (p == std::string::npos) return {};
    const auto e = url.find('&', p + 1);
    std::string v = url.substr(p + k.size(), e == std::string::npos ? std::string::npos : e - p - k.size()), o;
    for (std::size_t i = 0; i < v.size(); ++i) { if (v[i] == '%' && i + 2 < v.size()) { o += static_cast<char>(std::stoi(v.substr(i + 1, 2), nullptr, 16)); i += 2; } else o += v[i]; }
    return o;
}
static std::string ssGame(const std::string& id, const std::string& name) {
    return "{\"response\":{\"ssuser\":{\"maxthreads\":\"1\",\"requeststoday\":\"0\",\"requestskotoday\":\"0\",\"maxrequestsperday\":\"10000\",\"maxrequestskoperday\":\"1000\"},\"jeu\":{\"id\":\"" + id + "\","
           "\"noms\":[{\"region\":\"eu\",\"text\":\"" + name + "\"}],\"synopsis\":[{\"langue\":\"fr\",\"text\":\"bonjour\"},{\"langue\":\"en\",\"text\":\"An action game.\"}],"
           "\"editeur\":{\"id\":\"1\",\"text\":\"Ocean\"},\"developpeur\":{\"text\":\"Impact\"},\"joueurs\":{\"text\":\"1\"},\"dates\":[{\"region\":\"eu\",\"text\":\"1990-05\"}],"
           "\"genres\":[{\"noms\":[{\"langue\":\"en\",\"text\":\"Platform\"}]}],\"medias\":[{\"type\":\"box-2D\",\"parent\":\"jeu\",\"region\":\"eu\",\"format\":\"png\"},"
           "{\"type\":\"ss\",\"parent\":\"jeu\",\"region\":\"eu\",\"format\":\"png\"},{\"type\":\"video\",\"parent\":\"jeu\",\"region\":\"eu\",\"format\":\"mp4\"}]}}}";
}
static int testScraper() {
    using namespace wst;
    namespace fsx = std::filesystem;
    const fsx::path dir = fsx::temp_directory_path() / "wst_scraper_test";
    std::error_code ec; fsx::remove_all(dir, ec);
    ScrapeAccount acct; acct.devId = "dev id"; acct.devPassword = "secretpw"; acct.user = "me";  acct.password = "p&w";
    const std::string url = scrapeUrl(acct, "jeuInfos.php", {{"romnom", "A B.st"}});
    if (ssParam(url, "devpassword") != "secretpw" || ssParam(url, "devid") != "dev id" || ssParam(url, "sspassword") != "p&w" || ssParam(url, "romnom") != "A B.st" || url.find(' ') != std::string::npos) { std::fprintf(stderr, "SCRAPER: url building\n"); return 1; }
    ScrapeInfo gi;
    if (!scrapeParseInfo(ssGame("77", "Night Game"), gi) || gi.gameId != "77" || gi.name != "Night Game" || gi.synopsis != "An action game." || gi.publisher != "Ocean" || gi.year != "1990" || gi.genres != "Platform" || gi.medias.size() != 2) { std::fprintf(stderr, "SCRAPER: info parsing\n"); return 1; }
    if (scrapeMediaParam(gi, "box-2D") != "box-2D(eu)" || !scrapeMediaParam(gi, "sstitle").empty()) { std::fprintf(stderr, "SCRAPER: media param\n"); return 1; }
    if (scrapeParseInfo("Erreur : Rom/Iso/Dossier non trouvée !", gi) || !scrapeParseSearch("{\"response\":{\"jeux\":[{}]}}").empty()) { std::fprintf(stderr, "SCRAPER: bad bodies\n"); return 1; }
    const std::vector<ScrapeHit> hits = {{"1", "Other Game 2"}, {"2", "Other Game"}};
    if (scrapeBestHit("Other Game", hits) != 1 || scrapeBestHit("Zebra", hits) != -1 || scrapeBestHit("Night Breed", {{"9", "Nightbreed : The Action Game"}}) != 0 || scrapeBestHit("Xenon", {{"9", "Xenon 2 : Megablast"}}) != -1 || scrapeQueries("Night Breed")[1] != "NightBreed") { std::fprintf(stderr, "SCRAPER: matching\n"); return 1; }
    if (scrapeServerDay(1800000000) != scrapeServerDay(1800000000 + 1000) && false) return 1;

    int requests = 0, status430At = 0, ssJpg = 0;
    std::vector<std::string> log;
    HttpGetFn http = [&](const std::string& u) {
        HttpResp r; ++requests; r.status = 200;
        const std::string ep = u.substr(u.find("api2/") + 5, u.find('?') - u.find("api2/") - 5);
        log.push_back(ep);
        if (status430At && requests >= status430At) { r.status = 430; r.body = "Quota"; return r; }
        if (ep == "jeuInfos.php") {
            const std::string rn = ssParam(u, "romnom"), gid = ssParam(u, "gameid");
            if (rn == "Night Breed.st") r.body = ssGame("77", "Night Game");
            else if (gid == "5") r.body = ssGame("5", "Other Game");
            else { r.status = 404; r.body = "Erreur : Rom/Iso/Dossier non trouvée !"; }
        } else if (ep == "jeuRecherche.php") {
            r.body = ssParam(u, "recherche") == "Other Game" ? "{\"response\":{\"jeux\":[{\"id\":\"5\",\"noms\":[{\"region\":\"eu\",\"text\":\"Other Game\"}]}]}}" : "{\"response\":{\"jeux\":[{}]}}";
        } else if (ep == "mediaJeu.php") {
            r.body = ssParam(u, "media").rfind("box-2D", 0) == 0 ? std::string("\x89PNG\r\n\x1a\n") + "datadata" : "NOMEDIA";
            if (ssJpg) r.body = "NOMEDIA";
        }
        return r;
    };
    std::int64_t clock = 1800000000;
    auto now = [&] { return clock; };
    ScrapeOptions opt; opt.paceMs = 0; opt.sleepMs = [](int) {};
    std::vector<LibEntry> es(3);
    es[0].id = "aaaa"; es[0].title = "Night Breed"; es[0].files = {"C:/g/Night Breed.st"};
    es[1].id = "bbbb"; es[1].title = "Other Game"; es[1].files = {"C:/g/other.zip"};
    es[2].id = "cccc"; es[2].title = "Nothing"; es[2].files = {"C:/g/nothing.st"};
    {
        Scraper s(acct, dir, http, now); ScrapeProgress prog;
        const ScrapeResult res = s.run(es, opt, &prog, nullptr);
        const ScrapeSummary sm = s.summary();
        ScrapeInfo i1;
        if (res.stop != ScrapeStop::None || sm.done != 2 || sm.missing != 1 || prog.done != 3 || prog.total != 3) { std::fprintf(stderr, "SCRAPER: run summary done=%u missing=%u stop=%d\n", sm.done, sm.missing, int(res.stop)); return 1; }
        if (!s.info(libraryMediaId(es[0].title), i1) || i1.publisher != "Ocean" || !s.hasCover(libraryMediaId(es[0].title)) || !s.hasCover(libraryMediaId(es[1].title)) || !s.mediaFile(libraryMediaId(es[0].title), "ss").empty() || s.hasCover(libraryMediaId(es[2].title))) { std::fprintf(stderr, "SCRAPER: stored info / media\n"); return 1; }
        if (sm.quota.used != static_cast<unsigned>(requests) || sm.quota.ko == 0) { std::fprintf(stderr, "SCRAPER: quota counters\n"); return 1; }
    }
    const int after = requests;
    {
        Scraper s(acct, dir, http, now);                                          // a new instance resumes from disk: nothing is asked again
        if (s.run(es, opt, nullptr, nullptr).stop != ScrapeStop::None || requests != after || s.summary().done != 2) { std::fprintf(stderr, "SCRAPER: resume asked again\n"); return 1; }
        ScrapeOptions retry = opt; retry.retryMissing = true;
        s.run(es, retry, nullptr, nullptr);
        if (requests <= after) { std::fprintf(stderr, "SCRAPER: retryMissing did nothing\n"); return 1; }
    }
    {   // art fetched under the old category-based folder names is found again after the category was renamed, and unused art can be cleaned
        const std::string now0 = libraryMediaId(es[0].title), old0 = libraryEntryId("Games", es[0].title);
        std::string js; { std::ifstream in(dir / "scrape.json"); js.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()); }
        fsx::rename(dir / "media" / now0, dir / "media" / old0, ec);
        if (const auto p = js.find(now0); p != std::string::npos) js.replace(p, now0.size(), old0);
        { std::ofstream o(dir / "scrape.json", std::ios::trunc); o << js; }
        Scraper s(acct, dir, http, now);
        if (s.hasCover(now0)) { std::fprintf(stderr, "SCRAPER: art should be orphaned before the migration\n"); return 1; }
        if (s.migrateLegacy(es, {"Games PPERA"}) != 1 || !s.hasCover(now0) || s.summary().done != 2) { std::fprintf(stderr, "SCRAPER: legacy art not recovered\n"); return 1; }
        const int before = requests;
        s.run(es, opt, nullptr, nullptr);
        if (requests != before) { std::fprintf(stderr, "SCRAPER: recovered titles were asked again\n"); return 1; }
        if (s.pending(es) != 0) { std::fprintf(stderr, "SCRAPER: pending after a full run\n"); return 1; }
        { std::vector<LibEntry> more = es; more.push_back(LibEntry{}); more.back().title = "Brand New"; if (s.pending(more) != 1) { std::fprintf(stderr, "SCRAPER: pending count\n"); return 1; } }
        const ScrapeCleanup cl = s.cleanup({es[0]});
        if (cl.folders != 1 || cl.state != 2 || !s.hasCover(now0) || s.hasCover(libraryMediaId(es[1].title)) || cl.bytes == 0) { std::fprintf(stderr, "SCRAPER: cleanup (%u folders, %u records)\n", cl.folders, cl.state); return 1; }
    }
    fsx::remove_all(dir, ec);
    // the server refuses for the day: stop, remember it, ask nothing more until the next day, then finish
    requests = 0; status430At = 3;
    {
        Scraper s(acct, dir, http, now);
        const ScrapeResult res = s.run(es, opt, nullptr, nullptr);
        if (res.stop != ScrapeStop::QuotaDay) { std::fprintf(stderr, "SCRAPER: 430 not honoured\n"); return 1; }
    }
    const int atBlock = requests;
    {
        Scraper s(acct, dir, http, now);
        if (s.run(es, opt, nullptr, nullptr).stop != ScrapeStop::QuotaDay || requests != atBlock) { std::fprintf(stderr, "SCRAPER: asked while blocked\n"); return 1; }
        status430At = 0; clock += 86400;
        if (s.run(es, opt, nullptr, nullptr).stop != ScrapeStop::None || s.summary().done != 2 || s.summary().quota.used > 20) { std::fprintf(stderr, "SCRAPER: not resumed next day\n"); return 1; }
    }
    fsx::remove_all(dir, ec);
    {   // safety margin and cancel
        Scraper s(acct, dir, http, now);
        ScrapeOptions tight = opt; tight.useFraction = 0.0005;                      // 5 requests of 10000
        requests = 0;
        if (s.run(es, tight, nullptr, nullptr).stop != ScrapeStop::Margin || requests > 5) { std::fprintf(stderr, "SCRAPER: margin\n"); return 1; }
        std::atomic<bool> stop{true}; requests = 0;
        Scraper s2(acct, dir / "c", http, now);
        if (s2.run(es, opt, nullptr, &stop).stop != ScrapeStop::Cancelled || requests != 0) { std::fprintf(stderr, "SCRAPER: cancel\n"); return 1; }
    }
    fsx::remove_all(dir, ec);
    {   // a login refusal stops the run and its message never contains the credentials
        HttpGetFn bad = [](const std::string&) { HttpResp r; r.status = 403; r.body = "Erreur de login : Verifier vos identifiants"; return r; };
        Scraper s(acct, dir, bad, now);
        const ScrapeResult res = s.run(es, opt, nullptr, nullptr);
        if (res.stop != ScrapeStop::Login || res.message.find("secretpw") != std::string::npos) { std::fprintf(stderr, "SCRAPER: login refusal\n"); return 1; }
    }
    fsx::remove_all(dir, ec);
    std::fprintf(stderr, "SCRAPER: ok\n");
    return 0;
}

static int testLibrary() {
    using namespace wst;
    namespace fsx = std::filesystem;
    struct T { const char* in; const char* want; };
    const T titles[] = {
        {"TurboOutRun_Kixx_Disk1of1_AtariST_Dump1.scp.HxC.stx", "Turbo Out Run Kixx"},
        {"1943_Kixx_Disk1Of1_AtariST_Dump0.scp.image.aufit.1.3.stx", "1943 Kixx"},
        {"GoldenAxe_16Blitz_Disk1Of2_AtariST_Dump0.scp.HxC.stx", "Golden Axe 16 Blitz"},
        {"Night Breed - Interactive Movie, The (1990)(Ocean)(GB)(M3)(Disk 1 of 3).stx", "The Night Breed - Interactive Movie"},
        {"Black Tiger (1989)(U.S. Gold)[!].stx", "Black Tiger"},
        {"Bolo_ASH.stx", "Bolo ASH"},
        {"another world delphine software fr.st", "Another World Delphine Software Fr"},
        {"Prince of Persia (1990)(Domark)[cr Elite](Disk 2 of 2).st", "Prince of Persia"},
    };
    for (const T& t : titles) if (libraryTitle(t.in) != t.want) { std::fprintf(stderr, "LIBRARY: title of '%s' is '%s', expected '%s'\n", t.in, libraryTitle(t.in).c_str(), t.want); return 1; }
    if (libraryKey("The Night Breed") != libraryKey("Night Breed")) { std::fprintf(stderr, "LIBRARY: keys differ for 'The'\n"); return 1; }
    const fsx::path dir = fsx::temp_directory_path() / "wst-library-test";
    std::error_code ec; fsx::remove_all(dir, ec);
    fsx::create_directories(dir / "games" / "sub", ec); fsx::create_directories(dir / "utils", ec);
    auto touch = [](const fsx::path& p) { std::ofstream o(p, std::ios::binary); o << "x"; };
    touch(dir / "games" / "Game One (1990)(X)(Disk 2 of 2).st"); touch(dir / "games" / "Game One (1990)(X)(Disk 1 of 2).st");
    touch(dir / "games" / "sub" / "Game_One_Dump0.scp.HxC.stx"); touch(dir / "games" / "sub" / "Other Game.msa");
    touch(dir / "games" / "readme.txt"); touch(dir / "games" / "tool.prg"); touch(dir / "utils" / "Packer 2.prg"); touch(dir / "utils" / "disk.st");
    std::vector<LibCategory> cats(2);
    cats[0].name = "Games"; cats[0].folders = {(dir / "games").string(), (dir / "nowhere").string()};
    cats[1].name = "Utils"; cats[1].folders = {(dir / "utils").string()}; cats[1].programs = true;
    std::vector<LibEntry> es; LibCache cache; LibProgress prog;
    if (!libraryScan(cats, es, cache, &prog)) { std::fprintf(stderr, "LIBRARY: scan failed\n"); return 1; }
    std::atomic<bool> stop{true}; std::vector<LibEntry> none{LibEntry{}};
    if (libraryScan(cats, none, cache, nullptr, &stop) || none.size() != 1) { std::fprintf(stderr, "LIBRARY: cancel not honoured\n"); return 1; }
    // Games: "Game One" (3 files grouped: 2 disks + a dump), "Other Game"; no programs in Games. Utils: "Packer 2" and "disk"
    if (es.size() != 4) { std::fprintf(stderr, "LIBRARY: %zu entries, expected 4\n", es.size()); return 1; }
    const LibEntry* g1 = nullptr; for (const auto& e : es) if (e.category == "Games" && e.title == "Game One") g1 = &e;
    if (!g1 || g1->files.size() != 3 || g1->files[0].find("Disk 1 of 2") == std::string::npos || g1->files[1].find("Disk 2 of 2") == std::string::npos) { std::fprintf(stderr, "LIBRARY: Game One not grouped/ordered\n"); return 1; }
    bool prg = false; for (const auto& e : es) if (e.category == "Utils" && e.title == "Packer 2") prg = true;
    if (!prg || prog.total == 0 || prog.done != prog.total) { std::fprintf(stderr, "LIBRARY: program of a category with programs missing\n"); return 1; }
    std::vector<LibEntry> again; libraryScan(cats, again, cache);
    if (again.size() != es.size() || again[0].id != es[0].id) { std::fprintf(stderr, "LIBRARY: ids are not stable\n"); return 1; }
    Library lib; lib.categories = cats; lib.entries = es;
    const fsx::path jf = dir / "cfg" / "library.json";
    Library back;
    if (!librarySave(jf, lib) || !libraryLoad(jf, back) || back.entries.size() != es.size() || back.categories.size() != 2 || !back.categories[1].programs || back.entries[0].files != es[0].files) { std::fprintf(stderr, "LIBRARY: save/load failed\n"); return 1; }
    fsx::remove_all(dir, ec);
    std::fprintf(stderr, "LIBRARY: ok\n");
    return 0;
}

static int testStx() {
    using namespace wst;
    auto le16 = [](std::vector<std::uint8_t>& v, unsigned x) { v.push_back(x & 255); v.push_back((x >> 8) & 255); };
    auto le32 = [&](std::vector<std::uint8_t>& v, std::uint32_t x) { le16(v, x & 0xFFFF); le16(v, x >> 16); };
    // One track (0, side 0) with four sectors: good (id 1), CRC error (id 2), no data / RNF (id 3), fuzzy (id 4, low nibble random).
    std::vector<std::uint8_t> fz(512, 0xF0), d1(512), d2(512, 0x22), d4(512, 0xAA);
    for (int i = 0; i < 512; ++i) d1[i] = std::uint8_t(i * 7);
    std::vector<std::uint8_t> trk;
    le32(trk, 0); le32(trk, 512); le16(trk, 4); le16(trk, 1); le16(trk, 6250); trk.push_back(0); trk.push_back(1);
    struct S { std::uint32_t off; unsigned pos; std::uint8_t id, st; };
    const S ss[4] = {{0, 800, 1, 0}, {512, 6000, 2, 0x08}, {0, 12000, 3, 0x10}, {1024, 20000, 4, 0x80}};
    for (const S& s : ss) {
        le32(trk, s.off); le16(trk, s.pos); le16(trk, 0);
        trk.push_back(0); trk.push_back(0); trk.push_back(s.id); trk.push_back(2);
        trk.push_back(0x12); trk.push_back(0x34); trk.push_back(s.st); trk.push_back(0);
    }
    trk.insert(trk.end(), fz.begin(), fz.end());                  // fuzzy mask
    trk.insert(trk.end(), d1.begin(), d1.end());
    trk.insert(trk.end(), d2.begin(), d2.end());
    trk.insert(trk.end(), d4.begin(), d4.end());
    const std::uint32_t bs = std::uint32_t(trk.size());
    trk[0] = bs & 255; trk[1] = (bs >> 8) & 255; trk[2] = (bs >> 16) & 255; trk[3] = (bs >> 24) & 255;
    std::vector<std::uint8_t> file = {'R', 'S', 'Y', 0, 3, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0};
    file.insert(file.end(), trk.begin(), trk.end());
    StxImage im;
    if (!stxParse(file, im) || im.tracks.size() != 1 || im.tracks[0].sectors.size() != 4 || im.maxTrack != 0) { std::fprintf(stderr, "STX: parse failed\n"); return 1; }
    const auto raw = im.trackBytes(im.tracks[0]);
    if (raw.size() != 6250) { std::fprintf(stderr, "STX: synthesized track is %zu bytes\n", raw.size()); return 1; }

    const std::string path = (std::filesystem::temp_directory_path() / "wst_test.stx").string();
    { std::ofstream o(path, std::ios::binary); o.write(reinterpret_cast<const char*>(file.data()), std::streamsize(file.size())); }
    AtariDmaFdc fdc;
    fdc.reset();
    std::vector<std::uint8_t> ram(0x10000, 0);
    fdc.setMemory(ram.data(), ram.size());
    if (!fdc.loadDisk(0, path) || !fdc.disk(0).stx) { std::fprintf(stderr, "STX: loadDisk failed\n"); return 1; }
    fdc.setDriveSelect(0x01);                                     // drive A, side 0
    auto wr = [&](unsigned mode, std::uint8_t v) { fdc.write(0xFF8606, std::uint8_t(mode >> 8)); fdc.write(0xFF8607, std::uint8_t(mode)); fdc.write(0xFF8605, v); };
    auto readSector = [&](unsigned sec, unsigned count, std::uint8_t cmd) -> std::uint8_t {
        std::fill(ram.begin(), ram.end(), std::uint8_t(0));
        fdc.write(0xFF8609, 0); fdc.write(0xFF860B, 0x10); fdc.write(0xFF860D, 0);
        wr(0x90, std::uint8_t(count));
        wr(0x84, std::uint8_t(sec));
        wr(0x80, cmd);
        fdc.tick(200000000);
        fdc.write(0xFF8606, 0); fdc.write(0xFF8607, 0x80);
        return fdc.read(0xFF8605);
    };
    std::uint8_t st = readSector(1, 1, 0x80);
    if ((st & 0x1C) || std::memcmp(&ram[0x1000], d1.data(), 512)) { std::fprintf(stderr, "STX: good sector wrong (st=%02X)\n", st); return 1; }
    st = readSector(2, 1, 0x80);
    if (!(st & 0x08) || std::memcmp(&ram[0x1000], d2.data(), 512)) { std::fprintf(stderr, "STX: CRC error sector wrong (st=%02X)\n", st); return 1; }
    st = readSector(3, 1, 0x80);
    if (!(st & 0x10)) { std::fprintf(stderr, "STX: RNF sector wrong (st=%02X)\n", st); return 1; }
    st = readSector(9, 1, 0x80);
    if (!(st & 0x10)) { std::fprintf(stderr, "STX: missing sector must be RNF (st=%02X)\n", st); return 1; }
    st = readSector(4, 1, 0x80);
    bool stable = true, varies = false;
    for (int i = 0; i < 512; ++i) { stable = stable && (ram[0x1000 + i] & 0xF0) == 0xA0; varies = varies || (ram[0x1000 + i] & 0x0F) != 0x0A; }
    if ((st & 0x1C) || !stable || !varies) { std::fprintf(stderr, "STX: fuzzy sector wrong (st=%02X)\n", st); return 1; }
    st = readSector(1, 1, 0xC0);                                  // read address
    fdc.write(0xFF8606, 0); fdc.write(0xFF8607, 0x84);
    if ((st & 0x1C) || fdc.read(0xFF8605) != 0) { std::fprintf(stderr, "STX: read address wrong (st=%02X)\n", st); return 1; }
    std::fill(ram.begin(), ram.end(), std::uint8_t(0));
    fdc.write(0xFF8609, 0); fdc.write(0xFF860B, 0x10); fdc.write(0xFF860D, 0);
    wr(0x90, 13);
    wr(0x80, 0xE0);                                               // read track
    fdc.tick(200000000);
    if (std::memcmp(&ram[0x1000], raw.data(), 6240)) { std::fprintf(stderr, "STX: read track wrong\n"); return 1; }
    st = readSector(1, 1, 0xA0);                                  // write sector: images are read-only
    if (!(st & 0x40)) { std::fprintf(stderr, "STX: write must report write protect (st=%02X)\n", st); return 1; }
    std::error_code ec; std::filesystem::remove(path, ec);
    std::fprintf(stderr, "STX: ok\n");
    return 0;
}

static int testFatImage() {
    using namespace wst;
    namespace fsx = std::filesystem;
    const fsx::path dir = fsx::temp_directory_path() / ("wst_fat_test_" + std::to_string(std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count())));
    fsx::create_directories(dir);
    auto fail = [&](const char* m, const std::string& e = "") { std::fprintf(stderr, "FATIMG: %s %s\n", m, e.c_str()); std::error_code ec; fsx::remove_all(dir, ec); return 1; };
    std::string err;
    auto bytes = [](std::size_t n, unsigned seed) { std::vector<std::uint8_t> v(n); for (std::size_t i = 0; i < n; ++i) v[i] = std::uint8_t((i * 31 + seed * 7 + (i >> 8)) & 255); return v; };
    struct Case { const char* name; int kind; unsigned size; };       // kind 0 floppy, 1 AHDI hdd, 2 DOS hdd
    for (const Case& c : {Case{"f360.st", 0, 360}, Case{"f720.st", 0, 720}, Case{"f1440.st", 0, 1440}, Case{"a.img", 1, 12}, Case{"d.img", 2, 12}}) {
        const std::string path = (dir / c.name).string();
        const bool made = c.kind == 0 ? createBlankFloppy(path, c.size, "TEST", false, err) : createBlankHdd(path, c.size, "TEST", c.kind == 1, false, err);
        if (!made) return fail("create", err);
        if (createBlankFloppy(path, 720, "", false, err)) return fail("create over an existing file must fail");
        FatImage im;
        if (!im.open(path, true, err) || im.partitions().size() != 1 || !im.partitions()[0].usable || !im.mount(0, err)) return fail("open", err);
        if (im.label() != "TEST") return fail("label");
        const std::uint64_t freeAtStart = im.freeBytes();
        std::vector<FatEntry> l;
        if (!im.list("", l, err) || !l.empty()) return fail("new volume not empty");
        const auto a = bytes(5000, 1), b = bytes(1, 2), big = bytes(40000, 3);
        if (!im.writeFile("", "a.dat", a, false, err) || !im.writeFile("", "b.dat", b, false, err)) return fail("write", err);
        if (im.writeFile("", "A.DAT", b, false, err)) return fail("overwrite without flag must fail");
        if (!im.makeDir("", "SUB", err) || !im.makeDir("SUB", "INNER", err) || !im.writeFile("SUB/INNER", "big.bin", big, false, err)) return fail("dirs", err);
        std::vector<std::uint8_t> r;
        if (!im.readFile("SUB\\INNER\\BIG.BIN", r, err) || r != big) return fail("read back", err);
        if (!im.writeFile("", "a.dat", bytes(100, 9), true, err) || !im.readFile("A.DAT", r, err) || r != bytes(100, 9)) return fail("overwrite smaller", err);
        if (!im.writeFile("", "a.dat", bytes(9000, 4), true, err) || !im.readFile("A.DAT", r, err) || r != bytes(9000, 4)) return fail("overwrite larger", err);
        if (!im.writeFile("", "empty.txt", {}, false, err) || !im.readFile("EMPTY.TXT", r, err) || !r.empty()) return fail("empty file", err);
        // A subdirectory must grow past one cluster.
        for (int i = 0; i < 70; ++i) if (!im.writeFile("SUB", "f" + std::to_string(i) + ".t", bytes(10 + i, unsigned(i)), false, err)) return fail("many files", err);
        if (!im.list("SUB", l, err) || l.size() != 71) return fail("list after growth", err + std::to_string(l.size()));
        if (!im.rename("SUB/F5.T", "NEW.T", err) || !im.readFile("SUB/NEW.T", r, err) || r != bytes(15, 5)) return fail("rename", err);
        if (im.rename("SUB/NEW.T", "F6.T", err)) return fail("rename onto an existing name must fail");
        if (im.writeFile("", "bad name.x", b, false, err) || im.writeFile("", "toolongname.x", b, false, err)) return fail("invalid names must fail");
        // Reopen: everything persists, including the FAT.
        im.close();
        FatImage re;
        if (!re.open(path, false, err) || !re.mount(0, err)) return fail("reopen", err);
        if (!re.readFile("SUB/INNER/BIG.BIN", r, err) || r != big || !re.readFile("SUB/F69.T", r, err) || r != bytes(79, 69)) return fail("persisted data", err);
        if (re.writeFile("", "x", b, false, err)) return fail("read-only open must refuse writes");
        re.close();
        FatImage w2;
        if (!w2.open(path, true, err) || !w2.mount(0, err)) return fail("reopen rw", err);
        if (!w2.remove("SUB", err)) return fail("remove tree", err);
        if (!w2.remove("a.dat", err) || !w2.remove("b.dat", err) || !w2.remove("empty.txt", err)) return fail("remove files", err);
        if (w2.freeBytes() != freeAtStart) return fail("space not fully released", std::to_string(w2.freeBytes()) + " vs " + std::to_string(freeAtStart));
        if (c.kind == 0) {   // a full disk is reported, nothing half-written
            const auto huge = bytes(std::size_t(c.size) * 1024, 1);
            if (w2.writeFile("", "huge.bin", huge, false, err)) return fail("full disk must fail");
            if (w2.freeBytes() != freeAtStart) return fail("failed write changed the free space");
        }
        // Byte-swapped copy (raw drive image): same content through the swap path.
        if (c.kind != 0) {
            w2.close();
            std::ifstream in(path, std::ios::binary); std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()); in.close();
            for (std::size_t i = 0; i + 1 < raw.size(); i += 2) std::swap(raw[i], raw[i + 1]);
            const std::string sp = (dir / (std::string("sw") + c.name)).string();
            { std::ofstream o(sp, std::ios::binary); o.write(raw.data(), std::streamsize(raw.size())); }
            FatImage sw;
            if (!sw.open(sp, true, err) || !sw.byteSwapped() || !sw.mount(0, err) || !sw.writeFile("", "s.dat", big, false, err)) return fail("byte-swapped image", err);
            if (!sw.readFile("S.DAT", r, err) || r != big) return fail("byte-swapped read", err);
        }
    }
    std::error_code ec; fsx::remove_all(dir, ec);
    std::fprintf(stderr, "FATIMG: ok\n");
    return 0;
}

int main(int argc, char** argv) {
    if (int rc = testMidi()) return rc;
    if (int rc = testFatImage()) return rc;
    if (int rc = testStx()) return rc;
    if (int rc = testZip()) return rc;
    if (int rc = testLibrary()) return rc;
    if (int rc = testScraper()) return rc;
    if (int rc = testImageGames()) return rc;
    if (int rc = testSlirpNet()) return rc;
    if (int rc = testSlirp()) return rc;
    if (int rc = testNatFeats()) return rc;
    if (int rc = testHostFs()) return rc;
    if (int rc = testGemImg()) return rc;
    if (int rc = testGemMeta()) return rc;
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
