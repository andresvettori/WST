// Phase Q: IDE port ($F00000, Falcon layout) on image files: IDENTIFY, CHS/LBA read and write, errors, interrupt.
#include "st_machine.h"
#include <cstdio>
#include <cstring>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

static void run(wst::StMachine& m, std::uint64_t c = 4096) { m.ide().tick(c); }

int main(int argc, char** argv) {
    namespace fs = std::filesystem;
    const fs::path img = fs::temp_directory_path() / "wst_ide_test.img";
    {   // 2016 sectors = 16 heads x 63 x 2 cylinders; sector n filled with byte n
        std::ofstream f(img, std::ios::binary | std::ios::trunc);
        std::vector<char> s(512);
        for (int n = 0; n < 2016; n++) { std::fill(s.begin(), s.end(), char(n & 0xFF)); f.write(s.data(), 512); }
    }
    wst::StMachine m;
    REQUIRE(argc > 1 && m.loadRom(argv[1]));
    m.reset();
    // No drive: the port is not there (bus error region as before), nothing changes.
    REQUIRE(!m.ide().present());
    REQUIRE(m.ide().attach(0, img.string()));
    m.reset();
    auto& ide = m.ide();
    REQUIRE(ide.present());
    REQUIRE(ide.drive(0).sectors() == 2016);

    // IDENTIFY: DRQ, 256 words, capacity in words 60-61.
    ide.write8(0xF00019, 0xA0);
    ide.write8(0xF0001D, 0xEC);
    run(m);
    REQUIRE(ide.irq());
    REQUIRE((ide.read8(0xF0001D) & 0x08) != 0);          // DRQ (the status read also clears INTRQ)
    REQUIRE(!ide.irq());
    unsigned w[256];
    for (auto& x : w) { const unsigned hi = ide.read8(0xF00000); x = hi << 8 | ide.read8(0xF00001); }
    REQUIRE(w[60] == 2016 && w[61] == 0 && w[1] * w[3] * w[6] == 2016);
    REQUIRE((ide.read8(0xF0001D) & 0x08) == 0);

    // READ SECTORS, LBA 5, two sectors.
    ide.write8(0xF00019, 0xE0);                           // LBA mode, drive 0
    ide.write8(0xF00009, 2);
    ide.write8(0xF0000D, 5); ide.write8(0xF00011, 0); ide.write8(0xF00015, 0);
    ide.write8(0xF0001D, 0x20);
    REQUIRE((ide.read8(0xF0001D) & 0x80) != 0);          // BSY until the step time passes
    run(m);
    REQUIRE((ide.read8(0xF0001D) & 0x08) != 0);
    for (int i = 0; i < 256; i++) { REQUIRE(ide.read8(0xF00000) == 5); REQUIRE(ide.read8(0xF00001) == 5); }
    run(m);                                               // second sector
    REQUIRE((ide.read8(0xF0001D) & 0x08) != 0);
    for (int i = 0; i < 256; i++) { REQUIRE(ide.read8(0xF00000) == 6); REQUIRE(ide.read8(0xF00001) == 6); }
    REQUIRE((ide.read8(0xF0001D) & 0x09) == 0);

    // CHS read: cylinder 1, head 2, sector 3 -> LBA (1*16+2)*63+2 = 1136.
    ide.write8(0xF00019, 0xA2);
    ide.write8(0xF00009, 1); ide.write8(0xF0000D, 3); ide.write8(0xF00011, 1); ide.write8(0xF00015, 0);
    ide.write8(0xF0001D, 0x20);
    run(m);
    REQUIRE(ide.read8(0xF00000) == (1136 & 0xFF));
    for (int i = 0; i < 511; i++) ide.read8(0xF00000 + (i & 1 ? 0 : 0));   // drain the rest of the sector

    // Out of range: ERR + IDNF.
    ide.write8(0xF00019, 0xE0);
    ide.write8(0xF00009, 1); ide.write8(0xF0000D, 0xF0); ide.write8(0xF00011, 0xFF); ide.write8(0xF00015, 0xFF);
    ide.write8(0xF0001D, 0x20);
    run(m);
    REQUIRE((ide.read8(0xF0001D) & 0x01) != 0 && (ide.read8(0xF00005) & 0x10) != 0);

    // Unknown command aborts.
    ide.write8(0xF0001D, 0xFF);
    REQUIRE((ide.read8(0xF0001D) & 0x01) != 0 && (ide.read8(0xF00005) & 0x04) != 0);

    // WRITE SECTORS, LBA 100: data lands in the file.
    ide.write8(0xF00009, 1); ide.write8(0xF0000D, 100); ide.write8(0xF00011, 0); ide.write8(0xF00015, 0);
    ide.write8(0xF0001D, 0x30);
    REQUIRE((ide.read8(0xF0001D) & 0x08) != 0);
    for (int i = 0; i < 256; i++) { ide.write8(0xF00000, 0xAB); ide.write8(0xF00001, 0xCD); }
    run(m);
    REQUIRE((ide.read8(0xF0001D) & 0x09) == 0);
    ide.detach(0);
    {
        std::ifstream f(img, std::ios::binary);
        f.seekg(100 * 512);
        char b[2]; f.read(b, 2);
        REQUIRE((unsigned char)b[0] == 0xAB && (unsigned char)b[1] == 0xCD);
    }
    REQUIRE(!ide.present());

    // Read-only attach: writes are refused (ABRT), the file stays as it is.
    REQUIRE(ide.attach(0, img.string(), true));
    m.reset();
    ide.write8(0xF00019, 0xE0);
    ide.write8(0xF00009, 1); ide.write8(0xF0000D, 100);
    ide.write8(0xF0001D, 0x30);
    REQUIRE((ide.read8(0xF0001D) & 0x01) != 0 && (ide.read8(0xF00005) & 0x04) != 0);
    ide.detach(0);

    // Overlay: the base image is never written; writes persist in the side file across reopen; discard forgets them.
    {
        const fs::path ovl = fs::temp_directory_path() / "wst_ide_test.hdo";
        fs::remove(ovl);
        std::uint8_t before[512]; { std::ifstream f(img, std::ios::binary); f.seekg(30 * 512); f.read((char*)before, 512); }
        REQUIRE(ide.attach(0, img.string(), false, ovl.string()));
        REQUIRE(ide.drive(0).overlay() && !ide.drive(0).writeProtected());
        m.reset();
        auto lbaCmd = [&](std::uint8_t cmd, std::uint32_t lba) {
            ide.write8(0xF00019, 0xE0); ide.write8(0xF00009, 1); ide.write8(0xF0000D, lba); ide.write8(0xF00011, lba >> 8); ide.write8(0xF00015, lba >> 16);
            ide.write8(0xF0001D, cmd);
        };
        lbaCmd(0x30, 30);
        for (int i = 0; i < 256; i++) { ide.write8(0xF00000, 0xEE); ide.write8(0xF00001, 0x77); }
        run(m);
        lbaCmd(0x20, 30); run(m);
        REQUIRE(ide.read8(0xF00000) == 0xEE && ide.read8(0xF00001) == 0x77);          // read back from the side file
        REQUIRE(ide.drive(0).overlaySectors() == 1);
        { std::ifstream f(img, std::ios::binary); f.seekg(30 * 512); std::uint8_t now[512]; f.read((char*)now, 512); REQUIRE(std::memcmp(now, before, 512) == 0); }   // base untouched
        ide.detach(0);
        REQUIRE(ide.attach(0, img.string(), false, ovl.string()));                    // reopened: the write is still there
        REQUIRE(ide.drive(0).overlaySectors() == 1);
        m.reset();
        lbaCmd(0x20, 30); run(m);
        REQUIRE(ide.read8(0xF00000) == 0xEE);
        lbaCmd(0x20, 31); run(m);
        REQUIRE(ide.read8(0xF00000) == 31);                                            // an unwritten sector comes from the base
        REQUIRE(const_cast<wst::HdImage&>(ide.drive(0)).discardOverlay());
        REQUIRE(ide.drive(0).overlaySectors() == 0);
        ide.detach(0);
        // an overlay made for another image size is refused
        { std::ofstream f(img, std::ios::binary | std::ios::app); std::vector<char> s(512, 0); f.write(s.data(), 512); }
        REQUIRE(!ide.attach(0, img.string(), false, ovl.string()));
        ide.detach(0);
        fs::remove(ovl);
    }
    fs::remove(img);
    std::puts("phase Q ok");
    return 0;
}
