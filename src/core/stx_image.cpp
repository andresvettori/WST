#include "stx_image.h"

#include <algorithm>

namespace wst {

namespace {
unsigned u16(const std::uint8_t* p) { return p[0] | (p[1] << 8); }
std::uint32_t u32(const std::uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); }
}

std::uint16_t stxCrc16(const std::uint8_t* p, std::size_t n, std::uint16_t crc) {
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= std::uint16_t(p[i] << 8);
        for (int k = 0; k < 8; ++k) crc = (crc & 0x8000) ? std::uint16_t((crc << 1) ^ 0x1021) : std::uint16_t(crc << 1);
    }
    return crc;
}

const StxTrack* StxImage::find(unsigned track, unsigned side) const {
    for (const auto& t : tracks) if (t.track == track && t.side == side) return &t;
    return nullptr;
}

bool stxParse(const std::vector<std::uint8_t>& f, StxImage& out) {
    out = StxImage{};
    if (f.size() < 16 || f[0] != 'R' || f[1] != 'S' || f[2] != 'Y' || f[3] != 0) return false;
    const unsigned count = f[10], revision = f[11];
    std::size_t pos = 16;
    for (unsigned n = 0; n < count; ++n) {
        if (pos + 16 > f.size()) return false;
        const std::uint8_t* h = f.data() + pos;
        const std::uint32_t block = u32(h), fuzzySize = u32(h + 4);
        const unsigned nsec = u16(h + 8), flags = u16(h + 10), mfm = u16(h + 12);
        const unsigned trk = h[14];
        if (block < 16 || pos + block > f.size()) return false;
        const std::uint8_t* end = f.data() + pos + block;
        const std::uint8_t* p = h + 16;
        StxTrack t;
        t.track = trk & 0x7F;
        t.side = (trk >> 7) & 1;

        const bool hasSectors = (flags & 1) != 0;
        if (nsec > 0 && !hasSectors) {                    // plain track: nsec sectors of 512 bytes, MFM size in bits
            t.bytes = mfm / 8;
            if (p + nsec * 512 > end) return false;
            unsigned bytePos = 60 + 12 + 4;
            for (unsigned s = 0; s < nsec; ++s) {
                StxSector sc;
                sc.bitPosition = std::uint16_t(bytePos * 8);
                sc.idTrack = std::uint8_t(t.track); sc.idHead = std::uint8_t(t.side); sc.idSector = std::uint8_t(s + 1); sc.idSize = 2;
                const std::uint8_t id[8] = {0xA1, 0xA1, 0xA1, 0xFE, sc.idTrack, sc.idHead, sc.idSector, 2};
                sc.idCrc = stxCrc16(id, 8);
                sc.size = 512;
                sc.data.assign(p + s * 512, p + s * 512 + 512);
                t.sectors.push_back(std::move(sc));
                bytePos += 12 + 3 + 1 + 6 + 22 + 12 + 3 + 1 + 512 + 2 + 40;
            }
        } else {
            t.bytes = mfm;
            const std::uint8_t* sb = p;
            const std::uint8_t* fuzzy = p + nsec * 16;
            if (fuzzy > end) return false;
            const std::uint8_t* trackData = fuzzy + fuzzySize;
            if (trackData > end) return false;
            const std::uint8_t* sectorsImage = trackData;
            if (flags & 0x40) {
                unsigned size;
                const std::uint8_t* img;
                if (flags & 0x80) { if (trackData + 4 > end) return false; size = u16(trackData + 2); img = trackData + 4; }
                else { if (trackData + 2 > end) return false; size = u16(trackData); img = trackData + 2; }
                if (img + size > end) return false;
                t.image.assign(img, img + size);
                t.bytes = size;
                sectorsImage = img + size;
            }
            (void)sectorsImage;
            std::uint32_t maxEnd = 0;
            bool variable = false;
            for (unsigned s = 0; s < nsec; ++s, sb += 16) {
                StxSector sc;
                const std::uint32_t off = u32(sb);
                sc.bitPosition = std::uint16_t(u16(sb + 4));
                sc.readTime = std::uint16_t(u16(sb + 6));
                sc.idTrack = sb[8]; sc.idHead = sb[9]; sc.idSector = sb[10]; sc.idSize = sb[11];
                sc.idCrc = std::uint16_t((sb[12] << 8) | sb[13]);
                sc.status = sb[14];
                if (!sc.rnf()) {
                    sc.size = 128u << (sc.idSize & 3);
                    if (trackData + off + sc.size > end) return false;
                    sc.data.assign(trackData + off, trackData + off + sc.size);
                    if (sc.status & 0x80) {
                        if (fuzzy + sc.size > trackData) return false;
                        sc.fuzzy.assign(fuzzy, fuzzy + sc.size);
                        fuzzy += sc.size;
                    }
                    maxEnd = std::max<std::uint32_t>(maxEnd, off + sc.size);
                    if (sc.status & 1) variable = true;
                }
                t.sectors.push_back(std::move(sc));
            }
            if (variable && revision == 2) {                // per-sector tables after the sector images
                const std::uint8_t* tm = trackData + std::max<std::size_t>(maxEnd, sectorsImage - trackData);
                if (tm + 4 <= end) {
                    const std::uint8_t* td = tm + 4;
                    for (auto& sc : t.sectors) {
                        if (sc.rnf() || !(sc.status & 1)) continue;
                        const std::size_t len = (sc.size / 16) * 2;
                        if (td + len > end) break;
                        sc.timing.assign(td, td + len);
                        td += len;
                    }
                }
            }
        }
        std::stable_sort(t.sectors.begin(), t.sectors.end(), [](const StxSector& a, const StxSector& b) { return a.bitPosition < b.bitPosition; });
        if (t.bytes == 0) t.bytes = 6250;
        out.maxTrack = std::max(out.maxTrack, t.track);
        if (t.side) out.twoSides = true;
        out.tracks.push_back(std::move(t));
        pos += block;
    }
    return !out.tracks.empty();
}

std::vector<std::uint8_t> StxImage::trackBytes(const StxTrack& t) const {
    if (!t.image.empty()) return t.image;
    std::vector<std::uint8_t> r;
    auto fill = [&](unsigned n, std::uint8_t v) { r.insert(r.end(), n, v); };
    fill(60, 0x4E);
    for (const auto& s : t.sectors) {
        fill(12, 0x00);
        const std::size_t idStart = r.size();
        fill(3, 0xA1); r.push_back(0xFE);
        r.insert(r.end(), {s.idTrack, s.idHead, s.idSector, s.idSize});
        r.push_back(std::uint8_t(s.idCrc >> 8)); r.push_back(std::uint8_t(s.idCrc));
        (void)idStart;
        fill(22, 0x4E);
        if (s.rnf()) { fill(12 + 4 + 512 + 2 + 40, 0x4E); continue; }
        fill(12, 0x00);
        const std::size_t ds = r.size();
        fill(3, 0xA1); r.push_back(s.deleted() ? 0xF8 : 0xFB);
        std::vector<std::uint8_t> d = s.data;
        for (std::size_t i = 0; i < d.size() && i < s.fuzzy.size(); ++i) d[i] &= s.fuzzy[i];
        r.insert(r.end(), d.begin(), d.end());
        std::uint16_t crc = stxCrc16(&r[ds], r.size() - ds);
        if (s.crcError()) crc ^= 0xFFFF;
        r.push_back(std::uint8_t(crc >> 8)); r.push_back(std::uint8_t(crc));
        fill(40, 0x4E);
    }
    if (r.size() < t.bytes) fill(unsigned(t.bytes - r.size()), 0x4E);
    return r;
}

}
