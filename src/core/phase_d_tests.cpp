#include "st_machine.h"
#include "atari_shifter.h"

#include <cstdio>
#include <vector>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

static std::uint64_t fnv(const wst::Framebuffer& fb) {
    std::uint64_t h = 1469598103934665603ull;
    for (unsigned y = 0; y < fb.height; ++y)
        for (unsigned x = 0; x < fb.width; ++x) {
            h ^= fb.pixels[y * wst::Framebuffer::kMaxWidth + x];
            h *= 1099511628211ull;
        }
    return h;
}

static int testRegisters() {
    wst::AtariShifter s;
    s.reset();
    s.write(0xFF8240, 0x0F);  // hi byte masked on ST
    s.write(0xFF8241, 0xFF);
    REQUIRE(s.palette(0) == 0x0777);  // ST: 3 bits per channel

    s.write(0xFF8240, 0x07); s.write(0xFF8241, 0x25);
    REQUIRE(s.palette(0) == 0x0725);
    REQUIRE(s.read(0xFF8240) == 0x07 && s.read(0xFF8241) == 0x25);
    REQUIRE(s.paletteToRgba(0x0700) == 0xFFFF0000u);
    REQUIRE(s.paletteToRgba(0x0007) == 0xFF0000FFu);
    s.write(0xFF8201, 0x01); s.write(0xFF8203, 0x80);
    REQUIRE(s.baseAddress() == 0x018000);
    s.write(0xFF820D, 0x44);                 // ignored on ST
    REQUIRE(s.baseAddress() == 0x018000 && s.read(0xFF820D) == 0);
    s.write(0xFF8260, 0x03);
    REQUIRE(s.resolution() == wst::AtariShifter::High);

    wst::AtariShifter e; e.reset(); e.setSte(true);
    e.write(0xFF8240, 0x08); e.write(0xFF8241, 0x00);  // STE: bit3 = LSB of 4-bit channel
    REQUIRE(e.paletteToRgba(e.palette(0)) == 0xFF110000u);
    e.write(0xFF8240, 0x0F); e.write(0xFF8241, 0xFF);
    REQUIRE(e.paletteToRgba(e.palette(0)) == 0xFFFFFFFFu);
    e.write(0xFF8201, 0x01); e.write(0xFF8203, 0x00); e.write(0xFF820D, 0x35);
    REQUIRE(e.baseAddress() == 0x010034);    // low byte bit0 ignored
    return 0;
}

// TT shifter modes ($FF8262): TT medium 640x480x4, TT low 320x480x8, TT high 1280x960x1 (palette $0RGB at $FF8400).
static int testTtVideo() {
    wst::StMachine m;
    m.setRamSize(4 * 1024 * 1024);
    m.setTt(true);
    m.write8(0xFF8201, 0x01); m.write8(0xFF8203, 0x00);
    // TT medium: pixel 0 = colour 1 (plane 0 set), palette[1] = red
    m.write16(0xFF8262, 0x0400);
    m.write16(0xFF8402, 0x0F00);
    m.write16(0x10000, 0x8000);
    m.advanceGlueCycles(512 * 313 * 2);
    REQUIRE(m.framebuffer().width == 640 && m.framebuffer().height == 480);
    REQUIRE(m.framebuffer().pixels[0] == 0xFFFF0000u);
    REQUIRE(m.framebuffer().pixels[1] == 0xFF000000u);   // colour 0 = palette[0] = black
    // TT low: all 8 planes set on pixel 0 = colour 255 = green
    m.write16(0xFF8262, 0x0700);
    m.write16(0xFF85FE, 0x00F0);
    for (unsigned p = 0; p < 8; ++p) m.write16(0x10000 + 2 * p, 0x8000);
    m.advanceGlueCycles(512 * 313 * 2);
    REQUIRE(m.framebuffer().width == 320 && m.framebuffer().height == 480);
    REQUIRE(m.framebuffer().pixels[0] == 0xFF00FF00u);
    // TT high: bit set = white with palette 0 bit 0 clear (as the ST's high res)
    m.write16(0xFF8262, 0x0600);
    m.write16(0x10000, 0x8000);
    m.advanceGlueCycles(512 * 313 * 2);
    REQUIRE(m.framebuffer().width == 1280 && m.framebuffer().height == 960);
    REQUIRE(m.framebuffer().pixels[0] == 0xFFFFFFFFu && m.framebuffer().pixels[1] == 0xFF000000u);
    // back to ST low: the ST path again
    m.write16(0xFF8262, 0x0000);
    m.advanceGlueCycles(512 * 313 * 2);
    REQUIRE(m.framebuffer().width == 320 && m.framebuffer().height == 200);
    return 0;
}

