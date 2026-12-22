#include "st_machine.h"

#include <cstdio>
#include <filesystem>
#include <string>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

int main(int argc, char** argv) {
    wst::StMachine machine;

    for (std::size_t size : {512 * 1024u, 1024 * 1024u, 2 * 1024 * 1024u, 4 * 1024 * 1024u}) {
        machine.setRamSize(size);
        if (size < 0x400000) {
            REQUIRE(machine.read8(static_cast<moira::u32>(size - 1)) == 0);
            REQUIRE(machine.read8(static_cast<moira::u32>(size)) == 0xFF);
        } else {
            REQUIRE(machine.read8(static_cast<moira::u32>(size - 1)) == 0);
        }
    }

    machine.setRamSize(1024 * 1024);
    REQUIRE(machine.mmuLatch() == 0x05);
    machine.setRamSize(2560 * 1024);
    REQUIRE(machine.mmuLatch() == 0x09);
    machine.setRamSize(1024 * 1024);
    REQUIRE(machine.read8(0xFF8001) == 0x05);
    REQUIRE(machine.busWaitCycles(0x100000, 1) == 0);
    REQUIRE(machine.busWaitCycles(0xFF8001, 1) == 4);
    REQUIRE(machine.busWaitCycles(0x400000, 1) == -1);
    machine.write8(0xFF8001, 0x5A);
    REQUIRE(machine.read8(0xFF8001) == 0x5A);
    REQUIRE(machine.mmuBankSize(false) == 2 * 1024 * 1024);
    REQUIRE(machine.mmuBankSize(true) == 2 * 1024 * 1024);
    machine.write8(0xFF8001, 0x05);
    REQUIRE(machine.mmuBankSize(false) == 512 * 1024);
    REQUIRE(machine.mmuBankSize(true) == 512 * 1024);

    machine.setSR(0);
    bool lowMemoryFault = false;
    try {
        (void)machine.read8(0x100);
    } catch (const moira::BusError&) {
        lowMemoryFault = true;
    }
    REQUIRE(lowMemoryFault);

    bool unmappedFault = false;
    try {
        (void)machine.read8(0x400000);
    } catch (const moira::BusError&) {
        unmappedFault = true;
    }
    REQUIRE(unmappedFault);

    if (argc < 3) {
        std::puts("SKIP ROM tests: ROM paths not provided");
        return 0;
    }

    bool romTestRan = false;
    for (int i = 1; i < argc && i <= 2; ++i) {
        if (!std::filesystem::exists(argv[i])) continue;
        wst::StMachine romMachine;
        REQUIRE(romMachine.loadRom(argv[i]));
        romMachine.reset();
        REQUIRE(romMachine.busWaitCycles(
                    std::string(argv[i]).find("256k") != std::string::npos ? 0xE00000 : 0xFC0000, 1) == 0);
        REQUIRE(romMachine.read8(0x420) == 0x75);
        REQUIRE(romMachine.read8(0x424) == romMachine.mmuLatch());
        REQUIRE(romMachine.read16(0x420) == 0x7520);
        REQUIRE(romMachine.read32(0x420) == 0x752019F3);
        REQUIRE(romMachine.read8(0) == romMachine.read8(0x1000000));
        const bool ste = std::string(argv[i]).find("256k") != std::string::npos;
        REQUIRE(romMachine.read8(ste ? 0xE00000 : 0xFC0000) != 0);
        if (ste) REQUIRE(romMachine.read8(0xFC0000) == 0xFF);
        REQUIRE(romMachine.read8(0xFA0000) == 0xFF);
        romTestRan = true;
    }
    if (!romTestRan) std::puts("SKIP ROM tests: ROM files not present");
    else std::puts("PASS phase A");
    return 0;
}
