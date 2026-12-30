// Text -> ST keyboard events, used to paste the host clipboard into the guest.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "clip_text.h"

namespace wst {

// US key layout: the guest keyboard table turns the scancodes back into characters.
// Returns the number of characters that have no key (non-ASCII) and were skipped.
struct KeyEv { std::uint8_t sc; bool down; };

// The guest's own keyboard tables (TOS/EmuTOS: three 128-byte tables indexed by scancode: normal, shift, caps lock), found in its ROM.
// Typing through them gives the right character whatever the ROM's country (UK, DE, FR, US...).
struct KeyLayout {
    std::uint8_t unshift[128] = {}, shift[128] = {};
    bool valid = false;
};

// Looks for the keyboard tables in a ROM image: a 128-byte block with the layout-independent keys in place (digits row 1..0, space,
// Return, Backspace, Tab, Esc) followed by the shifted table (Esc, Backspace, space, letters in capitals).
inline bool findKeyLayout(const std::uint8_t* rom, std::size_t size, KeyLayout& out) {
    for (std::size_t o = 0; o + 256 <= size; ++o) {
        const std::uint8_t* t = rom + o;
        if (t[0x01] != 0x1B || t[0x0E] != 8 || t[0x0F] != 9 || t[0x1C] != 13 || t[0x39] != ' ') continue;
        bool digits = true;
        for (int k = 0; k < 9; ++k) if (t[0x02 + k] != '1' + k) digits = false;
        if (!digits || t[0x0B] != '0') continue;
        const std::uint8_t* s = t + 128;
        if (s[0x01] != 0x1B || s[0x0E] != 8 || s[0x39] != ' ') continue;
        int caps = 0;
        for (int sc = 0x10; sc <= 0x32; ++sc) if (s[sc] >= 'A' && s[sc] <= 'Z') ++caps;
        if (caps < 24) continue;                          // the shifted table has the 26 letters in capitals
        std::memcpy(out.unshift, t, 128); std::memcpy(out.shift, s, 128);
        out.valid = true;
        return true;
    }
    return false;
}
inline unsigned textToKeys(const std::string& text, std::vector<KeyEv>& out, const KeyLayout* layout = nullptr) {
    if (layout && layout->valid) {   // character -> key found in the guest's own tables
        auto find = [&](const std::uint8_t* tab, std::uint8_t ch) -> int {
            for (int sc = 0x02; sc < 0x62; ++sc) if (tab[sc] == ch && sc != 0x0E && sc != 0x0F && sc != 0x1C && sc != 0x1D && sc != 0x2A && sc != 0x36 && sc != 0x38 && sc != 0x3A) return sc;
            return 0;
        };
        unsigned skipped = 0;
        for (std::size_t i = 0; i < text.size();) {
            const unsigned char c = static_cast<unsigned char>(text[i]);
            std::uint32_t u = c; std::size_t n = 1;
            if (c >= 0xF0) { u = 0xFFFF; n = 4; }
            else if (c >= 0xE0 && i + 2 < text.size()) { u = (c & 0x0F) << 12 | (static_cast<unsigned char>(text[i + 1]) & 0x3F) << 6 | (static_cast<unsigned char>(text[i + 2]) & 0x3F); n = 3; }
            else if (c >= 0xC0 && i + 1 < text.size()) { u = (c & 0x1F) << 6 | (static_cast<unsigned char>(text[i + 1]) & 0x3F); n = 2; }
            else if (c >= 0x80) { u = 0xFFFF; }
            i += n;
            if (u == '\r') { if (i < text.size() && text[i] == '\n') ++i; u = '\n'; }
            if (u == '\n') { out.push_back({0x1C, true}); out.push_back({0x1C, false}); continue; }
            if (u == '\t') { out.push_back({0x0F, true}); out.push_back({0x0F, false}); continue; }
            const std::uint8_t ch = u == 0xFFFF ? std::uint8_t('?') : cliptext_detail::unicodeToSt(u);
            if (u == 0xFFFF || ch < 0x20 || ch == 0x7F) { ++skipped; continue; }
            int sc = find(layout->unshift, ch); bool shifted = false;
            if (!sc) { sc = find(layout->shift, ch); shifted = sc != 0; }
            if (!sc) { ++skipped; continue; }
            if (shifted) out.push_back({0x2A, true});
            out.push_back({std::uint8_t(sc), true}); out.push_back({std::uint8_t(sc), false});
            if (shifted) out.push_back({0x2A, false});
        }
        return skipped;
    }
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
