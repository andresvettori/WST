// wst_fatimg: inspect and edit FAT12/16 disk images from the command line (same engine as the tray's disk editor).
//   wst_fatimg new-floppy <img> <360|720|1440> [label]     wst_fatimg new-hdd <img> <MB> [label] [--ahdi]
//   wst_fatimg parts <img>                                  wst_fatimg ls <img> <part> [dir]
//   wst_fatimg get <img> <part> <path> <out>                wst_fatimg put <img> <part> <dir> <file> [--overwrite]
//   wst_fatimg mkdir <img> <part> <dir> <name>              wst_fatimg rm <img> <part> <path>
#include "fat_image.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

int main(int argc, char** argv) {
    using namespace wst;
    if (argc < 3) { std::fprintf(stderr, "usage: wst_fatimg <new-floppy|new-hdd|parts|ls|get|put|mkdir|rm> <image> ...\n"); return 2; }
    const std::string cmd = argv[1], img = argv[2];
    std::string err;
    bool overwrite = false, ahdi = false;
    for (int i = 3; i < argc; ++i) { if (!std::strcmp(argv[i], "--overwrite")) overwrite = true; if (!std::strcmp(argv[i], "--ahdi")) ahdi = true; }
    if (cmd == "new-floppy" && argc >= 4) {
        if (!createBlankFloppy(img, unsigned(std::strtoul(argv[3], nullptr, 10)), argc >= 5 && argv[4][0] != '-' ? argv[4] : "", overwrite, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        return 0;
    }
    if (cmd == "new-hdd" && argc >= 4) {
        if (!createBlankHdd(img, unsigned(std::strtoul(argv[3], nullptr, 10)), argc >= 5 && argv[4][0] != '-' ? argv[4] : "", ahdi, overwrite, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        return 0;
    }
    const bool writes = cmd == "put" || cmd == "mkdir" || cmd == "rm";
    FatImage fi;
    if (!fi.open(img, writes, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    if (cmd == "parts") {
        std::printf("byte-swapped: %s\n", fi.byteSwapped() ? "yes" : "no");
        for (std::size_t i = 0; i < fi.partitions().size(); ++i) {
            const auto& p = fi.partitions()[i];
            std::printf("%zu: %s start=%llu sectors=%llu FAT%d label='%s' %s\n", i, p.kind.c_str(), (unsigned long long)p.startLba, (unsigned long long)p.sectors, p.fatBits, p.label.c_str(), p.note.c_str());
        }
        return 0;
    }
    if (argc < 4) return 2;
    if (!fi.mount(std::size_t(std::strtoul(argv[3], nullptr, 10)), err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
    auto fail = [&]() { std::fprintf(stderr, "%s\n", err.c_str()); return 1; };
    if (cmd == "ls") {
        std::vector<FatEntry> v;
        if (!fi.list(argc >= 5 ? argv[4] : "", v, err)) return fail();
        for (const auto& e : v) std::printf("%-12s %s %10u  %04u-%02u-%02u\n", e.name.c_str(), e.dir ? "<DIR>" : "     ", e.size, 1980 + (e.date >> 9), (e.date >> 5) & 15, e.date & 31);
        std::printf("free %llu of %llu bytes, FAT%d, label '%s'\n", (unsigned long long)fi.freeBytes(), (unsigned long long)fi.totalBytes(), fi.fatBits(), fi.label().c_str());
        return 0;
    }
    if (cmd == "get" && argc >= 6) {
        std::vector<std::uint8_t> d;
        if (!fi.readFile(argv[4], d, err)) return fail();
        std::ofstream o(argv[5], std::ios::binary); o.write(reinterpret_cast<const char*>(d.data()), std::streamsize(d.size()));
        return o ? 0 : 1;
    }
    if (cmd == "put" && argc >= 6) {
        std::ifstream in(std::filesystem::u8path(argv[5]), std::ios::binary);
        std::vector<std::uint8_t> d((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!in && d.empty()) { std::fprintf(stderr, "cannot read %s\n", argv[5]); return 1; }
        std::string name = std::filesystem::u8path(argv[5]).filename().string();
        if (!fi.writeFile(argv[4], name, d, overwrite, err)) return fail();
        return 0;
    }
    if (cmd == "mkdir" && argc >= 6) { if (!fi.makeDir(argv[4], argv[5], err)) return fail(); return 0; }
    if (cmd == "rm" && argc >= 5) { if (!fi.remove(argv[4], err)) return fail(); return 0; }
    std::fprintf(stderr, "bad arguments\n");
    return 2;
}
