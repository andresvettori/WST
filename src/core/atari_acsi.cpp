#include <cstdio>
#include <cstdlib>
#include "atari_acsi.h"
#include <algorithm>
#include <cstring>

namespace wst {
namespace {
constexpr std::uint8_t GOOD = 0, CHECK = 2, ICD_EXT = 0x1F;
constexpr std::int64_t kCommandCycles = 1000, kByteCycles = 2;
struct ErrInfo { std::uint8_t code, key; };
constexpr ErrInfo kErr[] = { {0x00, 0}, {0x21, 5}, {0x11, 3}, {0x03, 3}, {0x20, 5}, {0x25, 5}, {0x27, 7} };
std::uint32_t be32(const std::uint8_t* p) { return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3]; }
int scsiLength(std::uint8_t op) { switch (op >> 5) { case 1: case 2: return 10; case 5: return 12; default: return 6; } }
}

const std::uint8_t* AtariAcsi::scsi(std::uint8_t& op) const {
    if ((bytes_[0] & 0x1F) == ICD_EXT) { op = bytes_[1]; return bytes_ + 1; }
    op = bytes_[0] & 0x1F;
    return bytes_;
}

std::uint32_t AtariAcsi::transferBytes() const {
    std::uint8_t op; const std::uint8_t* c = scsi(op);
    switch (op) {
    case 0x08: case 0x0A: return (c[4] ? c[4] : 256) * 512u;
    case 0x28: case 0x2A: return ((c[7] << 8) | c[8]) * 512u;
    default: return 64;
    }
}

void AtariAcsi::commandByte(std::uint8_t byte, bool first) {
    irq_ = false;
    // Some loaders (PPERA) rewrite the A0-low mode for the second byte: mid-command, that is a continuation.
    if (first && dev_ >= 0 && !busy_ && count_ > 0 && length_ && count_ < length_) first = false;
    if (first) {
        const int dev = byte >> 5;
        dev_ = -1; busy_ = 0;
        if (!disk_[dev].present()) return;                  // nobody there: no answer
        dev_ = dev; count_ = 0;
        length_ = (byte & 0x1F) == ICD_EXT ? 0 : 6;
    } else if (dev_ < 0 || busy_ || count_ >= int(sizeof(bytes_)) || (length_ && count_ >= length_)) {
        return;
    }
    bytes_[count_++] = byte;
    if (length_ == 0 && count_ == 2) length_ = 1 + scsiLength(byte);
    if (length_ == 0 || count_ < length_) { irq_ = true; return; }   // ready for the next byte
    busy_ = kCommandCycles + std::int64_t(transferBytes()) * kByteCycles;
}

void AtariAcsi::reply(const std::uint8_t* data, unsigned len, unsigned allowed) {
    if (dma_) dma_->toRam(data, std::min(len, allowed));
}

std::uint8_t AtariAcsi::readSectors(std::uint32_t lba, std::uint32_t n) {
    HdImage& d = disk_[dev_];
    if (lba + n > d.sectors() || lba + n < lba) return fail(E_ADDRESS);
    for (std::uint32_t i = 0; i < n; i++) {
        if (!d.read(lba + i, 1, buffer_)) return fail(E_READ);
        if (swap_[dev_]) for (unsigned k = 0; k < 512; k += 2) std::swap(buffer_[k], buffer_[k + 1]);
        if (!dma_ || !dma_->toRam(buffer_, 512)) break;
    }
    return GOOD;
}

std::uint8_t AtariAcsi::writeSectors(std::uint32_t lba, std::uint32_t n) {
    HdImage& d = disk_[dev_];
    if (lba + n > d.sectors() || lba + n < lba) return fail(E_ADDRESS);
    if (d.writeProtected()) return fail(E_PROTECTED);
    for (std::uint32_t i = 0; i < n; i++) {
        if (!dma_ || !dma_->fromRam(buffer_, 512)) break;
        if (swap_[dev_]) for (unsigned k = 0; k < 512; k += 2) std::swap(buffer_[k], buffer_[k + 1]);
        if (!d.write(lba + i, 1, buffer_)) return fail(E_WRITE);
    }
    return GOOD;
}

