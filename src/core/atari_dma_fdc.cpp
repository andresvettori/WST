#include <cstdio>
#include <cstdlib>
#include "atari_dma_fdc.h"
#include "zip_archive.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace wst {

namespace {
constexpr std::uint8_t kBusy = 0x01, kDrq = 0x02, kTrack0 = 0x04, kCrc = 0x08, kRnf = 0x10, kHead = 0x20, kNotReady = 0x80;
}

bool FloppyImage::configure() {
    if (data.size() < 512) return false;
    const unsigned spt = data[0x18] | (data[0x19] << 8);
    const unsigned sd = data[0x1A] | (data[0x1B] << 8);
    if (spt >= 1 && spt <= 22 && (sd == 1 || sd == 2)) { sectorsPerTrack = spt; sides = sd; }
    else { sectorsPerTrack = 9; sides = data.size() <= 368640 ? 1 : 2; }
    const std::size_t perTrack = std::size_t(512) * sectorsPerTrack * sides;
    tracks = static_cast<unsigned>(data.size() / perTrack);
    return tracks > 0;
}

std::uint8_t* FloppyImage::sector(unsigned t, unsigned s, unsigned n) {
    if (t >= tracks || s >= sides || n < 1 || n > sectorsPerTrack) return nullptr;
    const std::size_t off = (std::size_t(t) * sides + s) * sectorsPerTrack * 512 + std::size_t(n - 1) * 512;
    return off + 512 <= data.size() ? &data[off] : nullptr;
}

void AtariDmaFdc::reset() {
    stxSegs_.clear();
    dmaAddress_ = 0;
    sectorCount_ = 0;
    mode_ = 0;
    hdcStatus_ = 0;
    dmaError_ = false;
    acsi_.setDma(this);
    acsi_.reset();
    command_ = status_ = track_ = data_ = 0;
    sector_ = 1;
    typeI_ = true;
    intrq_ = false;
    op_ = Op::None;
    countdown_ = 0;
    head_[0] = head_[1] = 0;
    drive_ = -1;
    side_ = 0;
}

bool AtariDmaFdc::handles(std::uint32_t a) const { return a >= 0xFF8604 && a <= 0xFF860F; }

void AtariDmaFdc::setDriveSelect(std::uint8_t p) {
    side_ = (p & 1) ? 0 : 1;
    drive_ = !(p & 2) ? 0 : !(p & 4) ? 1 : -1;
}

bool AtariDmaFdc::ready() const {
    return drive_ >= 0 && disks_[drive_].present();
}

bool AtariDmaFdc::insertDisk(unsigned drive, std::vector<std::uint8_t> image, const std::string& path) {
    FloppyImage& d = disks_[drive & 1];
    d.data = std::move(image);
    d.path = path;
    d.dirty = false;
    return d.configure() || (d.data.clear(), false);
}

bool msaUnpack(const std::vector<std::uint8_t>& m, std::vector<std::uint8_t>& raw) {
    if (m.size() < 10 || m[0] != 0x0E || m[1] != 0x0F) return false;
    auto be = [&](std::size_t o) { return unsigned(m[o] << 8 | m[o + 1]); };
    const unsigned spt = be(2), sides = be(4) + 1, first = be(6), last = be(8);
    if (spt < 1 || spt > 22 || sides > 2 || last < first || last > 100) return false;
    const std::size_t trackBytes = std::size_t(512) * spt;
    raw.assign(trackBytes * sides * (last + 1), 0);
    std::size_t p = 10;
    for (unsigned t = first; t <= last; ++t) {
        for (unsigned s = 0; s < sides; ++s) {
            if (p + 2 > m.size()) return false;
            const unsigned len = be(p);
            p += 2;
            if (p + len > m.size() || len > trackBytes) return false;
            std::uint8_t* out = &raw[(std::size_t(t) * sides + s) * trackBytes];
            if (len == trackBytes) {
                std::memcpy(out, &m[p], len);
            } else {
                std::size_t o = 0;
                for (std::size_t i = 0; i < len && o < trackBytes;) {
                    if (m[p + i] == 0xE5 && i + 3 < len) {
                        unsigned n = m[p + i + 2] << 8 | m[p + i + 3];
                        while (n-- && o < trackBytes) out[o++] = m[p + i + 1];
                        i += 4;
                    } else {
                        out[o++] = m[p + i++];
                    }
                }
            }
            p += len;
        }
    }
    return true;
}

