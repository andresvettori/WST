#include "atari_blitter.h"
#include <cstdlib>
#include <cstdio>

namespace wst {
long long g_wstBlitT = 0;

namespace {
constexpr std::uint8_t kBusy = 0x80, kSmudge = 0x20, kFxsr = 0x80, kNfsr = 0x40;
constexpr unsigned kAccessCycles = 4, kTurnAccesses = 64;
constexpr std::uint8_t kHog = 0x40;

std::uint16_t logicOp(int op, std::uint16_t s, std::uint16_t d) {
    switch (op) {
    case 0: return 0;
    case 1: return s & d;
    case 2: return s & ~d;
    case 3: return s;
    case 4: return ~s & d;
    case 5: return d;
    case 6: return s ^ d;
    case 7: return s | d;
    case 8: return ~s & ~d;
    case 9: return ~s ^ d;
    case 10: return ~d;
    case 11: return s | ~d;
    case 12: return ~s;
    case 13: return ~s | d;
    case 14: return ~s | ~d;
    default: return 0xFFFF;
    }
}
} // namespace

void AtariBlitter::reset() { regs_.fill(0); left_ = 0; cpuLeft_ = 0; idle_ = 0; }

std::uint8_t AtariBlitter::read(std::uint32_t a) const {
    if (a >= 0xFF8A3E) return 0xFF;
    return regs_[(a - 0xFF8A00) & 0x3F];
}

void AtariBlitter::finish() { left_ = 0; regs_[0x3C] &= ~kBusy; }

// The blitter's turn on the bus: 64 accesses (all that are left in HOG mode), then the 68000's.
unsigned AtariBlitter::turn(bool hog) {
    static const bool instant = std::getenv("WST_BLIT_INSTANT") != nullptr;   // diagnostics: the old model, whole blit at once, no time charged
    if (instant) { left_ = 0; finish(); return 0; }
    const std::uint32_t n = (hog || left_ < kTurnAccesses) ? left_ : kTurnAccesses;
    left_ -= n;
    if (!left_) finish();
    else { cpuLeft_ = kTurnAccesses; idle_ = 0; }
    static const unsigned arb = std::getenv("WST_BLIT_ARB") ? static_cast<unsigned>(std::atoi(std::getenv("WST_BLIT_ARB"))) : 4;   // bus arbitration per burst: the CPU keeps running while the bus is requested, so the net cost is ~4 cycles (verified against ASE blit timings)
    return n ? n * kAccessCycles + arb : 0;
}

unsigned AtariBlitter::cpuTime(unsigned cycles) {
    if (!left_) return 0;
    idle_ = 0;
    cpuLeft_ -= static_cast<int>(cycles / 4 ? cycles / 4 : 1);
    return cpuLeft_ <= 0 ? turn(false) : 0;
}

unsigned AtariBlitter::lineEnd() { return (left_ && ++idle_ >= 2) ? turn(false) : 0; }

unsigned AtariBlitter::checkStart(int off, BlitterBus& bus) {
    if (off == 0x3C && left_) {
        // Time of a shared blit still running: BUSY written (TAS) hands the bus back to the
        // blitter; BUSY cleared stops it; a new Y count meanwhile is a new blit.
        if ((regs_[0x3C] & kBusy) && reg16(0x38)) { left_ = 0; return blit(bus); }
        if (regs_[0x3C] & kBusy) return turn(regs_[0x3C] & kHog);
        finish();
        return 0;
    }
    if (off == 0x3C && (regs_[0x3C] & kBusy)) {
        if (reg16(0x38)) return blit(bus);
        regs_[0x3C] &= ~kBusy;
    }
    return 0;
}

unsigned AtariBlitter::write(std::uint32_t a, std::uint8_t v, BlitterBus& bus) {
    const int off = (a - 0xFF8A00) & 0x3F;
    regs_[off] = v;
    return checkStart(off, bus);
}

unsigned AtariBlitter::write16(std::uint32_t a, std::uint16_t v, BlitterBus& bus) {
    const int off = (a - 0xFF8A00) & 0x3E;
    regs_[off] = v >> 8;
    regs_[off + 1] = static_cast<std::uint8_t>(v);
    return checkStart(off, bus);
}

unsigned AtariBlitter::blit(BlitterBus& bus) {
    if (std::getenv("WST_BLITSEQ")) std::fprintf(stderr, "BS %u %u %u %u d %06X t %lld\n", reg16(0x36) ? reg16(0x36) : 65536u, reg16(0x38), regs_[0x3B] & 15, regs_[0x3A] & 3, regAddr(0x32) & 0xFFFFFE, g_wstBlitT);
    const std::int16_t srcXinc = static_cast<std::int16_t>(reg16(0x20) & ~1), srcYinc = static_cast<std::int16_t>(reg16(0x22) & ~1);
    const std::int16_t dstXinc = static_cast<std::int16_t>(reg16(0x2E) & ~1), dstYinc = static_cast<std::int16_t>(reg16(0x30) & ~1);
    std::uint32_t src = regAddr(0x24), dst = regAddr(0x32);
    const std::uint16_t em1 = reg16(0x28), em2 = reg16(0x2A), em3 = reg16(0x2C);
    const std::uint32_t xcount = reg16(0x36) ? reg16(0x36) : 65536;
    std::uint32_t ycount = reg16(0x38);
    const int hop = regs_[0x3A] & 3, op = regs_[0x3B] & 15;
    const std::uint8_t ctrl = regs_[0x3C], skewReg = regs_[0x3D];
    int line = ctrl & 15;
    const int skew = skewReg & 15;
    const bool smudge = ctrl & kSmudge, fxsr = skewReg & kFxsr, nfsr = skewReg & kNfsr;
    // Source is read only when the logic op uses it and the HOP does (Hatari's behaviour).
    const bool useSrc = !(op == 0 || op == 5 || op == 10 || op == 15) && ((hop & 2) || (hop == 1 && smudge));
    const bool useDst = !(op == 0 || op == 3 || op == 12 || op == 15);
    const bool backwards = srcXinc < 0;
    std::uint32_t accesses = 0, buffer = 0;
    std::uint16_t busWord = 0;
    auto shift = [&] { buffer = backwards ? buffer >> 16 : buffer << 16; };
    auto enter = [&](std::uint16_t w) { buffer |= backwards ? std::uint32_t(w) << 16 : w; };

    for (; ycount; --ycount) {
        bool skipFinal = false;
        if (useSrc && fxsr) {
            shift(); busWord = bus.read16(src); enter(busWord);
            src += srcXinc; ++accesses;
        }
        for (std::uint32_t x = xcount; x; --x) {
            const bool first = x == xcount, last = x == 1;
            bool fetched = false;
            if (useSrc && !skipFinal) {
                shift(); busWord = bus.read16(src); enter(busWord);
                fetched = true; ++accesses;
            }
            const std::uint16_t mask = first ? em1 : last ? em3 : em2;
            std::uint16_t d = 0;
            if (useDst || mask != 0xFFFF) { d = bus.read16(dst); busWord = d; ++accesses; }
            if (nfsr && last) { shift(); enter(busWord); }
            const std::uint16_t s = static_cast<std::uint16_t>(buffer >> skew);
            const std::uint16_t ht = reg16((smudge ? (s & 15) : line) * 2);
            std::uint16_t h;
            switch (hop) {
            case 0: h = 0xFFFF; break;
            case 1: h = ht; break;
            case 2: h = s; break;
            default: h = s & ht; break;
            }
            const std::uint16_t r = logicOp(op, h, d);
            busWord = static_cast<std::uint16_t>((r & mask) | (d & ~mask));
            bus.write16(dst, busWord);
            ++accesses;
            if (nfsr && last) { shift(); enter(busWord); }
            if (x == 2 && nfsr) skipFinal = true;
            if (fetched) src += (last || skipFinal) ? srcYinc : srcXinc;
            dst += last ? dstYinc : dstXinc;
        }
        line = (line + (dstYinc < 0 ? -1 : 1)) & 15;
    }
    setRegAddr(0x24, src & 0xFFFFFE);
    setRegAddr(0x32, dst & 0xFFFFFE);
    setReg16(0x38, 0);
    regs_[0x3C] = static_cast<std::uint8_t>((ctrl & ~15) | kBusy | line);   // BUSY until its time has passed
    left_ = accesses;
    {   // diagnostics (WST_BLITLOG): totals printed at exit
        struct Stat { unsigned long long hog = 0, shared = 0, acc = 0; bool on = std::getenv("WST_BLITLOG") != nullptr;
            ~Stat() { if (on) std::fprintf(stderr, "BLITSTAT hog=%llu shared=%llu accesses=%llu\n", hog, shared, acc); } };
        static Stat st;
        ((ctrl & kHog) ? st.hog : st.shared)++; st.acc += accesses;
    }
    if (!left_) { finish(); return 0; }
    return turn(ctrl & kHog);
}

} // namespace wst
