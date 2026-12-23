// STE enhanced joypad ports ($FF9200-$FF9203) and analog paddles ($FF9211/13/15/17): two pads (A, B) read through a
// row-select register. Behaviour written from the documented register semantics (cross-checked against Hatari's
// joy.c description; no code copied: Hatari is GPL).
//
//  $FF9202 (write)  row select, active low: bits 0-3 pad A, bits 4-7 pad B. In each nibble the first 0 bit wins:
//                   bit0 = directions, bit1 = keypad column *,7,4,1, bit2 = 0,8,5,2, bit3 = #,9,6,3
//  $FF9202 (read)   high byte = pad B nibble << 4 | pad A nibble (active low: 1 = not pressed); low byte $FF
//  $FF9200 (read)   low byte: bit1 pad A fire (A/B/C/Option by row 0..3 of bits 0-3), bit0 pad A Pause (row 0 only);
//                   bit3 pad B fire, bit2 pad B Pause; high byte = DIP switches ($FF on a plain STE)
//  $FF9211/13 / 15/17  pad A X/Y, pad B X/Y: $24 centre, $04 / $43 at the extremes (digital pads)
#pragma once
#include <cstdint>

namespace wst {

class AtariStePads {
public:
    enum Dir : std::uint8_t { Up = 1, Down = 2, Left = 4, Right = 8 };
    enum Button : std::uint32_t {
        A = 1u << 0, B = 1u << 1, C = 1u << 2, Option = 1u << 3, Pause = 1u << 4,
        KeyStar = 1u << 5, Key7 = 1u << 6, Key4 = 1u << 7, Key1 = 1u << 8,
        Key0 = 1u << 9, Key8 = 1u << 10, Key5 = 1u << 11, Key2 = 1u << 12,
        KeyHash = 1u << 13, Key9 = 1u << 14, Key6 = 1u << 15, Key3 = 1u << 16,
    };

    void set(unsigned pad, std::uint8_t dirs, std::uint32_t buttons) { if (pad < 2) { dirs_[pad] = dirs & 15; btn_[pad] = buttons; } }

    static bool handles(std::uint32_t a) { return (a >= 0xFF9200 && a <= 0xFF9203) || (a >= 0xFF9210 && a <= 0xFF9217); }

    std::uint8_t read(std::uint32_t a) const {
        switch (a) {
        case 0xFF9200: return 0xFF;
        case 0xFF9201: return buttonsByte();
        case 0xFF9202: return std::uint8_t(nibble(1) << 4 | nibble(0));
        case 0xFF9203: return 0xFF;
        case 0xFF9211: return axis(0, Left, Right);
        case 0xFF9213: return axis(0, Up, Down);
        case 0xFF9215: return axis(1, Left, Right);
        case 0xFF9217: return axis(1, Up, Down);
        default: return 0xFF;
        }
    }
    void write(std::uint32_t a, std::uint8_t v) {
        if (a == 0xFF9202) select_ = std::uint16_t((select_ & 0x00FF) | v << 8);
        else if (a == 0xFF9203) select_ = std::uint16_t((select_ & 0xFF00) | v);
    }

private:
    // Index of the selected row of a pad (0 = directions .. 3), -1 = none.
    int row(unsigned pad) const {
        const unsigned s = (select_ >> (pad * 4)) & 15;
        for (int r = 0; r < 4; ++r) if (!(s & (1u << r))) return r;
        return -1;
    }
    std::uint8_t nibble(unsigned pad) const {          // active low
        const int r = row(pad);
        if (r < 0) return 0xF;
        const std::uint32_t b = btn_[pad];
        std::uint8_t v = 0;
        auto bit = [&](std::uint32_t m, int n) { if (b & m) v |= std::uint8_t(1u << n); };
        if (r == 0) v = dirs_[pad];
        else if (r == 1) { bit(KeyStar, 0); bit(Key7, 1); bit(Key4, 2); bit(Key1, 3); }
        else if (r == 2) { bit(Key0, 0); bit(Key8, 1); bit(Key5, 2); bit(Key2, 3); }
        else { bit(KeyHash, 0); bit(Key9, 1); bit(Key6, 2); bit(Key3, 3); }
        return std::uint8_t(~v & 0xF);
    }
    std::uint8_t buttonsByte() const {
        std::uint8_t v = 0xFF;
        for (unsigned pad = 0; pad < 2; ++pad) {
            const int r = row(pad);
            if (r < 0) continue;
            const std::uint32_t b = btn_[pad];
            const std::uint8_t fireBit = std::uint8_t(pad == 0 ? 2 : 8), pauseBit = std::uint8_t(pad == 0 ? 1 : 4);
            const std::uint32_t fire[4] = {A, B, C, Option};
            if (b & fire[r]) v &= std::uint8_t(~fireBit);
            if (r == 0 && (b & Pause)) v &= std::uint8_t(~pauseBit);
        }
        return v;
    }
    std::uint8_t axis(unsigned pad, Dir lo, Dir hi) const {
        if (dirs_[pad] & lo) return 0x04;
        if (dirs_[pad] & hi) return 0x43;
        return 0x24;
    }

    std::uint8_t dirs_[2] = {0, 0};
    std::uint32_t btn_[2] = {0, 0};
    std::uint16_t select_ = 0xFFFF;
};

} // namespace wst