std::vector<std::uint8_t> msaPack(const std::vector<std::uint8_t>& raw, unsigned spt, unsigned sides) {
    const std::size_t tb = std::size_t(512) * spt;
    const unsigned tracks = static_cast<unsigned>(raw.size() / (tb * sides));
    std::vector<std::uint8_t> out = {0x0E, 0x0F, std::uint8_t(spt >> 8), std::uint8_t(spt), 0, std::uint8_t(sides - 1),
                                     0, 0, std::uint8_t((tracks - 1) >> 8), std::uint8_t(tracks - 1)};
    std::vector<std::uint8_t> pk;
    for (unsigned t = 0; t < tracks; ++t)
        for (unsigned s = 0; s < sides; ++s) {
            const std::uint8_t* in = &raw[(std::size_t(t) * sides + s) * tb];
            pk.clear();
            bool fits = true;
            for (std::size_t i = 0; i < tb && fits;) {
                std::size_t run = 1;
                while (i + run < tb && in[i + run] == in[i] && run < 0xFFFF) ++run;
                if (run >= 4 || in[i] == 0xE5) {
                    pk.insert(pk.end(), {0xE5, in[i], std::uint8_t(run >> 8), std::uint8_t(run)});
                    i += run;
                } else pk.push_back(in[i++]);
                if (pk.size() >= tb) fits = false;
            }
            const std::uint8_t* src = fits ? pk.data() : in;
            const std::size_t n = fits ? pk.size() : tb;
            out.push_back(std::uint8_t(n >> 8));
            out.push_back(std::uint8_t(n));
            out.insert(out.end(), src, src + n);
        }
    return out;
}

bool AtariDmaFdc::loadDisk(unsigned drive, const std::string& path, bool wp, const std::string& savePath) {
    namespace fs = std::filesystem;
    auto slurp = [](const std::string& p, std::vector<std::uint8_t>& v) {
        std::ifstream in(p, std::ios::binary);
        if (!in) return false;
        v.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        return true;
    };
    std::vector<std::uint8_t> bytes;
    if (!readImageBytes(path, bytes)) return false;                  // a plain file, or an entry of a .zip ("archive.zip|entry"; without entry the first disk image)
    {   // Pasti .STX: parsed, read-only (no overlay, no save-back)
        if (bytes.size() >= 4 && bytes[0] == 'R' && bytes[1] == 'S' && bytes[2] == 'Y' && bytes[3] == 0) {
            auto stx = std::make_shared<StxImage>();
            if (!stxParse(bytes, *stx)) return false;
            FloppyImage& d = disks_[drive & 1];
            d = FloppyImage{};
            d.stx = stx;
            d.path = path;
            d.writeProtected = true;
            d.tracks = stx->maxTrack + 1;
            d.sides = stx->twoSides ? 2 : 1;
            return true;
        }
    }
    bool overlay = false;
    if (!savePath.empty() && !wp && fs::exists(savePath)) {   // previous session's changes
        std::vector<std::uint8_t> prev;
        if (slurp(savePath, prev)) { bytes = std::move(prev); overlay = true; }
    }
    bool isMsa = false;
    if (!overlay && bytes.size() > 10 && bytes[0] == 0x0E && bytes[1] == 0x0F) {
        std::vector<std::uint8_t> raw;
        if (!msaUnpack(bytes, raw)) return false;
        bytes = std::move(raw);
        isMsa = true;
    }
    if (!insertDisk(drive, std::move(bytes), path)) return false;
    FloppyImage& d = disks_[drive & 1];
    d.msa = isMsa;
    d.writeProtected = wp;
    d.savePath = savePath;
    return true;
}

bool AtariDmaFdc::ejectDisk(unsigned drive) {
    const bool ok = flushDisk(drive);
    disks_[drive & 1] = FloppyImage{};
    return ok;
}

