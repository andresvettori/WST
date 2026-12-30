// Text conversion between the host clipboard (UTF-8, "\n" lines) and the Atari GEM scrap (Atari ST character set, CR LF lines).
#pragma once
#include <cstdint>
#include <string>

namespace wst {

namespace cliptext_detail {
// Atari ST character set, codes 0x80..0xBF, plus a few above (0 = no mapping).
inline std::uint32_t stToUnicode(std::uint8_t c) {
    static const std::uint16_t hi[64] = {
        0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
        0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x00DF, 0x0192,
        0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
        0x00E3, 0x00F5, 0x00D8, 0x00F8, 0x0153, 0x0152, 0x00C0, 0x00C3, 0x00D5, 0x00A8, 0x00B4, 0x2020, 0x00B6, 0x00A9, 0x00AE, 0x2122};
    if (c < 0x80) return c;
    if (c < 0xC0) return hi[c - 0x80];
    switch (c) {
    case 0xDD: return 0x00A7; case 0xE6: return 0x00B5; case 0xF8: return 0x00B0; case 0xFA: return 0x00B7;
    case 0xFD: return 0x00B2; case 0xFE: return 0x00B3; case 0xFF: return 0x00AF; default: return 0;
    }
}
inline std::uint8_t unicodeToSt(std::uint32_t u) {
    if (u < 0x80) return std::uint8_t(u);
    for (unsigned c = 0x80; c < 0x100; ++c) if (stToUnicode(std::uint8_t(c)) == u) return std::uint8_t(c);
    return '?';
}
inline void putUtf8(std::string& s, std::uint32_t u) {
    if (u < 0x80) s += char(u);
    else if (u < 0x800) { s += char(0xC0 | u >> 6); s += char(0x80 | (u & 0x3F)); }
    else { s += char(0xE0 | u >> 12); s += char(0x80 | ((u >> 6) & 0x3F)); s += char(0x80 | (u & 0x3F)); }
}
}  // namespace cliptext_detail

// UTF-8 with LF or CRLF lines -> Atari text with CR LF lines. Characters the ST set lacks become '?'.
inline std::string utf8ToAtari(const std::string& in, bool crlf = true) {
    using namespace cliptext_detail;
    std::string out;
    for (std::size_t i = 0; i < in.size();) {
        const unsigned char c = static_cast<unsigned char>(in[i]);
        std::uint32_t u = c; std::size_t n = 1;
        if (c >= 0xF0 && i + 3 < in.size() + 0) { u = '?'; n = 4; }
        else if (c >= 0xE0 && i + 2 < in.size() + 0) { u = (c & 0x0F) << 12 | (static_cast<unsigned char>(in[i + 1]) & 0x3F) << 6 | (static_cast<unsigned char>(in[i + 2]) & 0x3F); n = 3; }
        else if (c >= 0xC0 && i + 1 < in.size()) { u = (c & 0x1F) << 6 | (static_cast<unsigned char>(in[i + 1]) & 0x3F); n = 2; }
        else if (c >= 0x80) { u = '?'; }
        i += n;
        if (u == '\r') continue;                       // CRLF or a lone CR: the LF below (or nothing) decides
        if (u == '\n') { out += crlf ? "\r\n" : "\n"; continue; }
        out += char(unicodeToSt(u));
    }
    return out;
}

// Atari text (CR LF, CR or LF lines) -> UTF-8 with LF lines.
inline std::string atariToUtf8(const std::string& in) {
    using namespace cliptext_detail;
    std::string out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        const std::uint8_t c = static_cast<std::uint8_t>(in[i]);
        if (c == '\r') { out += '\n'; if (i + 1 < in.size() && in[i + 1] == '\n') ++i; continue; }
        if (c == 0x1A) break;                           // CP/M style end-of-text marker some programs append
        const std::uint32_t u = stToUnicode(c);
        if (u) putUtf8(out, u); else out += '?';
    }
    return out;
}

}  // namespace wst
