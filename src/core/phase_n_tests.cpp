// Phase N: GEMDOS bridge. Boots EmuTOS with a host folder as drive C:, autoruns a TOS program from it
// that creates / writes / reads / closes files through real GEMDOS calls, and checks both sides.
#include "gemdos_bridge.h"
#include "st_machine.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

namespace fs = std::filesystem;

// A tiny assembler: raw words plus PC-relative fixups to labels.
struct Asm {
    std::vector<std::uint8_t> b;
    struct Fix { size_t at; std::string label; };
    std::vector<Fix> fixes;
    std::map<std::string, size_t> labels;
    void w(std::initializer_list<unsigned> words) { for (unsigned v : words) { b.push_back(std::uint8_t(v >> 8)); b.push_back(std::uint8_t(v)); } }
    void pea(const std::string& label) { w({0x487A}); fixes.push_back({b.size(), label}); w({0}); }
    void str(const std::string& label, const std::string& s) {
        labels[label] = b.size();
        b.insert(b.end(), s.begin(), s.end()); b.push_back(0);
        if (b.size() & 1) b.push_back(0);
    }
    std::vector<std::uint8_t> finish() {
        for (const auto& f : fixes) {
            const int disp = int(labels.at(f.label)) - int(f.at);
            b[f.at] = std::uint8_t(disp >> 8); b[f.at + 1] = std::uint8_t(disp);
        }
        return b;
    }
};

static std::vector<std::uint8_t> buildProgram() {
    Asm a;
    // Fcreate("OUT.TXT")
    a.w({0x4267}); a.pea("out"); a.w({0x3F3C, 0x003C, 0x4E41, 0x508F, 0x3E00});            // d7 = handle
    // Fwrite(d7, 5, "HELLO")
    a.pea("data"); a.w({0x2F3C, 0x0000, 0x0005, 0x3F07, 0x3F3C, 0x0040, 0x4E41, 0x4FEF, 0x000C});
    // Fclose(d7)
    a.w({0x3F07, 0x3F3C, 0x003E, 0x4E41, 0x588F});
    // Fopen("IN.TXT", 0) ; d6 = handle
    a.w({0x4267}); a.pea("in"); a.w({0x3F3C, 0x003D, 0x4E41, 0x508F, 0x3C00});
    // Fread(d6, 7, $E0010)
    a.w({0x4879, 0x000E, 0x0010, 0x2F3C, 0x0000, 0x0007, 0x3F06, 0x3F3C, 0x003F, 0x4E41, 0x4FEF, 0x000C});
    // Fclose(d6)
    a.w({0x3F06, 0x3F3C, 0x003E, 0x4E41, 0x588F});
    // marker, Pterm0
    a.w({0x23FC, 0x5753, 0x5422, 0x000E, 0x0004, 0x4267, 0x4E41});
    a.str("out", "OUT.TXT"); a.str("data", "HELLO"); a.str("in", "IN.TXT");
    const auto code = a.finish();
    std::vector<std::uint8_t> prg = {0x60, 0x1A};
    auto be32 = [&](std::uint32_t v) { for (int s = 24; s >= 0; s -= 8) prg.push_back(std::uint8_t(v >> s)); };
    be32(std::uint32_t(code.size())); be32(0); be32(0); be32(0);     // tlen dlen blen slen
    be32(0); be32(0); prg.push_back(0); prg.push_back(0);            // res1 flags absflag -> 28 bytes
    prg.insert(prg.end(), code.begin(), code.end());
    return prg;
}

static int testNames(const fs::path& root) {
    // Bridge path mapping and drive validation.
    wst::StMachine m;
    wst::GemdosBridge br(m);
    REQUIRE(!br.configure({{'C', root, false}}).empty() == false);
    REQUIRE(!br.configure({{'A', root, false}}).empty());                 // A: reserved for floppies
    REQUIRE(!br.configure({{'C', root / "missing", false}}).empty());
    REQUIRE(!br.configure({{'C', root, false}, {'C', root, false}}).empty());
    REQUIRE(br.configure({{'D', root, false}}).empty());
    std::string st;
    REQUIRE(br.toStPath(root / "sub" / "A Long Name.prg", st));
    REQUIRE(st == "D:\\SUB\\ALONGNAM.PRG");
    REQUIRE(!br.toStPath(fs::temp_directory_path() / "elsewhere" / "x.prg", st));
    REQUIRE(wst::GemdosBridge::desktopInf("C:\\X.PRG", false).find("#Z 01 C:\\X.PRG@") != std::string::npos);
    REQUIRE(wst::GemdosBridge::desktopInf("C:\\X.TOS", true).find("#Z 02 C:\\X.TOS@") != std::string::npos);
    return 0;
}

int main(int argc, char** argv) {
    const fs::path root = fs::temp_directory_path() / "wst_phase_n";
    fs::remove_all(root);
    fs::create_directories(root / "sub");
    const auto prog = buildProgram();
    { std::ofstream f(root / "TEST.PRG", std::ios::binary); f.write(reinterpret_cast<const char*>(prog.data()), std::streamsize(prog.size())); }
    { std::ofstream f(root / "IN.TXT", std::ios::binary); f << "WSTDATA"; }
    { std::ofstream f(root / "sub" / "A Long Name.prg"); f << "x"; }
    if (int rc = testNames(root)) return rc;

    if (argc > 1) {
        wst::StMachine m;
        REQUIRE(m.loadRom(argv[1]));
        wst::GemdosBridge br(m);
        REQUIRE(br.configure({{'C', root, false}}).empty());
        REQUIRE(br.setAutorun(root / "TEST.PRG").empty());
        br.attach();
        m.reset();
        for (unsigned i = 0; i < 8000 && m.read32(0xE0004) != 0x57535422; ++i) m.executeInstructions(5000);
        REQUIRE(m.read32(0xE0004) == 0x57535422);                          // the program ran from drive C: and finished
        REQUIRE(m.read32(0xE0010) == 0x57535444);                          // "WSTD": Fopen+Fread of C:\IN.TXT
        std::ifstream o(root / "OUT.TXT", std::ios::binary);               // Fcreate+Fwrite+Fclose wrote a host file
        REQUIRE(o);
        std::string content((std::istreambuf_iterator<char>(o)), std::istreambuf_iterator<char>());
        REQUIRE(content == "HELLO");
    }
    fs::remove_all(root);
    std::puts("PASS phase N");
    return 0;
}