bool AtariDmaFdc::flushDisk(unsigned drive) {
    FloppyImage& d = disks_[drive & 1];
    if (!d.dirty || d.writeProtected) return true;
    const bool overlay = !d.savePath.empty();
    if (!overlay && d.path.empty()) return true;
    { std::string za, ze; if (!overlay && splitZipPath(d.path, za, ze)) return true; }   // an image inside a ZIP is never written back (without an overlay the changes stay in memory)
    const std::string target = overlay ? d.savePath : d.path;
    std::vector<std::uint8_t> packed;
    const std::vector<std::uint8_t>* src = &d.data;
    if (d.msa && !overlay) { packed = msaPack(d.data, d.sectorsPerTrack, d.sides); src = &packed; }
    std::ofstream out(target, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(src->data()), static_cast<std::streamsize>(src->size()));
    d.dirty = false;
    return static_cast<bool>(out);
}

std::uint8_t AtariDmaFdc::readStatus() {
    if (std::getenv("WST_FDC_TRACE")) std::fprintf(stderr, "FDC status read st=%02X irq=%d\n", status_, int(intrq_));
    intrq_ = false;                                       // reading status clears INTRQ
    std::uint8_t s = status_ & ~(kNotReady | 0x40);
    if (drive_ >= 0 && (disks_[drive_].writeProtected || !disks_[drive_].present()) && (typeI_ || (command_ & 0xE0) == 0xA0)) s |= 0x40;
    if (!ready() || cycles_ < motorUntil_ || (status_ & kBusy)) s |= kNotReady;   // bit 7 = motor on (WD1772; Hatari: 0x80 after a read sector, which Night Breed checks)
    if (typeI_) {
        s &= ~(kTrack0 | 0x02);
        if (drive_ >= 0 && head_[drive_] == 0) s |= kTrack0;
        if (ready()) {
            std::uint64_t rev = kRevolution;
            const FloppyImage& di = disks_[drive_];
            if (di.stx) if (const StxTrack* t = di.stx->find(head_[drive_], side_)) rev = std::uint64_t(t->bytes) * 256;   // the track length sets the turn time
            if ((cycles_ % rev) < rev / 50) s |= 0x02;   // index pulse
        }
    }
    return s;
}

std::uint8_t AtariDmaFdc::read(std::uint32_t a) {
    if (!stxSegs_.empty() && a >= 0xFF8605 && a <= 0xFF860D) stxSync(std::int64_t(cycles_));   // an STX read in progress: bring the DMA up to date
    switch (a) {
    case 0xFF8605:
        if (mode_ & 0x10) return static_cast<std::uint8_t>(sectorCount_);
        if ((mode_ & 0x18) == 0x08) return acsi_.status();
        switch ((mode_ >> 1) & 3) {
        case 0: return readStatus();
        case 1: return track_;
        case 2: return sector_;
        default: return data_;
        }
    case 0xFF8607:                                         // DMA status: b0 no error, b1 count!=0, b2 DRQ
        return (dmaError_ ? 0 : 1) | (sectorCount_ ? 2 : 0);
    case 0xFF8609: return (dmaAddress_ >> 16) & 0xFF;
    case 0xFF860B: return (dmaAddress_ >> 8) & 0xFF;
    case 0xFF860D: return dmaAddress_ & 0xFE;
    case 0xFF860F: return 0;
    default: return 0;
    }
}

void AtariDmaFdc::write(std::uint32_t a, std::uint8_t v) {
    static const bool trace2 = std::getenv("WST_FDC_TRACE") != nullptr;
    if (trace2 && a >= 0xFF8605 && a <= 0xFF8607) std::fprintf(stderr, "FDCW %06X=%02X mode=%04X\n", unsigned(a), v, mode_);
    switch (a) {
    case 0xFF8605:
        if (mode_ & 0x10) { sectorCount_ = v; return; }            // sector count register
        if ((mode_ & 0x18) == 0x08) { acsi_.commandByte(v, !(mode_ & 0x02)); return; }   // ACSI: A0 low = a command's first byte
        switch ((mode_ >> 1) & 3) {
        case 0: writeCommand(v); break;
        case 1: track_ = v; break;
        case 2: sector_ = v; break;
        default: data_ = v; break;
        }
        return;
    case 0xFF8606: mode_ = (mode_ & 0x00FF) | (std::uint16_t(v) << 8); return;
    case 0xFF8607: {
        const std::uint16_t old = mode_;
        mode_ = (mode_ & 0xFF00) | v;
        if ((old ^ mode_) & 0x100) { sectorCount_ = 0; dmaError_ = false; }   // R/W toggle resets DMA
        return;
    }
    case 0xFF8609: dmaAddress_ = (dmaAddress_ & 0x00FFFF) | (std::uint32_t(v) << 16); return;
    case 0xFF860B: dmaAddress_ = (dmaAddress_ & 0xFF00FF) | (std::uint32_t(v) << 8); return;
    case 0xFF860D: dmaAddress_ = (dmaAddress_ & 0xFFFF00) | (v & 0xFE); return;
    default: return;
    }
}

