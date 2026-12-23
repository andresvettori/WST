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

static std::vector<std::uint8_t> wrapPrg(const std::vector<std::uint8_t>& code) {
    std::vector<std::uint8_t> prg = {0x60, 0x1A};
    auto be32 = [&](std::uint32_t v) { for (int s = 24; s >= 0; s -= 8) prg.push_back(std::uint8_t(v >> s)); };
    be32(std::uint32_t(code.size())); be32(0); be32(0); be32(0);
    be32(0); be32(0); prg.push_back(0); prg.push_back(0);
    prg.insert(prg.end(), code.begin(), code.end());
    return prg;
}

// Overlay scenario: delete a lower file (whiteout), open a lower file for writing (copy-up).
static std::vector<std::uint8_t> buildProgram2() {
    Asm a;
    a.pea("in"); a.w({0x3F3C, 0x0041, 0x4E41, 0x5C8F});                                  // Fdelete("IN.TXT")
    a.w({0x4267}); a.pea("in"); a.w({0x3F3C, 0x003D, 0x4E41, 0x508F, 0x23C0, 0x000E, 0x0020});   // Fopen(IN.TXT) -> $E0020
    a.w({0x3F3C, 0x0002}); a.pea("keep"); a.w({0x3F3C, 0x003D, 0x4E41, 0x508F, 0x3E00});        // Fopen(KEEP.TXT, rw) -> d7
    a.pea("x"); a.w({0x2F3C, 0x0000, 0x0001, 0x3F07, 0x3F3C, 0x0040, 0x4E41, 0x4FEF, 0x000C});  // Fwrite(d7,1,"X")
    a.w({0x3F07, 0x3F3C, 0x003E, 0x4E41, 0x588F});                                       // Fclose(d7)
    a.w({0x23FC, 0x5753, 0x5423, 0x000E, 0x0024, 0x4267, 0x4E41});                        // marker, Pterm0
    a.str("in", "IN.TXT"); a.str("keep", "KEEP.TXT"); a.str("x", "X");
    return wrapPrg(a.finish());
}

static int runGuest(const char* rom, const fs::path& root, const fs::path& upper, const char* program, std::uint32_t marker, std::uint32_t markerAddr,
                    std::vector<std::uint32_t>* peek = nullptr) {
    wst::StMachine m;
    REQUIRE(m.loadRom(rom));
    wst::GemdosBridge br(m);
    REQUIRE(br.configure({{'C', root, false, upper}}).empty());
    REQUIRE(br.setAutorun(root / program).empty());
    br.attach();
    m.reset();
    for (unsigned i = 0; i < 8000 && m.read32(markerAddr) != marker; ++i) m.executeInstructions(5000);
    REQUIRE(m.read32(markerAddr) == marker);
    if (peek) { peek->push_back(m.read32(0xE0010)); peek->push_back(m.read32(0xE0020)); }
    return 0;
}

static std::string slurp(const fs::path& p) {
    std::ifstream o(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(o)), std::istreambuf_iterator<char>());
}

// Directory operations: rename a directory, create a directory and a file inside it.
static std::vector<std::uint8_t> buildProgram3() {
    Asm a;
    a.pea("sub2"); a.pea("sub"); a.w({0x4267, 0x3F3C, 0x0056, 0x4E41, 0x4FEF, 0x000C});          // Frename(0, "SUB", "SUB2")
    a.pea("newd"); a.w({0x3F3C, 0x0039, 0x4E41, 0x5C8F});                                         // Dcreate("NEWD")
    a.w({0x4267}); a.pea("nf"); a.w({0x3F3C, 0x003C, 0x4E41, 0x508F, 0x3E00});                    // Fcreate("NEWD\F.TXT") -> d7
    a.w({0x3F07, 0x3F3C, 0x003E, 0x4E41, 0x588F});                                                // Fclose(d7)
    a.w({0x23FC, 0x5753, 0x5425, 0x000E, 0x0034, 0x4267, 0x4E41});                                // marker, Pterm0
    a.str("sub", "SUB"); a.str("sub2", "SUB2"); a.str("newd", "NEWD"); a.str("nf", "NEWD\\F.TXT");
    return wrapPrg(a.finish());
}

