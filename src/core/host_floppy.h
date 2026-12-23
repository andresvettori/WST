#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace wst {

struct HostFloppyOptions {
    // Program to start automatically (host path inside `root`); empty = none.
    std::filesystem::path autorun;
    bool autoFolder = false;     // also copy autorun program into \AUTO (TOS programs run before GEM)
};

// Builds a 720K FAT12 .ST image containing the contents of `root` (recursive, 8.3-mapped names).
// Returns false and fills `error` if it does not fit or I/O fails.
bool buildHostFloppy(const std::filesystem::path& root, const HostFloppyOptions& options,
                     std::vector<std::uint8_t>& image, std::string& error);

// 8.3 name mapping used for the image (exposed for tests): upper-case, illegal chars -> '_',
// collisions resolved by ~N. `existing` holds names already used in the directory.
std::string mapTo83(const std::string& hostName, const std::vector<std::string>& existing);

} // namespace wst
