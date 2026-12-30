// Text -> ST keyboard events, used to paste the host clipboard into the guest.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace wst {

// US key layout: the guest keyboard table turns the scancodes back into characters.
// Returns the number of characters that have no key (non-ASCII) and were skipped.
struct KeyEv { std::uint8_t sc; bool down; };
inline unsigned textToKeys(const std::string& text, std::vector<KeyEv>& out) {
    static const char* kUnshifted = "1234567890-=\0\0qwertyuiop[]\0\0asdfghjkl;'`\0\\zxcvbnm,./";   // index + 2 = scancode (0x02..0x35)
    static const char* kShifted   = "!@#$%^&*()_+\0\0QWERTYUIOP{}\0\0ASDFGHJKL:\"~\0|ZXCVBNM<>?";
    unsigned skipped = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == '\r') { if (i + 1 < text.size() && text[i + 1] == '\n') continue; }
        if (c == '\r' || c == '\n') { out.push_back({0x1C, true}); out.push_back({0x1C, false}); continue; }
        if (c == '\t') { out.push_back({0x0F, true}); out.push_back({0x0F, false}); continue; }
        if (c == ' ') { out.push_back({0x39, true}); out.push_back({0x39, false}); continue; }
        if (c < 0x20 || c >= 0x7F) { if (c >= 0x80 && (c & 0xC0) == 0x80) continue; ++skipped; continue; }   // UTF-8 continuation bytes belong to a skipped character
        std::uint8_t sc = 0; bool shift = false;
        for (unsigned k = 0; k < 52 && !sc; ++k) {
            if (kUnshifted[k] == char(c) && c != 0) sc = std::uint8_t(k + 2);
            else if (kShifted[k] == char(c) && c != 0) { sc = std::uint8_t(k + 2); shift = true; }
        }
        if (!sc) { ++skipped; continue; }
        if (shift) out.push_back({0x2A, true});
        out.push_back({sc, true}); out.push_back({sc, false});
        if (shift) out.push_back({0x2A, false});
    }
    return skipped;
}

} // namespace wst