std::uint8_t AtariAcsi::execute() {
    HdImage& d = disk_[dev_];
    std::uint8_t op; const std::uint8_t* c = scsi(op);
    const int lun = c[1] >> 5;
    { static const bool trace = std::getenv("WST_HDTRACE") != nullptr;   // diagnostics
      if (trace) std::fprintf(stderr, "ACSI dev=%d cmd %02X %02X %02X %02X %02X %02X\n", dev_, op, c[1], c[2], c[3], c[4], c[5]); }
    if (op == 0x03) {                                       // REQUEST SENSE
        std::uint8_t s[18] = {};
        const unsigned len = c[4] ? c[4] : 4;
        const ErrInfo e = kErr[sense_[dev_]];
        if (len <= 4) s[0] = e.code; else { s[0] = 0x70; s[2] = e.key; s[7] = 10; s[12] = e.code; }
        reply(s, std::min<unsigned>(len, sizeof(s)), len);
        sense_[dev_] = E_NONE;
        return GOOD;
    }
    if (op == 0x12) {                                       // INQUIRY
        std::uint8_t s[36] = {};
        s[0] = lun ? 0x7F : 0x00; s[2] = 1; s[3] = 1; s[4] = sizeof(s) - 5;
        std::memcpy(s + 8, "WST     ", 8); std::memcpy(s + 16, "ACSI disk image ", 16); std::memcpy(s + 32, "1.0 ", 4);
        reply(s, sizeof(s), c[4]);
        return GOOD;
    }
    if (lun != 0) return fail(E_LUN);
    const std::uint32_t lba6 = (std::uint32_t(c[1] & 0x1F) << 16) | (c[2] << 8) | c[3];
    switch (op) {
    case 0x00: case 0x01: case 0x04: case 0x1B: case 0x1E: case 0x2F: case 0x35: return GOOD;
    case 0x08: return readSectors(lba6, c[4] ? c[4] : 256);
    case 0x0A: return writeSectors(lba6, c[4] ? c[4] : 256);
    case 0x0B: return lba6 < d.sectors() ? GOOD : fail(E_ADDRESS);
    case 0x15: { std::uint8_t ignored[256]; if (c[4] && dma_) dma_->fromRam(ignored, c[4]); return GOOD; }   // MODE SELECT: taken, not kept
    case 0x1A: {                                            // MODE SENSE(6)
        std::uint8_t s[36] = {};
        const int page = c[2] & 0x3F; unsigned n = 12;
        const std::uint32_t blocks = std::min<std::uint32_t>(d.sectors(), 0xFFFFFF);
        s[2] = d.writeProtected() ? 0x80 : 0; s[3] = 8; s[5] = blocks >> 16; s[6] = blocks >> 8; s[7] = blocks; s[10] = 2;
        if (page == 0x04 || page == 0x3F) {
            const std::uint32_t cyl = d.sectors() / (16 * 63);
            s[n] = 0x04; s[n + 1] = 0x16; s[n + 2] = cyl >> 16; s[n + 3] = cyl >> 8; s[n + 4] = cyl; s[n + 5] = 16; n += 24;
        }
        s[0] = n - 1;
        reply(s, n, c[4]);
        return GOOD;
    }
    case 0x25: {                                            // READ CAPACITY(10)
        const std::uint32_t last = d.sectors() - 1;
        const std::uint8_t s[8] = { std::uint8_t(last >> 24), std::uint8_t(last >> 16), std::uint8_t(last >> 8), std::uint8_t(last), 0, 0, 2, 0 };
        reply(s, 8, 8);
        return GOOD;
    }
    case 0x28: return readSectors(be32(c + 2), (c[7] << 8) | c[8]);
    case 0x2A: return writeSectors(be32(c + 2), (c[7] << 8) | c[8]);
    default: return fail(E_OPCODE);
    }
}

void AtariAcsi::tick(std::uint64_t cpuCycles) {
    if (busy_ <= 0) return;
    busy_ -= static_cast<std::int64_t>(cpuCycles);
    if (busy_ > 0) return;
    busy_ = 0;
    if (dev_ < 0 || !disk_[dev_].present()) { dev_ = -1; return; }
    status_ = execute();
    dev_ = -1;
    irq_ = true;
}

}
