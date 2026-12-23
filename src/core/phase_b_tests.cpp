#include "st_machine.h"

#include <cstdio>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

int main() {
    wst::StMachine machine;
    machine.advanceGlueCycles(512 * 313);
    REQUIRE(machine.hblCount() == 313);
    REQUIRE(machine.vblCount() == 1);

    machine.advanceGlueCycles(512 * 313);
    REQUIRE(machine.hblCount() == 626);
    REQUIRE(machine.vblCount() == 2);

    machine.write8(0xFFFA09, 0x20);
    machine.write8(0xFFFA15, 0x20);
    machine.write8(0xFFFA1D, 0x10);
    machine.write8(0xFFFA23, 0x01);
    machine.mfpTick(100000);
    REQUIRE(machine.mfpInterruptPending());
    moira::u8 vector = 0;
    REQUIRE(machine.readIrqVector(6, &vector) == moira::IrqMode::USER);
    REQUIRE(!machine.mfpInterruptPending());
    REQUIRE(vector != 0);

    machine.write8(0xFFFA09, 0x10);
    machine.write8(0xFFFA15, 0x10);
    machine.write8(0xFFFA1D, 0x01);
    machine.write8(0xFFFA25, 0x01);
    machine.mfpTick(100000);
    REQUIRE(machine.mfpInterruptPending());
    moira::u8 timerDVector = 0;
    REQUIRE(machine.readIrqVector(6, &timerDVector) == moira::IrqMode::USER);
    REQUIRE(!machine.mfpInterruptPending());

    machine.write8(0xFFFA1D, 0x00);
    machine.write8(0xFFFA07, 0x01);
    machine.write8(0xFFFA13, 0x01);
    machine.write8(0xFFFA1B, 0x01);
    machine.write8(0xFFFA21, 0x01);
    machine.mfpTick(100000);
    REQUIRE(machine.mfpInterruptPending());
    moira::u8 timerBVector = 0;
    REQUIRE(machine.readIrqVector(6, &timerBVector) == moira::IrqMode::USER);
    REQUIRE(!machine.mfpInterruptPending());

    machine.write8(0xFFFA1B, 0x00);
    machine.write8(0xFFFA07, 0x20);
    machine.write8(0xFFFA13, 0x20);
    machine.write8(0xFFFA19, 0x01);
    machine.write8(0xFFFA1F, 0x01);
    machine.mfpTick(100000);
    REQUIRE(machine.mfpInterruptPending());
    moira::u8 timerAVector = 0;
    REQUIRE(machine.readIrqVector(6, &timerAVector) == moira::IrqMode::USER);
    REQUIRE(!machine.mfpInterruptPending());

    machine.write8(0xFFFA03, 0x00);
    machine.write8(0xFFFA09, 0x01);
    machine.write8(0xFFFA15, 0x01);
    machine.setMfpGPIP(0, true);
    REQUIRE(machine.mfpInterruptPending());
    moira::u8 gpipVector = 0;
    REQUIRE(machine.readIrqVector(6, &gpipVector) == moira::IrqMode::USER);
    REQUIRE(!machine.mfpInterruptPending());

    machine.write8(0xFFFA19, 0x00);
    machine.write8(0xFFFA1B, 0x00);
    machine.write8(0xFFFA09, 0x20);
    machine.write8(0xFFFA15, 0x20);
    machine.write8(0xFFFA1D, 0x80);
    machine.write8(0xFFFA23, 0x01);
    machine.mfpTick(100000);
    REQUIRE(!machine.mfpInterruptPending());
    machine.write8(0xFFFA1D, 0x90);
    machine.write8(0xFFFA23, 0x01);
    machine.mfpTick(100000);
    REQUIRE(machine.mfpInterruptPending());

    std::puts("PASS phase B");
    return 0;
}
