#include "st_machine.h"
#include "host_floppy.h"

#include <cstdio>
#include <filesystem>
#include <fstream>

#define REQUIRE(condition) \
    do { if (!(condition)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

namespace fs = std::filesystem;

// TOS program: writes $57535421 to $E0000, prints "Hello WST", waits for a key, Pterm0.
static const unsigned char kProgram[] = {
    0x60,0x1A, 0,0,0,0x2E, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,
    0x23,0xFC,0x57,0x53,0x54,0x21,0x00,0x0E,0x00,0x00, 0x48,0x7A,0x00,0x16, 0x3F,0x3C,0x00,0x09, 0x4E,0x41,
    0x5C,0x8F, 0x3F,0x3C,0x00,0x01, 0x4E,0x41, 0x54,0x8F, 0x42,0x67, 0x4E,0x41,
    'H','e','l','l','o',' ','W','S','T','\r','\n',0, 0,0,0,0};

static int testNames() {
    REQUIRE(wst::mapTo83("hello.prg", {}) == "HELLO.PRG");
    REQUIRE(wst::mapTo83("My Long Program.prg", {}) == "MYLONG~1.PRG");
    REQUIRE(wst::mapTo83("MYLONGFILE.TXT", {"MYLONG~1.TXT"}) == "MYLONG~2.TXT");
    REQUIRE(wst::mapTo83("a", {"A"}) == "A~1");
    REQUIRE(wst::mapTo83("weird?.x", {}).find((char)63) == std::string::npos);
    return 0;
}

static int testImage(const fs::path& root) {
    std::vector<std::uint8_t> img; std::string err;
    wst::HostFloppyOptions opt;
    REQUIRE(wst::buildHostFloppy(root, opt, img, err));
    REQUIRE(img.size() == 737280);
    REQUIRE(img[0x0B] == 0 && img[0x0C] == 2 && img[0x15] == 0xF9 && img[0x18] == 9 && img[0x1A] == 2);
    // Root directory starts at sector 7; entries sorted by host name: HELLO.PRG, SUB (dir), and a long name.
    const std::uint8_t* root0 = &img[7 * 512];
    bool foundHello = false, foundSub = false;
    for (unsigned i = 0; i < 112; ++i) {
        const std::uint8_t* e = root0 + i * 32;
        if (!e[0]) break;
        if (std::string(reinterpret_cast<const char*>(e), 11) == "HELLO   PRG") {
            foundHello = true;
            REQUIRE((e[28] | e[29] << 8) == sizeof(kProgram));
            const unsigned cl = e[26] | e[27] << 8;
            REQUIRE(img[(14 + (cl - 2) * 2) * 512] == 0x60);
        }
        if (std::string(reinterpret_cast<const char*>(e), 11) == "SUB        " && e[11] == 0x10) foundSub = true;
    }
    REQUIRE(foundHello && foundSub);
    return 0;
}

static int boot(const char* rom, const fs::path& root, bool autoFolder, unsigned frames) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    m.reset();
    wst::HostFloppyOptions opt; std::string err; std::vector<std::uint8_t> img;
    opt.autorun = root / "HELLO.PRG";
    opt.autoFolder = autoFolder;
    REQUIRE(wst::buildHostFloppy(root, opt, img, err));
    REQUIRE(m.fdc().insertDisk(0, std::move(img)));
    while (m.vblCount() < frames && m.read32(0xE0000) != 0x57535421) m.executeInstructions(1000);
    REQUIRE(m.read32(0xE0000) == 0x57535421);        // the ST program really ran inside EmuTOS
    return 0;
}

int main(int argc, char** argv) {
    if (int rc = testNames()) return rc;
    const fs::path root = fs::temp_directory_path() / "wst_phase_i";
    fs::remove_all(root);
    fs::create_directories(root / "sub");
    { std::ofstream f(root / "HELLO.PRG", std::ios::binary); f.write(reinterpret_cast<const char*>(kProgram), sizeof(kProgram)); }
    { std::ofstream f(root / "sub" / "data.txt"); f << "hello"; }
    { std::ofstream f(root / "A Very Long Name.txt"); f << "x"; }
    if (int rc = testImage(root)) return rc;
    if (argc > 1) {
        if (int rc = boot(argv[1], root, true, 3000)) return rc;    // via \AUTO\WSTRUN.PRG
        if (int rc = boot(argv[1], root, false, 4000)) return rc;   // via EMUDESK.INF autorun
    }
    fs::remove_all(root);
    std::puts("PASS phase I");
    return 0;
}
