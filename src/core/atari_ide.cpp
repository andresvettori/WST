#include "atari_ide.h"
#include <algorithm>
#include <cstring>
#include <cctype>

namespace wst {
namespace {
enum : std::uint8_t { ST_ERR = 0x01, ST_DRQ = 0x08, ST_DSC = 0x10, ST_DRDY = 0x40, ST_BSY = 0x80,
                      ER_ABRT = 0x04, ER_IDNF = 0x10, CTL_NIEN = 0x02, CTL_SRST = 0x04 };
constexpr std::int64_t kStepCycles = 512;        // one scan line per sector step
constexpr std::uint8_t kIdleStatus = ST_DRDY | ST_DSC;

void putString(std::uint16_t* w, int words, const char* s) {
    for (int i = 0; i < words; i++) {
        const char a = *s ? *s++ : ' ';
        const char b = *s ? *s++ : ' ';
        w[i] = static_cast<std::uint16_t>((static_cast<unsigned char>(a) << 8) | static_cast<unsigned char>(b));
    }
}
}

bool AtariIde::attach(unsigned n, const std::string& path, bool readOnly, const std::string& overlayPath) {
    if (n > 1 || !(overlayPath.empty() ? drive_[n].open(path, readOnly) : drive_[n].openOverlay(path, overlayPath))) return false;
    // Geometry: largest heads x sectors (<=16 x 63) that divides the image exactly, else 16 x 63.
    const std::uint32_t blocks = drive_[n].sectors();
    std::uint32_t best = 0;
    Geometry g;
    for (int s = 63; s >= 1; s--)
        for (int h = 16; h >= 1; h--) {
            const std::uint32_t per = static_cast<std::uint32_t>(h) * s;
            if (per > best && blocks % per == 0 && blocks / per <= 65535) { best = per; g.heads = h; g.spt = s; }
        }
    const std::uint32_t c = blocks / (std::uint32_t(g.heads) * g.spt);
    g.cyl = static_cast<std::uint16_t>(std::min<std::uint32_t>(c, 65535));
    g.curHeads = g.heads; g.curSpt = g.spt;
    geo_[n] = g;
    // Byte order of the image: an Atari root sector (partition ids, or the PC 55AA mark) reads sensibly only after a pair swap on raw-drive images.
    swap_[n] = false;
    { std::uint8_t s0[512]; if (drive_[n].read(0, 1, s0)) {
        auto score = [&](bool sw) { int sc = 0; auto b = [&](int i) { return s0[sw ? (i ^ 1) : i]; };
            for (int k = 0; k < 4; ++k) { const int o = 0x1C6 + 12 * k; if ((b(o) & 1) && std::isalnum(b(o + 1)) && std::isalnum(b(o + 2)) && std::isalnum(b(o + 3))) ++sc; }
            if (b(510) == 0x55 && b(511) == 0xAA) ++sc; return sc; };
        swap_[n] = score(true) > score(false); } }
    return true;
}

void AtariIde::reset() {
    error_ = features_ = cylLo_ = cylHi_ = control_ = command_ = 0;
    count_ = sector_ = 1; sdh_ = 0xA0; status_ = kIdleStatus;
    pos_ = len_ = 0; wait_ = 0; left_ = multiple_ = 0; lba_ = 0; latch_ = 0; intrq_ = false;
    for (auto& g : geo_) { g.curHeads = g.heads; g.curSpt = g.spt; }
}

void AtariIde::setIntrq(bool on) { intrq_ = on && !(control_ & CTL_NIEN); }

bool AtariIde::address(std::uint32_t& lba) {
    if (sdh_ & 0x40) {
        lba = (std::uint32_t(sdh_ & 15) << 24) | (std::uint32_t(cylHi_) << 16) | (std::uint32_t(cylLo_) << 8) | sector_;
        return true;
    }
    const Geometry& g = geo();
    const std::uint32_t c = (std::uint32_t(cylHi_) << 8) | cylLo_, h = sdh_ & 15;
    if (sector_ == 0 || sector_ > g.curSpt || h >= g.curHeads) return false;
    lba = (c * g.curHeads + h) * g.curSpt + sector_ - 1;
    return true;
}

void AtariIde::advance(std::uint32_t lba) {
    if (sdh_ & 0x40) {
        sector_ = static_cast<std::uint8_t>(lba);
        cylLo_ = static_cast<std::uint8_t>(lba >> 8);
        cylHi_ = static_cast<std::uint8_t>(lba >> 16);
        sdh_ = static_cast<std::uint8_t>((sdh_ & 0xF0) | ((lba >> 24) & 15));
    } else {
        const Geometry& g = geo();
        const std::uint32_t s = lba % g.curSpt, t = lba / g.curSpt;
        sector_ = static_cast<std::uint8_t>(s + 1);
        sdh_ = static_cast<std::uint8_t>((sdh_ & 0xF0) | (t % g.curHeads));
        cylLo_ = static_cast<std::uint8_t>(t / g.curHeads);
        cylHi_ = static_cast<std::uint8_t>((t / g.curHeads) >> 8);
    }
}

void AtariIde::finish(std::uint8_t err) {
    error_ = err;
    status_ = static_cast<std::uint8_t>(kIdleStatus | (err ? ST_ERR : 0));
    pos_ = len_ = 0; wait_ = 0;
    setIntrq(true);
}

unsigned AtariIde::blockSize() const {
    const unsigned n = (command_ == 0xC4 || command_ == 0xC5) && multiple_ ? multiple_ : 1;
    return std::min(n, left_);
}

void AtariIde::readBlock() {
    HdImage* d = selected();
    const unsigned n = blockSize();
    if (!d || !d->read(lba_, n, buf_.data())) { finish(ER_IDNF); return; }
    if (swap_[(sdh_ >> 4) & 1]) for (unsigned i = 0; i < n * 512; i += 2) std::swap(buf_[i], buf_[i + 1]);
    lba_ += n; left_ -= n;
    advance(lba_);
    pos_ = 0; len_ = n * 512;
    status_ = kIdleStatus | ST_DRQ;
    setIntrq(true);
}

void AtariIde::identify() {
    HdImage* d = selected();
    const Geometry& g = geo();
    std::uint16_t w[256] = {};
    w[0] = 0x0040;
    w[1] = g.cyl; w[3] = g.heads; w[4] = static_cast<std::uint16_t>(512 * g.spt); w[5] = 512; w[6] = g.spt;
    putString(&w[10], 10, "WST00000");
    w[20] = 3; w[21] = kBlockMax;
    putString(&w[23], 4, "1.0");
    putString(&w[27], 20, "WST IDE DISK IMAGE");
    w[47] = 0x8000 | kBlockMax;
    w[49] = 0x0200; w[51] = 0x0200; w[53] = 1;
    w[54] = static_cast<std::uint16_t>(g.curHeads && g.curSpt ? d->sectors() / (g.curHeads * g.curSpt) : 0);
    w[55] = g.curHeads; w[56] = g.curSpt;
    const std::uint32_t cur = std::uint32_t(w[54]) * w[55] * w[56];
    w[57] = static_cast<std::uint16_t>(cur); w[58] = static_cast<std::uint16_t>(cur >> 16);
    w[59] = multiple_ ? static_cast<std::uint16_t>(0x100 | multiple_) : 0;
    w[60] = static_cast<std::uint16_t>(d->sectors()); w[61] = static_cast<std::uint16_t>(d->sectors() >> 16);
    for (int i = 0; i < 256; i++) { buf_[2 * i] = static_cast<std::uint8_t>(w[i] >> 8); buf_[2 * i + 1] = static_cast<std::uint8_t>(w[i]); }
}

void AtariIde::command(std::uint8_t cmd) {
    HdImage* d = selected();
    command_ = cmd;
    if (!d) return;                                   // no drive answers
    setIntrq(false);
    error_ = 0;
    switch (cmd) {
    case 0x20: case 0x21: case 0xC4: case 0x30: case 0x31: case 0xC5: {
        const bool wr = cmd == 0x30 || cmd == 0x31 || cmd == 0xC5;
        if ((cmd == 0xC4 || cmd == 0xC5) && !multiple_) { finish(ER_ABRT); return; }
        std::uint32_t lba;
        if (!address(lba)) { finish(ER_IDNF); return; }
        lba_ = lba;
        left_ = count_ ? count_ : 256;
        if (wr) {
            if (d->writeProtected()) { finish(ER_ABRT); return; }
            pos_ = 0; len_ = blockSize() * 512;
            status_ = kIdleStatus | ST_DRQ;           // first block's data now, no interrupt
            return;
        }
        status_ = kIdleStatus | ST_BSY;
        wait_ = kStepCycles * blockSize();
        return;
    }
    case 0x40: case 0x41: case 0x70:
    case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
    case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C: case 0x1D: case 0x1E: case 0x1F:
        status_ = kIdleStatus | ST_BSY; wait_ = kStepCycles; return;
    case 0x90: error_ = 0x01; status_ = kIdleStatus; setIntrq(true); return;
    case 0x91: { Geometry& g = geo(); g.curHeads = static_cast<std::uint16_t>((sdh_ & 15) + 1); g.curSpt = count_; finish(0); return; }
    case 0xC6:
        if (count_ > kBlockMax || (count_ & (count_ - 1))) finish(ER_ABRT); else { multiple_ = count_; finish(0); }
        return;
    case 0xEC: identify(); pos_ = 0; len_ = 512; status_ = kIdleStatus | ST_DRQ; setIntrq(true); return;
    case 0xEF: case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE5: case 0xE6: case 0xE7:
    case 0x94: case 0x95: case 0x96: case 0x97: case 0x98: case 0x99:
        finish(0); return;
    default: finish(ER_ABRT); return;
    }
}

void AtariIde::step() {
    switch (command_) {
    case 0x20: case 0x21: case 0xC4: readBlock(); break;
    case 0x30: case 0x31: case 0xC5:
        if (left_ == 0) finish(0);
        else { pos_ = 0; len_ = blockSize() * 512; status_ = kIdleStatus | ST_DRQ; setIntrq(true); }
        break;
    case 0x40: case 0x41: {
        HdImage* d = selected(); std::uint32_t lba;
        const unsigned n = count_ ? count_ : 256;
        finish(d && address(lba) && lba + n <= d->sectors() ? 0 : ER_IDNF);
        break;
    }
    default: finish(0); break;
    }
}

void AtariIde::tick(std::uint64_t cpuCycles) {
    if (wait_ <= 0) return;
    wait_ -= static_cast<std::int64_t>(cpuCycles);
    if (wait_ > 0) return;
    wait_ = 0;
    step();
}

std::uint16_t AtariIde::dataRead() {
    if (pos_ >= len_) return 0xFFFF;
    const std::uint16_t v = static_cast<std::uint16_t>(buf_[pos_] << 8 | buf_[pos_ + 1]);
    pos_ += 2;
    if (pos_ >= len_) {
        status_ &= static_cast<std::uint8_t>(~ST_DRQ);
        if ((command_ == 0x20 || command_ == 0x21 || command_ == 0xC4) && left_ > 0) {
            status_ |= ST_BSY; wait_ = kStepCycles * blockSize();
        }
    }
    return v;
}

void AtariIde::dataWrite(std::uint16_t v) {
    if (pos_ >= len_) return;
    buf_[pos_] = static_cast<std::uint8_t>(v >> 8);
    buf_[pos_ + 1] = static_cast<std::uint8_t>(v);
    pos_ += 2;
    if (pos_ < len_) return;
    HdImage* d = selected();
    const unsigned n = len_ / 512;
    status_ &= static_cast<std::uint8_t>(~ST_DRQ);
    if (d && swap_[(sdh_ >> 4) & 1]) for (unsigned i = 0; i < len_; i += 2) std::swap(buf_[i], buf_[i + 1]);
    if (!d || !d->write(lba_, n, buf_.data())) { finish(ER_IDNF); return; }
    lba_ += n; left_ -= n;
    advance(lba_);
    status_ |= ST_BSY; wait_ = kStepCycles * n;
}

std::uint8_t AtariIde::read8(std::uint32_t a) {
    HdImage* d = selected();
    const unsigned r = a & 0x3F;
    if (r < 4) {                                      // data register: even byte fetches the word, odd gives its low half
        if ((r & 1) == 0) { const std::uint16_t w = dataRead(); latch_ = static_cast<std::uint8_t>(w); return static_cast<std::uint8_t>(w >> 8); }
        return latch_;
    }
    switch (r) {
    case 0x05: return error_;
    case 0x09: return count_;
    case 0x0D: return sector_;
    case 0x11: return cylLo_;
    case 0x15: return cylHi_;
    case 0x19: return static_cast<std::uint8_t>(sdh_ | 0xA0);
    case 0x1D: if (!d) return 0; setIntrq(false); return status_;
    case 0x39: return d ? status_ : 0;
    default: return 0xFF;
    }
}

void AtariIde::write8(std::uint32_t a, std::uint8_t v) {
    const unsigned r = a & 0x3F;
    if (r < 4) {
        if ((r & 1) == 0) latch_ = v; else dataWrite(static_cast<std::uint16_t>(latch_ << 8 | v));
        return;
    }
    switch (r) {
    case 0x05: features_ = v; break;
    case 0x09: count_ = v; break;
    case 0x0D: sector_ = v; break;
    case 0x11: cylLo_ = v; break;
    case 0x15: cylHi_ = v; break;
    case 0x19: sdh_ = v; break;
    case 0x1D: command(v); break;
    case 0x39:
        if ((v & CTL_SRST) && !(control_ & CTL_SRST)) reset();
        control_ = v;
        setIntrq(intrq_);
        break;
    default: break;
    }
}

}