void AtariDmaFdc::writeCommand(std::uint8_t cmd) {
    static const bool trace = std::getenv("WST_FDC_TRACE") != nullptr;
    if (trace) std::fprintf(stderr, "FDC t=%llu cmd %02X trk=%u sec=%u data=%u side=%d drv=%d dma=%06X cnt=%u\n", (unsigned long long)(cycles_ / 8000), cmd, track_, sector_, data_, side_, drive_, unsigned(dmaAddress_), sectorCount_);
    if ((cmd & 0xF0) == 0xD0) {                                    // force interrupt
        if (!stxSegs_.empty()) { stxSync(std::int64_t(cycles_)); stxSegs_.clear(); }   // keep what was already transferred
        const bool wasBusy = (status_ & kBusy) != 0;
        op_ = Op::None;
        countdown_ = 0;
        status_ &= ~kBusy;
        if (!wasBusy) typeI_ = true;
        intrq_ = (cmd & 0x0F) != 0;
        return;
    }
    if (status_ & kBusy) return;                                   // ignore commands while busy
    intrq_ = false;
    command_ = cmd;
    status_ = kBusy;
    motorUntil_ = cycles_ + 9 * kRevolution;                       // the motor spins for 9 revolutions after a command
    FloppyImage* img = image();
    static constexpr unsigned rateMs[4] = {6, 12, 2, 3};
    const unsigned stepCycles = rateMs[cmd & 3] * kCyclesPerMs;

    if (!(cmd & 0x80)) {                                           // Type I
        typeI_ = true;
        op_ = Op::TypeI;
        const unsigned cur = drive_ >= 0 ? head_[drive_] : 0;
        unsigned target = cur;
        switch (cmd >> 4) {
        case 0x0: target = 0; track_ = 0xFF; break;                // restore (track reg set to 0 on finish)
        case 0x1: target = data_; break;                           // seek
        case 0x2: case 0x3: target = stepOut_ ? (cur ? cur - 1 : 0) : cur + 1; break;
        case 0x4: case 0x5: stepOut_ = false; target = cur + 1; break;
        case 0x6: case 0x7: stepOut_ = true; target = cur ? cur - 1 : 0; break;
        }
        const unsigned steps = target > cur ? target - cur : cur - target;
        countdown_ = std::int64_t(steps) * stepCycles + 2 * kCyclesPerMs + ((cmd & 4) ? 15 * kCyclesPerMs : 0);
        if (!ready()) countdown_ = 4 * kCyclesPerMs;
        return;
    }
    typeI_ = false;
    if ((cmd & 0xE0) == 0x80) { op_ = Op::ReadSector; }
    else if ((cmd & 0xE0) == 0xA0) { op_ = Op::WriteSector; }
    else if ((cmd & 0xF0) == 0xC0) { op_ = Op::ReadAddress; }
    else if ((cmd & 0xF0) == 0xE0) { op_ = Op::ReadTrack; }
    else { op_ = Op::WriteTrack; }
    if (ready() && img && img->stx) { countdown_ = stxPlan(*img); return; }
    // Real hardware retries for 5 revolutions before RNF; fail fast (~10 ms) with no disk.
    countdown_ = ready() && img ? 3 * kCyclesPerMs + std::int64_t(std::max(1u, sectorCount_)) * kCyclesPerMs
                                : 10 * kCyclesPerMs;
}

