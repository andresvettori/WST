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

    std::puts("PASS phase B");
    return 0;
}
