#include "st_machine.h"
#include "atari_mfp.h"

#include <cstdio>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

namespace {
constexpr std::uint32_t kIERA = 0xFFFA07, kIERB = 0xFFFA09, kIPRA = 0xFFFA0B, kIPRB = 0xFFFA0D;
constexpr std::uint32_t kISRA = 0xFFFA0F, kISRB = 0xFFFA11, kIMRA = 0xFFFA13, kIMRB = 0xFFFA15;
constexpr std::uint32_t kVR = 0xFFFA17, kTACR = 0xFFFA19, kTBCR = 0xFFFA1B, kTCDCR = 0xFFFA1D;
constexpr std::uint32_t kTADR = 0xFFFA1F, kTBDR = 0xFFFA21, kTCDR = 0xFFFA23, kTDDR = 0xFFFA25;
constexpr std::uint32_t kAER = 0xFFFA03;
}

static int testMfp() {
    // Timers A-D: delay mode underflow -> IPR/ack/vector.
    struct T { std::uint32_t ier, imr, ctl, data; unsigned channel; std::uint8_t bit; bool a; std::uint8_t mode; };
    const T timers[] = {
        {kIERA, kIMRA, kTACR, kTADR, 13, 0x20, true, 0x01},
        {kIERA, kIMRA, kTBCR, kTBDR, 8, 0x01, true, 0x01},
        {kIERB, kIMRB, kTCDCR, kTCDR, 5, 0x20, false, 0x10},
        {kIERB, kIMRB, kTCDCR, kTDDR, 4, 0x10, false, 0x01},
    };
    for (const T& t : timers) {
        wst::AtariMfp mfp;
        mfp.reset();
        mfp.write(kVR, 0x40);
        mfp.write(t.ier, t.bit);
        mfp.write(t.imr, t.bit);
        mfp.write(t.data, 1);
        mfp.write(t.ctl, t.mode);
        mfp.tick(100000);
        REQUIRE(mfp.interruptPending());
        REQUIRE(mfp.acknowledgeVector() == (0x40 | t.channel));
        REQUIRE(!mfp.interruptPending());
    }

    // IER gates pending; disabling IER clears pending; IMR masks delivery without losing pending.
    {
        wst::AtariMfp mfp; mfp.reset();
        mfp.write(kTCDR, 1); mfp.write(kTCDCR, 0x10); mfp.tick(100000);
        REQUIRE(mfp.read(kIPRB) == 0);               // IER disabled: never latched
        mfp.write(kIERB, 0x20); mfp.tick(100000);
        REQUIRE((mfp.read(kIPRB) & 0x20) != 0);
        REQUIRE(!mfp.interruptPending());            // IMR still masks
        mfp.write(kIMRB, 0x20);
        REQUIRE(mfp.interruptPending());
        mfp.write(kIERB, 0x00);                      // disable clears pending
        REQUIRE((mfp.read(kIPRB) & 0x20) == 0);
        REQUIRE(!mfp.interruptPending());
        mfp.write(kIERB, 0x20); mfp.tick(100000);
        mfp.write(kIPRB, 0xDF);                      // writing 0 clears the bit
        REQUIRE((mfp.read(kIPRB) & 0x20) == 0);
    }

    // GPIP edges via AER, DDR/GPIP read mux.
    {
        wst::AtariMfp mfp; mfp.reset();
        mfp.write(kIERB, 0x01); mfp.write(kIMRB, 0x01);
        mfp.setGPIPLine(0, true);                    // AER=0: falling edge only
        REQUIRE(!mfp.interruptPending());
        mfp.setGPIPLine(0, false);
        REQUIRE(mfp.interruptPending());
        REQUIRE(mfp.acknowledgeVector() == 0x00);
        mfp.write(kAER, 0x01);                       // rising edge
        mfp.setGPIPLine(0, true);
        REQUIRE(mfp.interruptPending());
        mfp.acknowledgeVector();
        mfp.write(0xFFFA05, 0x0F);                   // DDR: low nibble outputs
        mfp.write(0xFFFA01, 0x05);
        mfp.setGPIPLine(7, true);
        REQUIRE((mfp.read(0xFFFA01) & 0x8F) == 0x85);
    }

    // Priority + software EOI in-service blocking; auto-EOI does not block.
    {
        wst::AtariMfp mfp; mfp.reset();
        mfp.write(kVR, 0x48);                        // software EOI, vector base 0x40
        mfp.write(kIERB, 0x30); mfp.write(kIMRB, 0x30);
        mfp.write(kTCDR, 1); mfp.write(kTDDR, 1); mfp.write(kTCDCR, 0x11); mfp.tick(100000);
        REQUIRE(mfp.acknowledgeVector() == 0x45);    // timer C (ch5) beats timer D (ch4)
        REQUIRE((mfp.read(kISRB) & 0x20) != 0);
        REQUIRE(!mfp.interruptPending());            // D blocked by C in service
        mfp.write(kISRB, 0xDF);                      // software EOI of C
        REQUIRE(mfp.interruptPending());
        REQUIRE(mfp.acknowledgeVector() == 0x44);

        // A higher-priority channel preempts a lower one in service.
        mfp.write(kIERA, 0x20); mfp.write(kIMRA, 0x20);
        mfp.write(kTADR, 1); mfp.write(kTACR, 0x01); mfp.tick(100000);
        REQUIRE(mfp.interruptPending());
        REQUIRE(mfp.acknowledgeVector() == 0x4D);

        wst::AtariMfp autoEoi; autoEoi.reset();
        autoEoi.write(kVR, 0x40);
        autoEoi.write(kIERB, 0x30); autoEoi.write(kIMRB, 0x30);
        autoEoi.write(kTCDR, 1); autoEoi.write(kTDDR, 1); autoEoi.write(kTCDCR, 0x11); autoEoi.tick(100000);
        autoEoi.acknowledgeVector();
        REQUIRE(autoEoi.interruptPending());         // D still deliverable
    }

    // Timer A/B event count (mode 8) and pulse-width (mode 9) modes.
    {
        wst::AtariMfp mfp; mfp.reset();
        mfp.write(kIERA, 0x01); mfp.write(kIMRA, 0x01);
        mfp.write(kTBDR, 3); mfp.write(kTBCR, 0x08);
        mfp.tick(100000);
        REQUIRE(!mfp.interruptPending());            // event mode ignores the prescaler clock
        mfp.timerEvent(1); mfp.timerEvent(1);
        REQUIRE(!mfp.interruptPending());
        mfp.timerEvent(1);
        REQUIRE(mfp.interruptPending());
        mfp.acknowledgeVector();
        mfp.write(kTBDR, 1); mfp.write(kTBCR, 0x09); // pulse width, prescale 4, gated by TBI
        mfp.tick(100000);
        REQUIRE(!mfp.interruptPending());
        mfp.setTimerInput(1, true);
        mfp.tick(100000);
        REQUIRE(mfp.interruptPending());
    }
    return 0;
}