void AtariDmaFdc::finishTypeI() {
    status_ &= ~kBusy;
    if (!ready()) { status_ |= kRnf; intrq_ = true; return; }     // seek error: no media
    const std::uint8_t cmd = command_;
    unsigned& head = head_[drive_];
    FloppyImage& img = disks_[drive_];
    unsigned target = head;
    switch (cmd >> 4) {
    case 0x0: target = 0; break;
    case 0x1: target = data_; break;
    case 0x2: case 0x3: target = stepOut_ ? (head ? head - 1 : 0) : head + 1; break;
    case 0x4: case 0x5: target = head + 1; break;
    case 0x6: case 0x7: target = head ? head - 1 : 0; break;
    }
    if (target > 85) target = 85;
    head = target;
    const std::uint8_t kind = cmd >> 4;
    if (kind == 0) track_ = 0;
    else if (kind == 1) track_ = data_;
    else if (cmd & 0x10) track_ = static_cast<std::uint8_t>(head);   // u flag: update track register
    if (cmd & 4) status_ |= kHead;
    if ((cmd & 4) && head >= img.tracks + 4u) status_ |= kRnf;       // verify failure past media
    intrq_ = true;
}

void AtariDmaFdc::finishRead() {
    status_ &= ~kBusy;
    FloppyImage* img = image();
    if (!ready() || !img) { status_ |= kRnf; intrq_ = true; dmaError_ = true; return; }
    if (img->stx) { finishReadStx(*img); return; }
    const bool multi = (command_ & 0x10) != 0;
    unsigned t = head_[drive_];
    bool any = false;
    while (true) {
        if (track_ != t) { status_ |= kRnf; break; }
        std::uint8_t* src = img->sector(t, side_, sector_);
        if (!src) { status_ |= kRnf; break; }
        if (sectorCount_ == 0 || !ram_ || dmaAddress_ + 512 > ramSize_) { dmaError_ = sectorCount_ != 0; break; }
        std::memcpy(ram_ + dmaAddress_, src, 512);
        if (dmaWriteHook_) dmaWriteHook_(dmaAddress_, 512);
        dmaAddress_ += 512;
        --sectorCount_;
        any = true;
        if (!multi) break;
        ++sector_;
        if (sectorCount_ == 0 && sector_ > img->sectorsPerTrack) { break; }
        if (sector_ > img->sectorsPerTrack) { status_ |= kRnf; break; }
    }
    (void)any;
    intrq_ = true;
}

void AtariDmaFdc::finishWrite() {
    status_ &= ~kBusy;
    FloppyImage* img = image();
    if (!ready() || !img) { status_ |= kRnf; intrq_ = true; dmaError_ = true; return; }
    if (img->writeProtected) { status_ |= 0x40; intrq_ = true; return; }   // WP
    const bool multi = (command_ & 0x10) != 0;
    const unsigned t = head_[drive_];
    while (true) {
        if (track_ != t) { status_ |= kRnf; break; }
        std::uint8_t* dst = img->sector(t, side_, sector_);
        if (!dst) { status_ |= kRnf; break; }
        if (sectorCount_ == 0 || !ram_ || dmaAddress_ + 512 > ramSize_) { dmaError_ = sectorCount_ != 0; break; }
        std::memcpy(dst, ram_ + dmaAddress_, 512);
        img->dirty = true;
        dmaAddress_ += 512;
        --sectorCount_;
        if (!multi) break;
        ++sector_;
        if (sectorCount_ == 0 && sector_ > img->sectorsPerTrack) break;
        if (sector_ > img->sectorsPerTrack) { status_ |= kRnf; break; }
    }
    intrq_ = true;
}

