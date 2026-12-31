// wst_fatimg: inspect and edit FAT12/16 disk images from the command line (same engine as the tray's disk editor).
//   wst_fatimg new-floppy <img> <360|720|1440> [label]     wst_fatimg new-hdd <img> <MB> [label] [--ahdi]
//   wst_fatimg parts <img>                                  wst_fatimg ls <img> <part> [dir]
//   wst_fatimg get <img> <part> <path> <out>                wst_fatimg put <img> <part> <dir> <file> [--overwrite]
//   wst_fatimg mkdir <img> <part> <dir> <name>              wst_fatimg rm <img> <part> <path>
#include "fat_image.h"
#include "image_games.h"
#include <chrono>
#include <functional>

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
    if (cmd == "games") {                                                  // games listed in the image's GAMELIST.TXT (see image_games.h)
        std::vector<ImageGame> gs;
        const auto t0 = std::chrono::steady_clock::now();
        if (!imageGames(img, gs, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        std::printf("%zu games in %.1f s\n", gs.size(), s);
        for (std::size_t i = 0; i < gs.size() && i < (argc >= 4 ? std::strtoul(argv[3], nullptr, 10) : 8); ++i) { std::printf("%s | %u:%s |", gs[i].title.c_str(), gs[i].part, gs[i].dir.c_str()); for (const auto& p : gs[i].programs) std::printf(" %s", p.c_str()); std::printf("\n"); }
        return 0;
    }
    if (cmd == "gamesizes") {                                              // how big the game folders are (do they fit a 720K floppy pack?)
        std::vector<ImageGame> gs;
        if (!imageGames(img, gs, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        FatImage fi;
        if (!fi.open(img, false, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        std::function<std::uint64_t(const std::string&)> total = [&](const std::string& d) {
            std::vector<FatEntry> v; std::string e;
            std::uint64_t s = 0;
            if (!fi.list(d, v, e)) return s;
            for (const auto& k : v) { if (k.name == "." || k.name == "..") continue; s += k.dir ? total(d + "/" + k.name) : k.size; }
            return s;
        };
        std::uint64_t lim[5] = {700u << 10, 1400u << 10, 4u << 20, 16u << 20, ~0ull};
        unsigned n[5] = {0, 0, 0, 0, 0};
        for (const auto& g : gs) {
            if (!fi.mount(g.part, err)) continue;
            const std::uint64_t s = total(g.dir);
            for (int i = 0; i < 5; ++i) if (s <= lim[i]) { ++n[i]; break; }
        }
        std::printf("%zu games: <=700K %u, <=1.4M %u, <=4M %u, <=16M %u, larger %u\n", gs.size(), n[0], n[1], n[2], n[3], n[4]);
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
