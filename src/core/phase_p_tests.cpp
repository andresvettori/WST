// Phase P: STE joypad ports (row-select matrix, paddles) on the machine bus.
#include "st_machine.h"
#include <cstdio>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(int argc, char** argv) {
    using P = wst::AtariStePads;
    wst::StMachine m;
    REQUIRE(argc > 1 && m.loadRom(argv[1]));          // an STE (256K) ROM
    auto& pads = m.stePads();

    // Nothing pressed, nothing selected: all ones.
    REQUIRE(m.read16(0xFF9200) == 0xFFFF && m.read16(0xFF9202) == 0xFFFF);
    // Pad A: Right + Up on the directions row (select bit0 = 0), Fire A on $FF9200.
    pads.set(0, P::Up | P::Right, P::A);
    m.write16(0xFF9202, 0xFFFE);
    REQUIRE((m.read16(0xFF9202) >> 8 & 0x0F) == (~(P::Up | P::Right) & 0x0F));
    REQUIRE((m.read16(0xFF9200) & 0x02) == 0);          // pad A button A pressed (bit1 low)
    // Row 1 selects B instead; A is released there.
    m.write16(0xFF9202, 0xFFFD);
    REQUIRE((m.read16(0xFF9200) & 0x02) == 0x02);
    pads.set(0, 0, P::B | P::KeyStar | P::Key1);
    REQUIRE((m.read16(0xFF9200) & 0x02) == 0);          // B on row 1
    REQUIRE((m.read16(0xFF9202) >> 8 & 0x0F) == (~(1u | 8u) & 0x0F));   // keypad column *,7,4,1 -> bits 0 and 3
    // Pause is only seen on the first row, on bit 0.
    pads.set(0, 0, P::Pause);
    m.write16(0xFF9202, 0xFFFE);
    REQUIRE((m.read16(0xFF9200) & 0x01) == 0);
    // Pad B uses the high nibble of the select and of the result.
    pads.set(0, 0, 0); pads.set(1, P::Left, P::A);
    m.write16(0xFF9202, 0xFFEF);
    REQUIRE((m.read16(0xFF9202) >> 8 & 0xF0) == (~P::Left << 4 & 0xF0));
    REQUIRE((m.read16(0xFF9200) & 0x08) == 0);
    // Paddles: centre $24, digital extremes $04 / $43.
    pads.set(0, P::Left, 0);
    REQUIRE(m.read8(0xFF9211) == 0x04 && m.read8(0xFF9213) == 0x24);
    pads.set(0, P::Right | P::Down, 0);
    REQUIRE(m.read8(0xFF9211) == 0x43 && m.read8(0xFF9213) == 0x43);
    std::puts("PASS phase P");
    return 0;
}
