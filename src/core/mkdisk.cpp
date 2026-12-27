// wst_mkdisk <folder> <out.img> [sizeMb] [--first NAME]... [--label L] [--ahdi]: hard-disk image (MBR + FAT16) from a folder.
#include "host_disk.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: wst_mkdisk <folder> <out.img> [sizeMb=32] [--first NAME]... [--label L] [--ahdi]\n"); return 2; }
    wst::HostDiskOptions o;
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--first") && i + 1 < argc) o.first.push_back(argv[++i]);
        else if (!std::strcmp(argv[i], "--ahdi")) o.ahdi = true;
        else if (!std::strcmp(argv[i], "--label") && i + 1 < argc) o.label = argv[++i];
        else o.sizeMb = unsigned(std::strtoul(argv[i], nullptr, 10));
    }
    std::vector<std::uint8_t> img; std::string err;
    if (!wst::buildHostDisk(argv[1], o, img, err)) { std::fprintf(stderr, "mkdisk: %s\n", err.c_str()); return 1; }
    std::ofstream f(argv[2], std::ios::binary);
    f.write(reinterpret_cast<const char*>(img.data()), std::streamsize(img.size()));
    if (!f) { std::fprintf(stderr, "mkdisk: cannot write %s\n", argv[2]); return 1; }
    std::printf("%s: %zu bytes\n", argv[2], img.size());
    return 0;
}