// ---- Pasti .STX images ----------------------------------------------------------------------------------------
// The disk spins at 300 RPM: a track of N MFM bytes takes N * 256 cycles of the 8 MHz FDC clock. A sector's ID
// field sits at bitPosition (just after the $FE address mark); commands wait for the index-relative position of
// the wanted ID field. Read Sector builds a plan: each sector's data is delivered to the DMA progressively
// (16-byte blocks, byte by byte over the sector's read time) because some loaders poll the DMA address while the
// read is running. stxSync() moves the bytes that are due; it runs whenever the DMA registers are read, when a
// command is forced to end, and at completion.
std::int64_t AtariDmaFdc::stxPlan(FloppyImage& img) {
    constexpr std::int64_t kMfmByte = 256;
    stxSel_ = -1;
    stxSegs_.clear();
    stxFinal_ = 0;
    stxDmaErr_ = false;
    dmaBytes_ = 0;
    const StxTrack* t = img.stx->find(head_[drive_], side_);
    const std::int64_t rev = t ? std::int64_t(t->bytes) * kMfmByte : std::int64_t(kRevolution);
    if (op_ == Op::ReadTrack) {                                   // starts at the index pulse, then one full turn, delivered progressively
        const std::int64_t pos0 = t ? std::int64_t(cycles_ % std::uint64_t(rev)) : 0;
        const std::int64_t wait = pos0 ? rev - pos0 : 0;
        if (!t) return rev + rev / 10;
        StxSeg g;
        g.buf = img.stx->trackBytes(*t);
        g.buf.resize(t->bytes, 0x4E);
        g.size = static_cast<unsigned>(std::min<std::size_t>(g.buf.size(), std::size_t(sectorCount_) * 512));
        g.start = std::int64_t(cycles_) + wait;
        g.end = g.start + rev;
        stxSegs_.push_back(std::move(g));
        return std::max<std::int64_t>(wait + rev + 2 * kMfmByte, kCyclesPerMs);
    }
    if (op_ == Op::ReadSector) stxFinal_ = kRnf;
    if (!t || t->sectors.empty()) return 5 * rev;                 // nothing to find: five revolutions, then RNF
    const std::int64_t pos = std::int64_t(cycles_ % std::uint64_t(rev));
    std::int64_t best = -1;
    for (std::size_t i = 0; i < t->sectors.size(); ++i) {
        const StxSector& s = t->sectors[i];
        if (op_ != Op::ReadAddress) {
            if (s.idTrack != track_ || s.idSector != sector_) continue;
            if (s.rnf() && s.crcError()) continue;                // an ID field with a bad CRC never matches
        }
        std::int64_t delay = std::int64_t(s.bitPosition) * 32 - 4 * kMfmByte - pos;
        if (delay < 0) delay += rev;
        if (best < 0 || delay < best) { best = delay; stxSel_ = int(i); }
    }
    if (stxSel_ < 0) return 5 * rev;
    if (op_ != Op::ReadSector) return std::max<std::int64_t>(best + 10 * kMfmByte, kCyclesPerMs);

    static unsigned rng = 0x2545F491u;
    const std::int64_t base = std::int64_t(cycles_);
    std::int64_t tm = best;                                       // time (from now) at which the current ID field starts
    unsigned want = sector_, left = sectorCount_;
    const StxSector* s = &t->sectors[stxSel_];
    stxFinal_ = 0;
    while (true) {
        tm += 10 * kMfmByte;                                      // the ID field
        if (s->rnf()) { tm += 5 * rev; stxFinal_ |= kRnf; break; }
        if (left == 0) { stxDmaErr_ = true; break; }
        StxSeg g;
        g.size = s->size;
        g.start = base + tm + 38 * kMfmByte;                      // GAP3a + GAP3b + 3xA1 + FB
        const std::int64_t dur = std::int64_t(s->readTime ? s->readTime : s->size * 32u) * 8;
        g.end = g.start + dur;
        g.buf = s->data;
        if (!s->fuzzy.empty())                                    // fuzzy bits read as random
            for (unsigned i = 0; i < s->size; ++i) {
                rng = rng * 1664525u + 1013904223u;
                g.buf[i] = std::uint8_t((g.buf[i] & s->fuzzy[i]) | (std::uint8_t(rng >> 24) & ~s->fuzzy[i]));
            }
        stxSegs_.push_back(std::move(g));
        tm = (g.end - base) + 2 * kMfmByte;                       // data CRC
        --left;
        if (s->deleted()) stxFinal_ |= 0x20;
        if (s->crcError()) { stxFinal_ |= kCrc; break; }
        if (!(command_ & 0x10)) break;
        ++want;
        if (left == 0) break;
        const StxSector* n = nullptr;
        std::int64_t bestN = -1;
        for (const auto& c : t->sectors)
            if (c.idTrack == track_ && c.idSector == want && !(c.rnf() && c.crcError())) {
                std::int64_t d = std::int64_t(c.bitPosition) * 32 - 4 * kMfmByte - (pos + tm) % rev;
                if (d < 0) d += rev;
                if (bestN < 0 || d < bestN) { bestN = d; n = &c; }
            }
        if (!n) { tm += 5 * rev; stxFinal_ |= kRnf; break; }
        tm += bestN;
        s = n;
    }
    stxLastSector_ = want;
    return std::max<std::int64_t>(tm, kCyclesPerMs);
}

