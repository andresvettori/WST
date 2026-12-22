#include "st_machine.h"

#include <cstdio>
#include <cstdlib>
#include <exception>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "Usage: wst_core_smoke <rom.img> [instructions]\n");
        return 2;
    }

    try {
        wst::StMachine machine;
        if (!machine.loadRom(argv[1])) {
            std::fprintf(stderr, "Failed to load ROM: %s\n", argv[1]);
            return 1;
        }

        machine.reset();
        std::printf("Reset vector mirror byte0=$%02X\n",
                    static_cast<unsigned>(machine.read8(0)));
        machine.write8(0x200000, 0x5A);
        std::printf("Void RAM read=$%02X\n",
                    static_cast<unsigned>(machine.read8(0x200000)));
        std::printf("24-bit alias byte0=$%02X\n",
                    static_cast<unsigned>(machine.read8(0x1000000)));
        bool busErrorObserved = false;
        try {
            (void)machine.read8(0x400000);
        } catch (const moira::BusError&) {
            busErrorObserved = true;
        }
        std::printf("Unmapped bus error observed=%s\n", busErrorObserved ? "yes" : "no");

        std::uint64_t instructionLimit = 100;
        if (argc >= 3) {
            instructionLimit = std::strtoull(argv[2], nullptr, 10);
        }

        const auto initialPc = machine.getPC();
        std::uint64_t executed = 0;
        const std::uint64_t logEvery = instructionLimit > 20 ? instructionLimit / 20 : 1;
        for (; executed < instructionLimit; ++executed) {
            machine.executeInstructions(1);
            if (executed == 0 || (executed + 1) % logEvery == 0 || executed + 1 == instructionLimit) {
                const auto pc = machine.getPC();
                std::printf("step=%llu PC=$%06X opcode=$%04X\n",
                            static_cast<unsigned long long>(executed + 1),
                            static_cast<unsigned int>(pc),
                            static_cast<unsigned int>(machine.read16(pc)));
            }
        }
        std::printf("ROM loaded: %llu instructions executed\n",
                    static_cast<unsigned long long>(executed));
        std::printf("Initial PC: %08X, final PC: %08X\n",
                    static_cast<unsigned int>(initialPc),
                    static_cast<unsigned int>(machine.getPC()));
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Core smoke failed: %s\n", error.what());
        return 1;
    }
}