static int testDirOps(const char* rom, const fs::path& root) {
    const auto p3 = buildProgram3();
    const fs::path work = root.parent_path() / "wst_phase_n_dirs";
    for (int mode = 0; mode < 2; ++mode) {                      // 0 = overlay, 1 = direct
        fs::remove_all(work);
        fs::create_directories(work / "sub");
        { std::ofstream f(work / "sub" / "DATA.BIN", std::ios::binary); f << "payload"; }
        { std::ofstream f(work / "T3.PRG", std::ios::binary); f.write(reinterpret_cast<const char*>(p3.data()), std::streamsize(p3.size())); }
        const fs::path upper = mode == 0 ? work.parent_path() / "wst_phase_n_dirs_upper" : fs::path();
        if (!upper.empty()) fs::remove_all(upper);
        if (int rc = runGuest(rom, work, upper, "T3.PRG", 0x57535425, 0xE0034)) return rc;
        if (mode == 0) {
            REQUIRE(fs::exists(work / "sub" / "DATA.BIN") && !fs::exists(work / "sub2"));   // the real folder is untouched
            REQUIRE(slurp(upper / "sub2" / "DATA.BIN") == "payload");                       // the renamed tree lives in the overlay
            REQUIRE(fs::is_directory(upper / "NEWD") && fs::exists(upper / "NEWD" / "F.TXT"));
            REQUIRE(slurp(upper / ".wst-whiteouts").find("sub") != std::string::npos);
            // a second session still sees SUB2 and not SUB
            wst::StMachine m; wst::GemdosBridge br(m);
            REQUIRE(br.configure({{'C', work, false, upper}}).empty());
        } else {
            REQUIRE(!fs::exists(work / "sub") && slurp(work / "sub2" / "DATA.BIN") == "payload");
            REQUIRE(fs::exists(work / "NEWD" / "F.TXT"));
        }
        fs::remove_all(upper);
    }
    fs::remove_all(work);
    return 0;
}

static int testOverlay(const char* rom, const fs::path& root) {
    const fs::path upper = root.parent_path() / "wst_phase_n_upper";
    fs::remove_all(upper);
    const auto p2 = buildProgram2();
    { std::ofstream f(root / "TEST2.PRG", std::ios::binary); f.write(reinterpret_cast<const char*>(p2.data()), std::streamsize(p2.size())); }
    { std::ofstream f(root / "KEEP.TXT", std::ios::binary); f << "ABCDEF"; }
    fs::remove(root / "OUT.TXT");

    // 1) the first program under an overlay: reads IN.TXT from the real folder, creates OUT.TXT in the overlay only.
    std::vector<std::uint32_t> peek;
    if (int rc = runGuest(rom, root, upper, "TEST.PRG", 0x57535422, 0xE0004, &peek)) return rc;
    REQUIRE(peek[0] == 0x57535444);                                    // "WSTD" read through the overlay
    REQUIRE(!fs::exists(root / "OUT.TXT"));
    REQUIRE(slurp(upper / "OUT.TXT") == "HELLO");

    // 2) delete + copy-up: the real folder is untouched.
    peek.clear();
    if (int rc = runGuest(rom, root, upper, "TEST2.PRG", 0x57535423, 0xE0024, &peek)) return rc;
    REQUIRE(peek[1] == 0xFFFFFFDF);                                    // Fopen("IN.TXT") after Fdelete: EFILNF (-33)
    REQUIRE(fs::exists(root / "IN.TXT") && slurp(root / "IN.TXT") == "WSTDATA");
    REQUIRE(slurp(root / "KEEP.TXT") == "ABCDEF");
    REQUIRE(slurp(upper / "KEEP.TXT") == "XBCDEF");                    // copied up, then modified
    REQUIRE(fs::exists(upper / ".wst-whiteouts"));

    // 3) a new session on the same overlay still sees the deletion and the modification.
    wst::StMachine m;
    wst::GemdosBridge br(m);
    REQUIRE(br.configure({{'C', root, false, upper}}).empty());
    REQUIRE(slurp(upper / ".wst-whiteouts").find("in.txt") != std::string::npos);
    fs::remove_all(upper);
    return 0;
}

static int realMain(int argc, char** argv);
int main(int argc, char** argv) { try { return realMain(argc, argv); } catch (const std::exception& e) { std::fprintf(stderr, "EXC %s\n", e.what()); return 2; } }
static int realMain(int argc, char** argv) {
    const fs::path root = fs::temp_directory_path() / "wst_phase_n";
    fs::remove_all(root);
    fs::create_directories(root / "sub");
    const auto prog = buildProgram();
    { std::ofstream f(root / "TEST.PRG", std::ios::binary); f.write(reinterpret_cast<const char*>(prog.data()), std::streamsize(prog.size())); }
    { std::ofstream f(root / "IN.TXT", std::ios::binary); f << "WSTDATA"; }
    { std::ofstream f(root / "sub" / "A Long Name.prg"); f << "x"; }
    if (int rc = testNames(root)) return rc;

    if (argc > 1) {
      {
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
      if (int rc = testOverlay(argv[1], root)) return rc;
      if (int rc = testDirOps(argv[1], root)) return rc;
    }
    fs::remove_all(root);
    std::puts("PASS phase N");
    return 0;
}
