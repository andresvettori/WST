#include "atari_scc.h"

namespace wst {

namespace {
constexpr std::uint8_t kRxChar = 0x01, kZero = 0x02, kTxEmpty = 0x04, kDcd = 0x08, kSync = 0x10, kCts = 0x20, kUnder = 0x40, kBreak = 0x80;
constexpr double kPclk = 8000000.0, kRtxc = 3672000.0;
}

void AtariScc::reset() {
    for (unsigned c = 0; c < 2; ++c) { ch_[c] = Chan{}; ch_[c].wr.fill(0); }
    ch_[0].wr[9] = 0xC0;
    for (unsigned c = 0; c < 2; ++c) resetChannel(c, true);
    rr3_ = 0; ius_ = 0; active_ = 0; irq_ = false;
}

void AtariScc::resetChannel(unsigned c, bool hw) {
    Chan& h = ch_[c];
    h.wr[0] = 0; active_ = 0;
    h.wr[1] &= 0x24; h.wr[3] &= 0xFE; h.wr[4] |= 0x04; h.wr[5] &= 0x61; h.wr[15] = 0xF8; h.wr7p = 0x20;
    if (hw) { ch_[0].wr[9] = static_cast<std::uint8_t>((ch_[0].wr[9] & 0x03) | 0xC0); ius_ = 0; h.wr[10] = 0; h.wr[11] = 0x08; h.wr[14] = static_cast<std::uint8_t>((h.wr[14] & 0xC0) | 0x30); }
    else { ch_[0].wr[9] &= 0xDF; h.wr[10] &= 0x60; h.wr[14] = static_cast<std::uint8_t>((h.wr[14] & 0xC3) | 0x20); }
    h.rr1 = 0x07; h.tdrFull = h.tsrFull = h.txWritten = false; h.txLeft = 0; h.zeroCount = false; h.rr0Latched = false; h.breakAbort = false;
    h.rx.clear();
    h.brgLeft = (h.wr[14] & 1) ? brgPeriod(c) : 0;
    updateIp(c);
    updateIrq();
}

std::int64_t AtariScc::brgPeriod(unsigned c) const {   // cycles between two zero counts of the BRG
    const Chan& h = ch_[c];
    const unsigned tc = h.wr[12] | (h.wr[13] << 8);
    const double clk = (h.wr[14] & 2) ? kPclk : kRtxc;
    const double p = (tc + 2.0) * kCpuHz / clk;
    return p < 1 ? 1 : static_cast<std::int64_t>(p);
}

std::int64_t AtariScc::byteCycles(unsigned c) const {   // cycles to shift one character out
    const Chan& h = ch_[c];
    static const unsigned mult[4] = {1, 16, 32, 64};
    const unsigned m = mult[(h.wr[4] >> 6) & 3];
    const unsigned src = (h.wr[11] >> 3) & 3;
    double baud = 0;
    if (src == 2 && (h.wr[14] & 1)) { const unsigned tc = h.wr[12] | (h.wr[13] << 8); baud = ((h.wr[14] & 2) ? kPclk : kRtxc) / (2.0 * (tc + 2.0)) / m; }
    else if (src == 0) baud = kRtxc / m;
    if (baud < 50) return 2000;                      // no usable clock: complete soon
    const unsigned stop = ((h.wr[4] >> 2) & 3) == 3 ? 2 : 1;
    const double bits = 1 + (((h.wr[5] >> 5) & 3) + 5) + ((h.wr[4] & 1) ? 1 : 0) + stop;
    return static_cast<std::int64_t>(bits * kCpuHz / baud);
}

std::uint8_t AtariScc::rr0(unsigned c) {
    Chan& h = ch_[c];
    std::uint8_t live = kUnder;                      // transmitter idle in async mode
    if (!h.tdrFull) live |= kTxEmpty;
    if (!h.rx.empty()) live |= kRxChar;
    std::uint8_t v = static_cast<std::uint8_t>(live & (kRxChar | kTxEmpty | kUnder));
    if (h.zeroCount) v |= kZero;
    if (h.breakAbort) v |= kBreak;
    return v;                                        // DCD, CTS, SYNC: nothing wired
}

void AtariScc::updateIp(unsigned c) {
    Chan& h = ch_[c];
    const unsigned rxBit = c ? 2 : 5, txBit = c ? 1 : 4;
    const unsigned mode = (h.wr[1] >> 3) & 3;
    const bool rxIp = (mode == 1 || mode == 2) && !h.rx.empty();
    const bool txIp = !h.tdrFull && (h.wr[1] & 2) && h.txWritten;
    rr3_ = static_cast<std::uint8_t>((rr3_ & ~(1u << rxBit)) | (rxIp ? 1u << rxBit : 0));
    rr3_ = static_cast<std::uint8_t>((rr3_ & ~(1u << txBit)) | (txIp ? 1u << txBit : 0));
}

void AtariScc::setExt(unsigned c) { rr3_ |= static_cast<std::uint8_t>(c ? 1 : 8); }

void AtariScc::updateIrq() {
    bool on = false;
    if (ch_[0].wr[9] & 0x08) {
        for (int i = 5; i >= 0; --i) {
            if (ius_ & (1u << i)) break;
            if (rr3_ & (1u << i)) { on = true; break; }
        }
    }
    irq_ = on;
}

int AtariScc::statusCode() const {
    const Chan& a = ch_[0]; const Chan& b = ch_[1];
    if (rr3_ & 0x20) return !a.rx.empty() ? 6 : 7;
    if (rr3_ & 0x10) return 4;
    if (rr3_ & 0x08) return 5;
    if (rr3_ & 0x04) return !b.rx.empty() ? 2 : 3;
    if (rr3_ & 0x02) return 0;
    if (rr3_ & 0x01) return 1;
    return 3;                                        // none pending: channel B special receive condition
}

std::uint8_t AtariScc::vector(bool withStatus) const {
    std::uint8_t v = ch_[0].wr[2];
    if (!withStatus) return v;
    unsigned s = static_cast<unsigned>(statusCode());
    if (ch_[0].wr[9] & 0x10) { s = ((s & 1) << 2) | (s & 2) | ((s & 4) >> 2); v = static_cast<std::uint8_t>((v & 0x8F) | (s << 4)); }
    else v = static_cast<std::uint8_t>((v & 0xF1) | (s << 1));
    return v;
}

int AtariScc::acknowledge() {
    for (int i = 5; i >= 0; --i) if (rr3_ & (1u << i)) { ius_ |= static_cast<std::uint8_t>(1u << i); break; }
    const std::uint8_t v = vector((ch_[0].wr[9] & 1) != 0);
    updateIrq();
    return (ch_[0].wr[9] & 2) ? -1 : v;
}

std::uint8_t AtariScc::readData(unsigned c) {
    Chan& h = ch_[c];
    std::uint8_t v = 0;
    if (!h.rx.empty()) { v = h.rx.front(); h.rx.pop_front(); }
    updateIp(c); updateIrq();
    return v;
}

void AtariScc::writeData(unsigned c, std::uint8_t v) {
    Chan& h = ch_[c];
    h.tdr = v;
    h.txWritten = true;
    if (!(h.wr[5] & 8) || !h.tsrFull) {              // transmitter off, or the shift register is free: loaded at once
        h.tsr = v; h.tdrFull = false;
        if (h.wr[5] & 8) { h.tsrFull = true; h.txLeft = byteCycles(c); h.rr1 &= static_cast<std::uint8_t>(~1); }
    } else h.tdrFull = true;
    updateIp(c); updateIrq();
}

void AtariScc::txDone(unsigned c) {
    Chan& h = ch_[c];
    if (onTransmit) onTransmit(c, h.tsr);
    if (h.tdrFull) { h.tsr = h.tdr; h.tdrFull = false; h.txLeft = byteCycles(c); }
    else { h.tsrFull = false; h.rr1 |= 1; h.txLeft = 0; }
    updateIp(c); updateIrq();
}

void AtariScc::receive(unsigned c, std::uint8_t byte) {
    if (c > 1) return;
    Chan& h = ch_[c];
    if (!(h.wr[3] & 1)) return;                      // receiver disabled
    if (h.rx.size() < 3) h.rx.push_back(byte);
    updateIp(c); updateIrq();
}

void AtariScc::tick(std::uint64_t cycles) {
    const std::int64_t n = static_cast<std::int64_t>(cycles);
    for (unsigned c = 0; c < 2; ++c) {
        Chan& h = ch_[c];
        if (h.txLeft > 0) { h.txLeft -= n; if (h.txLeft <= 0) txDone(c); }
        if (h.wr[14] & 1) {
            if (h.brgLeft <= 0) h.brgLeft = brgPeriod(c);
            h.brgLeft -= n;
            if (h.brgLeft <= 0) {
                h.brgLeft += brgPeriod(c);
                if (h.brgLeft <= 0) h.brgLeft = brgPeriod(c);
                if (h.wr[15] & 2) { h.zeroCount = true; setExt(c); updateIrq(); }   // zero count: ext/status event (latched until reset)
            }
        }
    }
}

std::uint8_t AtariScc::readReg(unsigned c, unsigned r) {
    Chan& h = ch_[c];
    switch (r) {
    case 0: case 4: return rr0(c);
    case 1: case 5: return h.rr1;
    case 2: {
        const bool soft = (ch_[0].wr[9] & 0x20) != 0;
        const std::uint8_t v = c ? vector(true) : vector(false);
        if (soft) acknowledge();
        return v;
    }
    case 3: return c ? 0 : rr3_;
    case 6: case 7: return (ch_[0].wr[15] & 4) ? 0 : (r == 6 ? vector(false) : rr3_);
    case 8: return readData(c);
    case 10: case 14: return 0;
    case 12: return h.wr[12];
    case 13: case 9: return h.wr[13];
    case 15: case 11: return h.wr[15] & 0xFA;
    default: return 0;
    }
}

void AtariScc::command(unsigned c, std::uint8_t v) {
    Chan& h = ch_[c];
    switch ((v >> 3) & 7) {
    case 2:                                          // reset external/status interrupts: unlatch RR0
        rr3_ &= static_cast<std::uint8_t>(~(c ? 1 : 8));
        h.zeroCount = false; h.breakAbort = false;
        updateIrq();
        break;
    case 5:                                          // reset Tx interrupt pending
        h.txWritten = false;
        rr3_ &= static_cast<std::uint8_t>(~(c ? 2 : 0x10));
        updateIrq();
        break;
    case 6:                                          // error reset
        h.rr1 &= static_cast<std::uint8_t>(~0x70);
        break;
    case 7:                                          // reset highest IUS
        for (int i = 5; i >= 0; --i) if (ius_ & (1u << i)) { ius_ &= static_cast<std::uint8_t>(~(1u << i)); break; }
        updateIrq();
        break;
    default: break;                                  // null, point high (done by the caller), send abort, int on next Rx
    }
}

void AtariScc::writeReg(unsigned c, unsigned r, std::uint8_t v) {
    Chan& h = ch_[c];
    if (r == 7 && (h.wr[15] & 1)) h.wr7p = v; else h.wr[r] = v;
    switch (r) {
    case 1: updateIp(c); updateIrq(); break;
    case 2: ch_[0].wr[2] = v; break;
    case 5: if ((v & 8) && h.tsrFull && h.txLeft <= 0) h.txLeft = byteCycles(c); break;
    case 8: writeData(c, v); break;
    case 9:
        ch_[0].wr[9] = v;
        if (!(v & 8)) ius_ = 0;
        switch ((v >> 6) & 3) { case 1: resetChannel(1, false); break; case 2: resetChannel(0, false); break; case 3: reset(); ch_[0].wr[9] = static_cast<std::uint8_t>(v & 0x3F); break; default: break; }
        updateIrq();
        break;
    case 12: case 13: case 14:
        if (h.wr[14] & 1) { if (h.brgLeft <= 0 || r != 14) h.brgLeft = brgPeriod(c); } else h.brgLeft = 0;
        break;
    case 15:
        if (!(v & 2)) h.zeroCount = false;
        updateIp(c); updateIrq();
        break;
    default: break;
    }
}

std::uint8_t AtariScc::read(std::uint32_t a) {
    if (!(a & 1)) return 0xFF;
    const unsigned c = (a >> 2) & 1;
    const std::uint8_t v = (a & 2) ? readData(c) : readReg(c, active_);
    active_ = 0;
    return v;
}

void AtariScc::write(std::uint32_t a, std::uint8_t v) {
    if (!(a & 1)) return;
    const unsigned c = (a >> 2) & 1;
    if (a & 2) { writeData(c, v); active_ = 0; return; }
    if (active_ == 0) {                              // WR0: register pointer (+ point high) and command
        command(c, v);
        active_ = v & 7;
        if (((v >> 3) & 7) == 1) active_ |= 8;
        return;
    }
    const unsigned r = active_;
    active_ = 0;
    writeReg(c, r, v);
}

} // namespace wst