static int testGlueIrq() {
    wst::StMachine machine;
    machine.advanceGlueCycles(512 * 313);
    REQUIRE(machine.hblCount() == 313);
    REQUIRE(machine.vblCount() == 1);
    machine.advanceGlueCycles(512 * 313);
    REQUIRE(machine.hblCount() == 626);
    REQUIRE(machine.vblCount() == 2);

    // Latches stay asserted until the CPU acknowledges (no 64-cycle pulse).
    REQUIRE(machine.hblLatched() && machine.vblLatched());
    machine.advanceGlueCycles(512 * 10);
    REQUIRE(machine.hblLatched() && machine.vblLatched());
    machine.updateIpl();
    machine.willInterrupt(4);
    REQUIRE(!machine.vblLatched() && machine.hblLatched());
    machine.willInterrupt(2);
    REQUIRE(!machine.hblLatched());

    // DE window: lines 63..262, cycles 56..375.
    wst::StMachine de;
    de.advanceGlueCycles(512 * 10 + 100);
    REQUIRE(!de.deActive());
    de.advanceGlueCycles(512 * 53 - 100 + 56 - 1);   // line 63, cycle 55
    REQUIRE(de.glueLine() == 63 && de.glueLineCycle() == 55 && !de.deActive());
    de.advanceGlueCycles(1);
    REQUIRE(de.deActive());
    de.advanceGlueCycles(320);
    REQUIRE(!de.deActive());

    // Timer B counts DE ends: two displayed lines -> underflow with TBDR=2.
    wst::StMachine tb;
    tb.write8(kIERA, 0x01); tb.write8(kIMRA, 0x01);
    tb.write8(kTBDR, 2); tb.write8(kTBCR, 0x08);
    tb.advanceGlueCycles(512 * 63 + 376);
    REQUIRE(!tb.mfpInterruptPending());
    tb.advanceGlueCycles(512 + 24);   // Timer B sees the display stop 24 cycles after it (line 64: 376 + 24)
    REQUIRE(tb.mfpInterruptPending());
    tb.updateIpl();
    moira::u8 vec = 0;
    REQUIRE(tb.readIrqVector(6, &vec) == moira::IrqMode::USER);
    REQUIRE(vec == 8);
    REQUIRE(!tb.mfpInterruptPending());
    return 0;
}

