#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wst {

struct HostDiskOptions {
    unsigned sizeMb = 32;                   // whole disk, MBR included (4..2000)
    std::string label = "WST";
    bool ahdi = false;                      // Atari root sector (GEM/BGM partition) instead of a DOS MBR (MagiC and plain TOS drivers want this)
    std::vector<std::string> first;         // names (case-insensitive) stored first in every directory (physical order matters to XBoot)
};

// Builds a hard-disk image: DOS MBR + one FAT16 partition (type 04/06, starting at LBA 63) holding the contents of `root`
// (recursive, 8.3 names via mapTo83). Hidden dot-files are skipped. Returns false and fills `error` if it does not fit.
bool buildHostDisk(const std::filesystem::path& root, const HostDiskOptions& options,
                   std::vector<std::uint8_t>& image, std::string& error);

} // namespace wst
