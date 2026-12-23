#pragma once
// Minimal PNG writer (stored deflate blocks) for frame dumps/diagnostics.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace wst {

inline std::uint32_t pngCrc(const std::uint8_t* d, std::size_t n, std::uint32_t crc = 0xFFFFFFFFu) {
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= d[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc;
}

inline bool writePng(const std::string& path, const std::uint32_t* argb, unsigned w, unsigned h, unsigned stride) {
    std::vector<std::uint8_t> raw;
    for (unsigned y = 0; y < h; ++y) {
        raw.push_back(0);
        for (unsigned x = 0; x < w; ++x) {
            const std::uint32_t p = argb[y * stride + x];
            raw.push_back(p >> 16); raw.push_back(p >> 8); raw.push_back(p);
        }
    }
    std::vector<std::uint8_t> z{0x78, 0x01};
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    for (std::size_t pos = 0; pos < raw.size(); pos += 65535) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - pos);
        z.push_back(pos + n >= raw.size());
        z.push_back(n & 0xFF); z.push_back(n >> 8); z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
        z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
    }
    for (int s = 24; s >= 0; s -= 8) z.push_back((((b << 16) | a) >> s) & 0xFF);

    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto be32 = [](std::vector<std::uint8_t>& v, std::uint32_t x) { for (int s = 24; s >= 0; s -= 8) v.push_back(x >> s); };
    auto chunk = [&](const char* type, const std::vector<std::uint8_t>& data) {
        std::vector<std::uint8_t> c; be32(c, static_cast<std::uint32_t>(data.size()));
        std::vector<std::uint8_t> td(type, type + 4); td.insert(td.end(), data.begin(), data.end());
        c.insert(c.end(), td.begin(), td.end()); be32(c, ~pngCrc(td.data(), td.size()));
        std::fwrite(c.data(), 1, c.size(), f);
    };
    const std::uint8_t sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::fwrite(sig, 1, 8, f);
    std::vector<std::uint8_t> ihdr; be32(ihdr, w); be32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", ihdr); chunk("IDAT", z); chunk("IEND", {});
    std::fclose(f);
    return true;
}

} // namespace wst
