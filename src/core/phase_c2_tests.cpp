#include "st_machine.h"
#include "atari_acia.h"

#include <cstdio>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

constexpr std::uint32_t kStatus = 0xFFFC00, kData = 0xFFFC02;

static int testAcia() {
    wst::AtariAcia a;
    a.reset();
    REQUIRE((a.read(kStatus) & 0x01) == 0);          // nothing received yet
    REQUIRE((a.read(kStatus) & 0x02) != 0);          // TDRE
    a.tick(20000);
    REQUIRE((a.read(kStatus) & 0x01) != 0);          // IKBD power-on 0xF1
    REQUIRE(a.read(kData) == 0xF1);
    REQUIRE((a.read(kStatus) & 0x01) == 0);          // reading clears RDRF
    REQUIRE(a.read(kStatus + 1) == 0xFF);            // odd bytes not driven

    a.ikbd().keyEvent(0x1E, true);
    a.ikbd().keyEvent(0x1E, false);
    a.tick(20000);
    REQUIRE(a.read(kData) == 0x1E);
    a.tick(20000);
    REQUIRE(a.read(kData) == 0x9E);

    // Mouse: left button then relative move.
    a.ikbd().mouseButtons(true, false);
    a.ikbd().mouseMove(5, -3);
    for (std::uint8_t expect : {0xFA, 0x00, 0x00, 0xFA, 0x05, 0xFD}) { a.tick(20000); REQUIRE(a.read(kData) == expect); }

    // TX busy while a byte is shifted out; command round-trip (read clock).
    a.write(kData, 0x1C);
    REQUIRE((a.read(kStatus) & 0x02) == 0);
    a.tick(20000);
    REQUIRE((a.read(kStatus) & 0x02) != 0);
    a.tick(20000);
    REQUIRE(a.read(kData) == 0xFC);
    for (int i = 0; i < 6; ++i) { a.tick(20000); (void)a.read(kData); }

    // IKBD reset command: 0x80 0x01 -> 0xF1.
    a.write(kData, 0x80); a.tick(20000); a.write(kData, 0x01); a.tick(20000); a.tick(20000);
    REQUIRE(a.read(kData) == 0xF1);

    // IRQ: only with CR7 set.
    a.ikbd().keyEvent(0x01, true);
    a.tick(20000);
    REQUIRE(!a.irq());
    a.write(kStatus, 0x95);
    REQUIRE(a.irq());
    (void)a.read(kData);
    REQUIRE(!a.irq());
    // Master reset clears state.
    a.ikbd().keyEvent(0x02, true); a.tick(20000);
    a.write(kStatus, 0x03);
    REQUIRE((a.read(kStatus) & 0x01) == 0);
    return 0;
}

static int testIrqDelivery(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    // Level-6 MFP handler for channel 6 (GPIP4, vector $46): read ACIA data, RTE. Counts via $3000.
    m.write32(0x46 * 4, 0x2000);
    const std::uint16_t h[] = {0x1039, 0x00FF, 0xFC02, 0x52B8, 0x3000, 0x4E73};  // MOVE.B $FFFC02,D0; ADDQ.L #1,$3000.W; RTE
    for (unsigned i = 0; i < 6; ++i) m.write16(0x2000 + 2 * i, h[i]);
    m.write32(0x3000, 0);
    m.write16(0x1000, 0x60FE);                       // BRA.S *
    m.setSP(0x8000);
    m.jump(0x1000);
    m.write8(0xFFFA03, 0x00);                        // AER: GPIP4 falling edge
    m.write8(0xFFFA17, 0x40);                        // VR
    m.write8(0xFFFA09, 0x40); m.write8(0xFFFA15, 0x40);
    m.write8(0xFFFC00, 0x95);                        // ACIA: RX IRQ enable
    m.setSR(0x2000);
    for (int i = 0; i < 5000; ++i) m.executeInstructions(10);
    REQUIRE(m.read32(0x3000) == 1);                  // power-on 0xF1
    m.ikbd().keyEvent(0x39, true);
    m.ikbd().keyEvent(0x39, false);
    for (int i = 0; i < 20000; ++i) m.executeInstructions(10);
    REQUIRE(m.read32(0x3000) == 3);
    REQUIRE(m.vectorCount(0x46) == 3);
    return 0;
}

int main(int argc, char** argv) {
    if (int rc = testAcia()) return rc;
    if (argc > 1) if (int rc = testIrqDelivery(argv[1])) return rc;
    std::puts("PASS phase C2");
    return 0;
}
