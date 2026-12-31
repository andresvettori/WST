// Phase J: layered configuration profiles.
#include "config.h"
#include "st_machine.h"
#include "host_floppy.h"
#include "host_disk.h"
#include <cstring>
#include <fstream>

#include <cstdio>
#include <filesystem>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main() {
    namespace fs = std::filesystem;
    using namespace wst;
    const fs::path dir = fs::temp_directory_path() / "wst_cfg_test";
    fs::remove_all(dir);
    std::string err;

    Profile g;
    g.ramKb = 1024; g.scale = 3; g.volume = 80;
    g.drives = std::vector<DriveMap>{{'C', "D:/atari/c", false}};
    REQUIRE(saveProfileFile(dir / "config.json", g, err));

    Profile game;
    game.ramKb = 512; game.floppyA = FloppySlot{"x.st", DiskMode::ReadOnly};
    REQUIRE(saveProfileFile(dir / "kinds" / "game.json", game, err));

    const fs::path prg = "C:/games/foo.st";
    Profile one;
    one.scale = 5; one.fullscreen = true;
    REQUIRE(saveProfileFile(dir / "programs" / (programKey(prg) + ".json"), one, err));

    REQUIRE(programKind("a.MSA") == "game" && programKind("a.prg") == "gem" && programKind("a.ttp") == "tos");
    const Profile r = resolveProfile(dir, prg);
    REQUIRE(*r.ramKb == 512);            // kind overrides global
    REQUIRE(*r.scale == 5);              // program overrides global
    REQUIRE(*r.volume == 80);            // global survives
    REQUIRE(*r.fullscreen);
    REQUIRE(r.floppyA && r.floppyA->mode == DiskMode::ReadOnly);
    REQUIRE(r.drives && r.drives->size() == 1 && (*r.drives)[0].path == "D:/atari/c");

    // Folder layers: outer folder < inner folder < program; the joystick flag comes from the folder.
    Profile outer; outer.joystick = true; outer.scale = 2;
    REQUIRE(saveProfileFile(dir / "folders" / (programKey("C:/games") + ".json"), outer, err));
    Profile inner; inner.scale = 4;
    REQUIRE(saveProfileFile(dir / "folders" / (programKey("C:/games/dk") + ".json"), inner, err));
    const Profile f1 = resolveProfile(dir, "C:/games/dk/dk.prg");
    REQUIRE(f1.joystick && *f1.joystick && *f1.scale == 4);       // inner folder overrides outer
    const Profile f2 = resolveProfile(dir, "C:/games/other/o.prg");
    REQUIRE(f2.joystick && *f2.scale == 2);                       // outer folder reaches subfolders
    REQUIRE(!resolveProfile(dir, "C:/elsewhere/x.prg").joystick); // other folders unaffected
    REQUIRE(*resolveProfile(dir, prg).scale == 5);                // a program layer still wins

    // Folder fingerprint changes with content-visible edits and ignores nothing else.
    {
        const fs::path fd = dir / "fp";
        fs::create_directories(fd / "sub");
        { std::ofstream(fd / "a.prg") << "x"; }
        const std::string f0 = folderFingerprint(fd);
        REQUIRE(f0 == folderFingerprint(fd));
        { std::ofstream(fd / "sub" / "b.dat") << "y"; }
        const std::string f1 = folderFingerprint(fd);
        REQUIRE(f1 != f0);
        { std::ofstream(fd / "a.prg") << "xyz"; }
        REQUIRE(folderFingerprint(fd) != f1);
    }
    const Profile other = resolveProfile(dir, "C:/other/bar.prg");
    REQUIRE(*other.ramKb == 1024 && *other.scale == 3 && !other.fullscreen);

    // Round trip and robustness.
    Profile rt = profileFromJson(profileToJson(r), err);
    REQUIRE(err.empty() && *rt.ramKb == 512 && rt.drives->size() == 1);
    profileFromJson("{not json", err);
    REQUIRE(!err.empty());
    err.clear();
    const Profile clamp = profileFromJson(R"({"video":{"scale":99},"audio":{"volume":500},"storage":{"floppyA":"a.st"}})", err);
    REQUIRE(*clamp.scale == 8 && *clamp.volume == 100 && clamp.floppyA->mode == DiskMode::Overlay);
    {   // hard-disk images: round trip, defaults (read-only), clamps, bad entries dropped, a layer replaces the list
        const Profile hd = profileFromJson(R"({"storage":{"hardDisks":[{"bus":"ACSI","unit":0,"path":"a.img"},{"bus":"ide","unit":5,"path":"b.img","mode":"direct"},{"bus":"scsi","path":"c.img"},{"bus":"ide","path":""}]}})", err);
        REQUIRE(err.empty() && hd.hardDisks && hd.hardDisks->size() == 2);
        REQUIRE((*hd.hardDisks)[0].bus == "acsi" && (*hd.hardDisks)[0].mode == DiskMode::Overlay);
        REQUIRE((*hd.hardDisks)[1].bus == "ide" && (*hd.hardDisks)[1].unit == 1 && (*hd.hardDisks)[1].mode == DiskMode::Direct);
        const Profile hd2 = profileFromJson(profileToJson(hd), err);
        REQUIRE(hd2.hardDisks && hd2.hardDisks->size() == 2 && (*hd2.hardDisks)[1].path == "b.img" && (*hd2.hardDisks)[1].mode == DiskMode::Direct);
        Profile over; over.hardDisks = std::vector<HardDisk>{};
        REQUIRE(merge(hd, over).hardDisks->empty());
    }
    {   // named profile folders
        const fs::path cfg = dir / "namedcfg";
        fs::create_directories(cfg / "profiles" / "Games");
        fs::create_directories(cfg / "profiles" / "alpha");
        fs::create_directories(cfg / "profiles" / "empty");
        { std::ofstream(cfg / "profiles" / "Games" / "profile.json") << R"({"machine":{"rom":"tos.img"},"storage":{"hardDisks":[{"bus":"acsi","unit":0,"path":"disk.img"}]}})"; }
        { std::ofstream(cfg / "profiles" / "alpha" / "profile.json") << "{}"; }
        const auto names = listProfiles(cfg);
        REQUIRE(names.size() == 2 && names[0] == "alpha" && names[1] == "Games");
        Profile p; std::string e; fs::path folder;
        REQUIRE(loadNamedProfile(cfg, "Games", p, e, &folder) && e.empty());
        REQUIRE(fs::path(folder) == cfg / "profiles" / "Games");
        REQUIRE(p.rom && fs::path(*p.rom).filename() == "tos.img" && fs::path(*p.rom).is_absolute() == cfg.is_absolute());
        REQUIRE(p.hardDisks && fs::path((*p.hardDisks)[0].path).parent_path() == cfg / "profiles" / "Games");
        Profile q; std::string e2;
        REQUIRE(!loadNamedProfile(cfg, "missing", q, e2) && !e2.empty());
        REQUIRE(!loadNamedProfile(cfg, "..", q, e2));
        REQUIRE(!loadNamedProfile(cfg, "a/b", q, e2));
    }
    {   // hard-disk image builder (MBR + FAT16)
        const fs::path src = dir / "disksrc";
        fs::create_directories(src / "AUTO");
        { std::ofstream(src / "AUTO" / "B.PRG", std::ios::binary) << "bbbb"; }
        { std::ofstream(src / "AUTO" / "A.PRG", std::ios::binary) << std::string(3000, 'a'); }
        { std::ofstream(src / "top.txt", std::ios::binary) << "hello"; }
        HostDiskOptions o; o.sizeMb = 8; o.first = {"b.prg"};
        std::vector<std::uint8_t> img; std::string e;
        REQUIRE(buildHostDisk(src, o, img, e) && img.size() == 8u * 1024 * 1024);
        REQUIRE(img[0x1FE] == 0x55 && img[0x1FF] == 0xAA && img[0x1BE] == 0x80 && img[0x1BE + 4] == 0x04);
        const std::uint8_t* p = &img[63 * 512];
        REQUIRE(p[0x0B] == 0 && p[0x0C] == 2 && std::memcmp(p + 0x36, "FAT16   ", 8) == 0);
        const unsigned spc = p[0x0D], rsv = p[0x0E] | (p[0x0F] << 8), fatSec = p[0x16] | (p[0x17] << 8);
        const unsigned rootEnt = p[0x11] | (p[0x12] << 8);
        const std::uint8_t* root = p + (rsv + 2 * fatSec) * 512;
        const unsigned dataStart = rsv + 2 * fatSec + rootEnt * 32 / 512;
        auto name = [](const std::uint8_t* d) { return std::string(reinterpret_cast<const char*>(d), 11); };
        REQUIRE(name(root) == "AUTO       " && name(root + 32) == "TOP     TXT");
        const unsigned autoCl = root[26] | (root[27] << 8);
        const std::uint8_t* ad = p + (dataStart + (autoCl - 2) * spc) * 512;
        REQUIRE(name(ad) == ".          " && name(ad + 32).substr(0, 2) == ".." && (ad[32 + 26] | (ad[32 + 27] << 8)) == 0);
        REQUIRE(name(ad + 64) == "B       PRG" && name(ad + 96) == "A       PRG");   // --first order, then the rest
        REQUIRE((ad[96 + 28] | (ad[96 + 29] << 8)) == 3000);
        std::vector<std::uint8_t> big; HostDiskOptions o2; o2.sizeMb = 4;
        { std::ofstream f(src / "big.bin", std::ios::binary); f << std::string(5 * 1024 * 1024, 'x'); }
        REQUIRE(!buildHostDisk(src, o2, big, e) && !e.empty());   // does not fit
    }
    {   // video.monitor
        std::string err;
        const Profile c = profileFromJson(R"({"video":{"monitor":"Mono"}})", err);
        REQUIRE(err.empty() && c.monitor && *c.monitor == "mono");
        REQUIRE(*profileFromJson(profileToJson(c), err).monitor == "mono");
        profileFromJson(R"({"video":{"monitor":"green"}})", err);
        REQUIRE(!err.empty());
    }
    {   // TT-RAM: config + 32-bit bus only with a 68020+
        std::string err;
        const Profile c = profileFromJson(R"({"machine":{"cpu":"68030","ttRamKb":4096}})", err);
        REQUIRE(err.empty() && c.ttRamKb && *c.ttRamKb == 4096);
        StMachine m; m.setRamSize(1024 * 1024); m.setCpu(moira::CPUModel::M68EC030); m.setTtRam(4096 * 1024);
        m.write32(0x01000010, 0xCAFEBABE);
        REQUIRE(m.read32(0x01000010) == 0xCAFEBABE && m.read32(0x1010) != 0xCAFEBABE);
        StMachine s; s.setRamSize(1024 * 1024); s.setTtRam(1024 * 1024);   // 68000: 24-bit decoding, no TT-RAM visible
        s.write32(0x01001010, 0x11223344);
        REQUIRE(s.read32(0x1010) == 0x11223344);
    }
    {   // machine.cpu / machine.cpuMHz
        std::string err;
        { std::string e2; const Profile k = profileFromJson(R"({"machine":{"cpuCaches":false}})", e2); REQUIRE(e2.empty() && k.cpuCaches && !*k.cpuCaches); }
        { std::string e2; const Profile k = profileFromJson(R"({"machine":{"fpu":"68881"}})", e2); REQUIRE(e2.empty() && k.fpu && *k.fpu == "68881"); }
        { std::string e2; const Profile k = profileFromJson(R"({"machine":{"fpu":true}})", e2); REQUIRE(k.fpu && *k.fpu == "68882"); }
        { std::string e2; const Profile k = profileFromJson(R"({"machine":{"fpu":false}})", e2); REQUIRE(k.fpu && *k.fpu == "none"); }
        { std::string e2; const Profile k = profileFromJson(R"({"machine":{"fpu":"bogus"}})", e2); REQUIRE(!k.fpu); }
        { std::string e2; Profile k; k.fpu = "68882"; const Profile r = profileFromJson(profileToJson(k), e2); REQUIRE(r.fpu && *r.fpu == "68882"); }
        const Profile c = profileFromJson(R"({"machine":{"cpu":"68030","cpuMHz":16}})", err);
        REQUIRE(err.empty() && c.cpu && *c.cpu == "68030" && c.cpuMhz && *c.cpuMhz == 16);
        const Profile c2 = profileFromJson(profileToJson(c), err);
        REQUIRE(c2.cpu && *c2.cpu == "68030" && c2.cpuMhz && *c2.cpuMhz == 16);
        const Profile num = profileFromJson(R"({"machine":{"cpu":68020,"cpuMHz":1}})", err);
        REQUIRE(num.cpu && *num.cpu == "68020" && *num.cpuMhz == 8);   // MHz clamped to 8..128
        std::string e2;
        profileFromJson(R"({"machine":{"cpu":"z80"}})", e2);
        REQUIRE(!e2.empty());
        Profile over; over.cpuMhz = 32;
        REQUIRE(*merge(c, over).cpuMhz == 32 && *merge(c, over).cpu == "68030");
    }
    fs::remove_all(dir);
    std::puts("PASS phase J");
    return 0;
}
