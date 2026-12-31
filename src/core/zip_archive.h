#pragma once
// Minimal read-only ZIP support (stored and deflate entries, no encryption, no ZIP64): enough to open floppy
// images (.st/.msa/.stx) straight from a .zip. A "virtual path" names an entry: "C:\games\x.zip|DISK2.ST".
#include <cstdint>
#include <string>
#include <vector>

namespace wst {

struct ZipEntry {
    std::string name;            // path inside the archive (forward slashes)
    std::uint32_t crc = 0, csize = 0, usize = 0, offset = 0;
    std::uint16_t method = 0;    // 0 stored, 8 deflate
};

bool zipList(const std::vector<std::uint8_t>& zip, std::vector<ZipEntry>& out);
bool zipListFile(const std::string& path, std::vector<ZipEntry>& out);   // reads only the end of the file (central directory): cheap for big archives
bool zipExtract(const std::vector<std::uint8_t>& zip, const ZipEntry& e, std::vector<std::uint8_t>& out);   // checks the CRC-32
std::uint32_t zipCrc32(const std::uint8_t* d, std::size_t n);
bool inflateRaw(const std::uint8_t* in, std::size_t inSize, std::vector<std::uint8_t>& out, std::size_t expected);

bool isZipFile(const std::string& path);                         // by signature ("PK\3\4" or an empty archive's "PK\5\6")
// "archive.zip|entry" -> archive, entry (entry empty when there is no '|'); returns true when the path has the form of a ZIP (by extension or '|')
bool splitZipPath(const std::string& path, std::string& archive, std::string& entry);
// Floppy images inside an archive (.st/.msa/.stx), in natural order; names usable after the '|'.
std::vector<std::string> zipDiskNames(const std::string& archive);
// Programs inside an archive (.prg/.app/.tos/.ttp): shallowest first, then the one named like the archive, then natural order.
std::vector<std::string> zipProgramNames(const std::string& archive);
bool isProgramName(const std::string& name);
// Extracts every entry under destDir (names with "..", absolute paths or drive letters are refused). Empty err on success.
bool zipExtractAll(const std::string& archive, const std::string& destDir, std::string& err);
// Reads a file or a ZIP virtual path (an archive without '|' gives its first disk image).
bool readImageBytes(const std::string& path, std::vector<std::uint8_t>& bytes);

} // namespace wst