static void put16(wst::StMachine& m, std::uint32_t a, std::uint16_t v) { m.write16(a, v); }

static int testStopWake(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    // Handlers: VBL (vec 28) writes $3000, HBL (vec 26) writes $3002; both RTE.
    m.write32(0x68, 0x2100);
    m.write32(0x70, 0x2000);
    const std::uint16_t vbl[] = {0x33FC, 0x0001, 0x0000, 0x3000, 0x4E73};
    const std::uint16_t hbl[] = {0x33FC, 0x0001, 0x0000, 0x3002, 0x4E73};
    for (unsigned i = 0; i < 5; ++i) { put16(m, 0x2000 + 2 * i, vbl[i]); put16(m, 0x2100 + 2 * i, hbl[i]); }
    put16(m, 0x1000, 0x4E72);  // STOP #$2000
    put16(m, 0x1002, 0x2000);
    put16(m, 0x1004, 0x60FA);  // BRA.S back to STOP
    put16(m, 0x1006, 0x4E71);
    m.write32(0x3000, 0);
    m.setSP(0x8000);
    m.jump(0x1000);
    m.setSR(0x2700);
    m.setIPL(0);

    m.executeInstructions(1);
    REQUIRE(m.isStopped());
    REQUIRE(m.read16(0x3002) == 0);

    // Run two PAL frames: HBL wakes the CPU every line, VBL once per frame.
    const std::uint64_t target = 2ull * 313 * 512 + 1024;
    while (m.totalCycles() < target) m.executeInstructions(1);
    REQUIRE(m.vectorCount(26) >= 620);               // ~one HBL per line
    REQUIRE(m.vectorCount(28) == 2);
    REQUIRE(m.read16(0x3000) == 1 && m.read16(0x3002) == 1);
    REQUIRE(m.vblCount() == 2);
    REQUIRE(m.hblCount() == 628);
    return 0;
}

static int testFrameGolden(const char* rom) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    const std::uint64_t frame = 313ull * 512;
    while (m.totalCycles() < 4 * frame) m.executeInstructions(1);
    // Exactly 4 frames of GLUE events from one shared cycle counter.
    REQUIRE(m.vblCount() == 4 || m.vblCount() == 5);
    REQUIRE(m.hblCount() >= 4 * 313 && m.hblCount() <= 4 * 313 + 1);
    REQUIRE(m.totalCycles() % 4 == 0);               // 4-cycle aligned ST bus
    REQUIRE(m.vectorCount(28) >= 1);                 // EmuTOS takes level-4 VBL interrupts
    REQUIRE(m.totalCycles() == 641024 && m.hblCount() == 1252 && m.vblCount() == 4);
    REQUIRE(m.vectorCount(28) == 3 && (m.getPC() & 0xFFFFFF) == 0xFC29BE);
    std::printf("golden: cycles=%llu hbl=%llu vbl=%llu vbl_irq=%llu hbl_irq=%llu pc=%06X\n",
                static_cast<unsigned long long>(m.totalCycles()),
                static_cast<unsigned long long>(m.hblCount()),
                static_cast<unsigned long long>(m.vblCount()),
                static_cast<unsigned long long>(m.vectorCount(28)),
                static_cast<unsigned long long>(m.vectorCount(26)),
                static_cast<unsigned>(m.getPC() & 0xFFFFFF));
    return 0;
}

int main(int argc, char** argv) {
    if (int rc = testMfp()) return rc;
    if (int rc = testGlueIrq()) return rc;
    if (argc > 1) {
        if (int rc = testStopWake(argv[1])) return rc;
        if (int rc = testFrameGolden(argv[1])) return rc;
    }
    std::puts("PASS phase B");
    return 0;
}
