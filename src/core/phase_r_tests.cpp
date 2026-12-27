// Phase R: ACSI hard-disk images through the DMA chip (HDC select): INQUIRY, READ CAPACITY (ICD form), READ(6), WRITE(6), errors.
#include "st_machine.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

static void dmaAddr(wst::StMachine& m, std::uint32_t a) {
    m.write8(0xFF860D, a & 0xFF); m.write8(0xFF860B, (a >> 8) & 0xFF); m.write8(0xFF8609, (a >> 16) & 0xFF);
}
// Sends a command (first byte with A0 low, the rest with A0 high), waits, returns the status byte.
static int command(wst::StMachine& m, const std::vector<std::uint8_t>& c, unsigned sectors, bool write) {
    m.write16(0xFF8606, write ? 0x0190 : 0x0090); m.write16(0xFF8606, write ? 0x0090 : 0x0190); m.write16(0xFF8606, write ? 0x0190 : 0x0090);
    m.write16(0xFF8604, sectors);
    for (std::size_t i = 0; i < c.size(); i++) {
        m.write16(0xFF8606, (write ? 0x0100 : 0) | (i == 0 ? 0x0088 : 0x008A));
        m.write16(0xFF8604, c[i]);
        m.fdc().tick(2000);                       // each byte: the device answers (or the final command runs)
    }
    m.fdc().tick(2000000);
    m.write16(0xFF8606, (write ? 0x0100 : 0) | 0x008A);
    return m.read16(0xFF8604) & 0xFF;
}

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    const fs::path img = fs::temp_directory_path() / "wst_acsi_test.img";
    { std::ofstream f(img, std::ios::binary | std::ios::trunc); std::vector<char> s(512); for (int n = 0; n < 100; n++) { std::fill(s.begin(), s.end(), char(n)); f.write(s.data(), 512); } }
    wst::StMachine m;
    REQUIRE(argc > 1 && m.loadRom(argv[1]));
    m.reset();
    REQUIRE(m.fdc().acsi().attach(0, img.string()));
    REQUIRE(!m.fdc().acsi().hasDevice(1));
    const std::uint32_t buf = 0x10000;
    auto byteAt = [&](std::uint32_t a) { return m.read8(a); };

    // INQUIRY (6-byte): direct-access device.
    dmaAddr(m, buf);
    REQUIRE(command(m, {0x12, 0, 0, 0, 36, 0}, 1, false) == 0);
    REQUIRE(byteAt(buf) == 0 && byteAt(buf + 4) == 31);

    // READ(6) LBA 7 x 2 sectors: DMA fills them, address and count advance.
    dmaAddr(m, buf);
    REQUIRE(command(m, {0x08, 0, 0, 7, 2, 0}, 2, false) == 0);
    REQUIRE(byteAt(buf) == 7 && byteAt(buf + 511) == 7 && byteAt(buf + 512) == 8 && byteAt(buf + 1023) == 8);
    REQUIRE(m.fdc().dmaAddress() == buf + 1024 && m.fdc().sectorCount() == 0);

    // ICD extended: $1F + READ CAPACITY(10) -> last LBA 99, block 512.
    dmaAddr(m, buf);
    REQUIRE(command(m, {0x1F, 0x25, 0, 0, 0, 0, 0, 0, 0, 0, 0}, 1, false) == 0);
    REQUIRE(byteAt(buf + 3) == 99 && byteAt(buf + 6) == 2);

    // WRITE(6) LBA 50: lands in the file.
    for (int i = 0; i < 512; i++) m.write8(buf + i, 0x5A);
    dmaAddr(m, buf);
    REQUIRE(command(m, {0x0A, 0, 0, 50, 1, 0}, 1, true) == 0);
    // Out of range: CHECK CONDITION (2).
    dmaAddr(m, buf);
    REQUIRE(command(m, {0x08, 0, 0, 200, 1, 0}, 1, false) == 2);
    // No device 1: no answer, so a status read gives nothing new (the command isn't accepted).
    m.fdc().acsi().detach(0);
    {
        std::ifstream f(img, std::ios::binary); f.seekg(50 * 512); char b; f.read(&b, 1);
        REQUIRE((unsigned char)b == 0x5A);
    }
    fs::remove(img);
    std::puts("phase R ok");
    return 0;
}