// Draw a synthetic screen into RAM, run one PAL frame of GLUE, check the emitted frame.
static int testRender() {
    wst::StMachine m;
    m.setRamSize(1024 * 1024);
    // Low res: base $10000. Line 0, first 16 px: planes = 1,2,4,8 pattern -> colour index per pixel.
    // pixel x (bit 15-x): plane0 = x&1, plane1 = (x>>1)&1, plane2 = (x>>2)&1, plane3 = (x>>3)&1
    std::uint16_t p[4] = {0, 0, 0, 0};
    for (unsigned x = 0; x < 16; ++x)
        for (unsigned pl = 0; pl < 4; ++pl) p[pl] |= ((x >> pl) & 1u) << (15 - x);
    for (unsigned pl = 0; pl < 4; ++pl) { m.write16(0x10000 + 2 * pl, p[pl]); }
    m.write16(0x10000 + 160, 0xFFFF);        // line 1, plane0 all set -> colour 1
    for (unsigned i = 0; i < 16; ++i) {      // palette i = grey-ish unique: red=i&7
        m.write8(0xFF8240 + 2 * i, i & 7);
        m.write8(0xFF8241 + 2 * i, 0);
    }
    m.write8(0xFF8201, 0x01); m.write8(0xFF8203, 0x00);
    m.advanceGlueCycles(512 * 313);          // frame 1 latches base at wrap
    m.advanceGlueCycles(512 * 313);          // frame 2 renders and emits
    const auto& fb = m.framebuffer();
    REQUIRE(fb.width == 320 && fb.height == 200 && fb.frameNumber >= 2);
    for (unsigned x = 0; x < 16; ++x) {
        const unsigned idx = x;
        const std::uint32_t expect = m.shifter().paletteToRgba(m.shifter().palette(idx));
        REQUIRE(fb.pixels[x] == expect);
    }
    REQUIRE(fb.pixels[1 * wst::Framebuffer::kMaxWidth + 0] == m.shifter().paletteToRgba(m.shifter().palette(1)));

    // Medium res 640x200: 2 planes.
    m.write8(0xFF8260, 0x01);
    m.write16(0x10000, 0x8000); m.write16(0x10002, 0x0000);  // pixel0 colour 1
    m.write16(0x10004, 0x0000); m.write16(0x10006, 0x0000);
    m.advanceGlueCycles(512 * 313 * 2);
    REQUIRE(m.framebuffer().width == 640 && m.framebuffer().height == 200);
    REQUIRE(m.framebuffer().pixels[0] == m.shifter().paletteToRgba(m.shifter().palette(1)));

    // High res 640x400, 1 plane; 2 rows per displayed line.
    m.write8(0xFF8260, 0x02);
    m.write16(0x10000, 0x8000);
    m.advanceGlueCycles(512 * 313 * 2);
    REQUIRE(m.framebuffer().width == 640 && m.framebuffer().height == 400);
    {   // mono monitor: black/white only, pixel XOR palette-0 bit 0
        const bool inv = m.shifter().palette(0) & 1;
        REQUIRE(m.framebuffer().pixels[0] == (inv ? 0xFF000000u : 0xFFFFFFFFu));
        REQUIRE(m.framebuffer().pixels[1] == (inv ? 0xFFFFFFFFu : 0xFF000000u));
    }
    return 0;
}

// Raster: a palette change between two lines shows on the second line only.
static int testRaster() {
    wst::StMachine m;
    m.setRamSize(1024 * 1024);
    for (unsigned y = 0; y < 2; ++y) m.write16(0x10000 + 160 * y, 0xFFFF);  // colour 1 on lines 0,1
    m.write8(0xFF8201, 0x01); m.write8(0xFF8203, 0x00);
    m.write8(0xFF8242, 0x00); m.write8(0xFF8243, 0x07);                    // colour 1 = blue
    m.advanceGlueCycles(512 * 313);
    // Frame 2: run to just after line 0 ends (line 63, past DE end), change colour, finish frame.
    m.advanceGlueCycles(512 * 63 + 400);
    m.write8(0xFF8242, 0x07); m.write8(0xFF8243, 0x00);                    // colour 1 = red
    m.advanceGlueCycles(512 * 313 - (512 * 63 + 400));
    const auto& fb = m.framebuffer();
    REQUIRE(fb.pixels[0] == 0xFF0000FFu);
    REQUIRE(fb.pixels[wst::Framebuffer::kMaxWidth] == 0xFFFF0000u);
    return 0;
}

#ifndef GOLDEN_DESKTOP_HASH
#define GOLDEN_DESKTOP_HASH 0x7a4aeee10ac220beull
#endif
static int testBootFrame(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    while (m.vblCount() < 1000) m.executeInstructions(1000);
    const auto& fb = m.framebuffer();
    REQUIRE(fb.width == 320 && fb.height == 200);
    // Desktop: more than one colour on screen.
    unsigned distinct = 0; std::uint32_t seen[4] = {0, 0, 0, 0};
    for (unsigned i = 0; i < 320 * 200 && distinct < 3; ++i) {
        const std::uint32_t c = fb.pixels[(i / 320) * wst::Framebuffer::kMaxWidth + i % 320];
        bool f = false; for (unsigned k = 0; k < distinct; ++k) f |= seen[k] == c;
        if (!f) seen[distinct++] = c;
    }
    REQUIRE(distinct >= 2);
    const std::uint64_t h = fnv(fb);
    std::printf("desktop hash=%016llx\n", static_cast<unsigned long long>(h));
    REQUIRE(h == GOLDEN_DESKTOP_HASH);
    return 0;
}

int main(int argc, char** argv) {
    if (int rc = testRegisters()) return rc;
    if (int rc = testRender()) return rc;
    if (int rc = testTtVideo()) return rc;
    if (int rc = testRaster()) return rc;
    if (argc > 1) if (int rc = testBootFrame(argv[1])) return rc;
    std::puts("PASS phase D");
    return 0;
}