void AtariDmaFdc::stxSync(std::int64_t now) {
    while (!stxSegs_.empty()) {
        StxSeg& g = stxSegs_.front();
        if (now <= g.start) break;
        const unsigned total = g.size;
        const unsigned upto = now >= g.end ? total : (unsigned(std::int64_t(total) * (now - g.start) / (g.end - g.start)) & ~15u);
        if (upto > g.done) {
            const unsigned n = upto - g.done;
            if (ram_ && std::size_t(dmaAddress_) + n <= ramSize_) {
                std::memcpy(ram_ + dmaAddress_, g.buf.data() + g.done, n);
                if (dmaWriteHook_) dmaWriteHook_(dmaAddress_, n);
            }
            dmaAddress_ += n;
            g.done = upto;
            dmaBytes_ += n;
            while (dmaBytes_ >= 512) { dmaBytes_ -= 512; if (sectorCount_) --sectorCount_; }
        }
        if (g.done < total) break;
        stxSegs_.erase(stxSegs_.begin());
    }
}

void AtariDmaFdc::finishReadStx(FloppyImage&) {
    stxSync(INT64_MAX);
    status_ |= stxFinal_;
    sector_ = static_cast<std::uint8_t>(stxLastSector_);
    if (stxDmaErr_) dmaError_ = true;
    intrq_ = true;
}

void AtariDmaFdc::complete() {
    if (std::getenv("WST_FDC_TRACE")) std::fprintf(stderr, "FDC complete op=%d\n", int(op_));
    const Op op = op_;
    op_ = Op::None;
    switch (op) {
    case Op::TypeI: finishTypeI(); break;
    case Op::ReadSector: finishRead(); break;
    case Op::WriteSector: finishWrite(); break;
    case Op::ReadAddress:                                         // ID field not exposed: report track as sector
        status_ &= ~kBusy;
        if (!ready()) status_ |= kRnf;
        else if (FloppyImage* im = image(); im && im->stx) {
            const StxTrack* t = im->stx->find(head_[drive_], side_);
            if (!t || stxSel_ < 0 || stxSel_ >= int(t->sectors.size())) status_ |= kRnf;
            else {
                const StxSector& s = t->sectors[stxSel_];
                sector_ = s.idTrack;
                if (s.rnf() && s.crcError()) status_ |= kCrc;
            }
        } else sector_ = track_;
        intrq_ = true;
        break;
    case Op::ReadTrack:
        status_ &= ~kBusy;
        if (FloppyImage* im = ready() ? image() : nullptr; im && im->stx) stxSync(INT64_MAX);   // whatever is left of the turn
        else status_ |= kRnf;
        intrq_ = true;
        break;
    case Op::WriteTrack:                      // raw track access/formatting: not supported
        status_ &= ~kBusy;
        status_ |= kRnf;
        intrq_ = true;
        break;
    case Op::None: break;
    }
}

void AtariDmaFdc::tick(std::uint64_t cycles) {
    cycles_ += cycles;
    acsi_.tick(cycles);
    if (op_ == Op::None) return;
    countdown_ -= static_cast<std::int64_t>(cycles);
    if (countdown_ <= 0) complete();
}

}

namespace wst {

// DMA transfers for ACSI devices: a block at the DMA address, the sector count counts down.
bool AtariDmaFdc::toRam(const std::uint8_t* src, unsigned len) {
    if (sectorCount_ == 0) return false;
    { static const bool tr = std::getenv("WST_HDTRACE"); if (tr) std::fprintf(stderr, "DMA to $%06X len=%u\n", unsigned(dmaAddress_), len); }
    if (ram_ && std::size_t(dmaAddress_) + len <= ramSize_) { std::memcpy(ram_ + dmaAddress_, src, len); if (dmaWriteHook_) dmaWriteHook_(dmaAddress_, len); }
    dmaAddress_ += len;
    sectorCount_ = sectorCount_ > (len + 511) / 512 ? sectorCount_ - (len + 511) / 512 : 0;
    return true;
}

bool AtariDmaFdc::fromRam(std::uint8_t* dst, unsigned len) {
    if (sectorCount_ == 0) return false;
    if (ram_ && std::size_t(dmaAddress_) + len <= ramSize_) std::memcpy(dst, ram_ + dmaAddress_, len);
    else std::memset(dst, 0, len);
    dmaAddress_ += len;
    sectorCount_ = sectorCount_ > (len + 511) / 512 ? sectorCount_ - (len + 511) / 512 : 0;
    return true;
}

}
