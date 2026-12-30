#include "gem_img.h"

#include <algorithm>
#include <cstring>

namespace wst {

namespace {

// Standard GEM VDI pens 0..15 (white, black, red, green, blue, cyan, yellow, magenta, light grey, dark grey, then the dark variants).
const std::uint8_t kVdi16[16][3] = {
    {255, 255, 255}, {0, 0, 0},     {255, 0, 0},     {0, 255, 0},     {0, 0, 255},     {0, 255, 255},   {255, 255, 0},   {255, 0, 255},
    {192, 192, 192}, {128, 128, 128}, {128, 0, 0},   {0, 128, 0},     {0, 0, 128},     {0, 128, 128},   {128, 128, 0},   {128, 0, 128}};

struct Reader {
    const std::uint8_t* d; std::size_t n, pos;
    bool has(std::size_t k) const { return pos + k <= n; }
    int u8() { return d[pos++]; }
};

int be16(const std::uint8_t* p) { return (p[0] << 8) | p[1]; }

// One plane line (rowBytes bytes) from the compressed stream. Runs that overshoot the row are cut.
bool readPlaneLine(Reader& r, std::uint8_t* row, int rowBytes, int patLen) {
    int x = 0;
    while (x < rowBytes) {
        if (!r.has(1)) return false;
        const int b = r.u8();
        if (b == 0x00) {                                  // pattern run: count, then patLen bytes
            if (!r.has(1)) return false;
            const int cnt = r.u8();
            if (!r.has(std::size_t(patLen))) return false;
            const std::uint8_t* pat = r.d + r.pos; r.pos += std::size_t(patLen);
            for (int i = 0; i < cnt && x < rowBytes; ++i)
                for (int k = 0; k < patLen && x < rowBytes; ++k) row[x++] = pat[k];
        } else if (b == 0x80) {                           // literal bytes: count, then the bytes
            if (!r.has(1)) return false;
            const int cnt = r.u8();
            if (!r.has(std::size_t(cnt))) return false;
            for (int i = 0; i < cnt; ++i) { const std::uint8_t v = r.d[r.pos++]; if (x < rowBytes) row[x++] = v; }
        } else {                                          // solid run: bit 7 = colour (0x00 / 0xFF), bits 0..6 = byte count
            const std::uint8_t v = (b & 0x80) ? 0xFF : 0x00;
            for (int i = 0, cnt = b & 0x7F; i < cnt && x < rowBytes; ++i) row[x++] = v;
        }
    }
    return true;
}

}  // namespace

bool decodeGemImg(const std::uint8_t* data, std::size_t size, RgbImage& out, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (size < 16) return fail("too short");
    const int version = be16(data), headLen = be16(data + 2), planes = be16(data + 4), patLen = be16(data + 6);
    const int w = be16(data + 12), h = be16(data + 14);
    if (version != 1 || headLen < 8 || std::size_t(headLen) * 2 > size) return fail("not a GEM IMG");
    if (planes < 1 || planes > 8) return fail("unsupported number of planes");
    if (patLen < 1 || patLen > 8) return fail("bad pattern length");
    if (w < 1 || h < 1 || std::size_t(w) * std::size_t(h) > 64u * 1024u * 1024u) return fail("bad size");

    // XIMG: "XIMG", colour model (0 = RGB), then 2^planes RGB triples in 0..1000
    std::vector<std::uint8_t> pal;
    if (headLen >= 11 && std::memcmp(data + 16, "XIMG", 4) == 0 && be16(data + 20) == 0) {
        const int entries = std::min((headLen - 11) / 3, 1 << planes);
        for (int i = 0; i < entries; ++i)
            for (int c = 0; c < 3; ++c) pal.push_back(std::uint8_t((std::min(1000, be16(data + 22 + (i * 3 + c) * 2)) * 255 + 500) / 1000));
    }
    auto color = [&](int idx, std::uint8_t* px) {
        if (std::size_t(idx) * 3 + 2 < pal.size()) { px[0] = pal[idx * 3]; px[1] = pal[idx * 3 + 1]; px[2] = pal[idx * 3 + 2]; return; }
        if (planes == 1) { px[0] = px[1] = px[2] = idx ? 0 : 255; return; }
        if (idx < 16) { std::memcpy(px, kVdi16[idx], 3); return; }
        px[0] = px[1] = px[2] = std::uint8_t(255 - idx * 255 / ((1 << planes) - 1));   // no palette: grey ramp, 0 = white
    };

    const int rowBytes = (w + 7) / 8;
    Reader r{data, size, std::size_t(headLen) * 2};
    out.w = w; out.h = h; out.rgb.assign(std::size_t(w) * std::size_t(h) * 3, 255);
    std::vector<std::uint8_t> line(std::size_t(planes) * std::size_t(rowBytes));
    int y = 0;
    while (y < h) {
        int repeat = 1;
        if (r.has(4) && r.d[r.pos] == 0 && r.d[r.pos + 1] == 0 && r.d[r.pos + 2] == 0xFF) { repeat = std::max(1, int(r.d[r.pos + 3])); r.pos += 4; }
        std::fill(line.begin(), line.end(), std::uint8_t(0));
        for (int p = 0; p < planes; ++p)
            if (!readPlaneLine(r, line.data() + std::size_t(p) * std::size_t(rowBytes), rowBytes, patLen)) {
                if (y == 0) return fail("truncated data");
                return true;                                   // a cut file: keep the lines that arrived
            }
        std::uint8_t* dst = out.rgb.data() + std::size_t(y) * std::size_t(w) * 3;
        for (int x = 0; x < w; ++x) {
            int idx = 0;
            for (int p = 0; p < planes; ++p) idx |= ((line[std::size_t(p) * std::size_t(rowBytes) + std::size_t(x >> 3)] >> (7 - (x & 7))) & 1) << p;
            color(idx, dst + std::size_t(x) * 3);
        }
        for (int k = 1; k < repeat && y + k < h; ++k)
            std::memcpy(out.rgb.data() + std::size_t(y + k) * std::size_t(w) * 3, dst, std::size_t(w) * 3);
        y += repeat;
    }
    return true;
}

RgbImage fitWithin(const RgbImage& in, int maxW, int maxH) {
    if (in.empty() || (in.w <= maxW && in.h <= maxH)) return in;
    const double s = std::min(double(maxW) / in.w, double(maxH) / in.h);
    RgbImage o;
    o.w = std::max(1, int(in.w * s)); o.h = std::max(1, int(in.h * s));
    o.rgb.resize(std::size_t(o.w) * std::size_t(o.h) * 3);
    for (int y = 0; y < o.h; ++y) {
        const int y0 = int(std::int64_t(y) * in.h / o.h), y1 = std::max(y0 + 1, int(std::int64_t(y + 1) * in.h / o.h));
        for (int x = 0; x < o.w; ++x) {
            const int x0 = int(std::int64_t(x) * in.w / o.w), x1 = std::max(x0 + 1, int(std::int64_t(x + 1) * in.w / o.w));
            std::uint32_t acc[3] = {0, 0, 0};
            for (int yy = y0; yy < y1; ++yy)
                for (int xx = x0; xx < x1; ++xx)
                    for (int c = 0; c < 3; ++c) acc[c] += in.rgb[(std::size_t(yy) * std::size_t(in.w) + std::size_t(xx)) * 3 + std::size_t(c)];
            const std::uint32_t cnt = std::uint32_t((y1 - y0) * (x1 - x0));
            for (int c = 0; c < 3; ++c) o.rgb[(std::size_t(y) * std::size_t(o.w) + std::size_t(x)) * 3 + std::size_t(c)] = std::uint8_t(acc[c] / cnt);
        }
    }
    return o;
}

namespace {

struct Box { std::vector<int> bins; };   // indexes into the 5-bit histogram

// Appends one compressed scan line (all planes) preceded by the vertical-replication marker when it repeats.
void emitLine(std::vector<std::uint8_t>& out, const std::vector<std::uint8_t>& line, int planes, int rowBytes, int times) {
    if (times > 1) { out.push_back(0); out.push_back(0); out.push_back(0xFF); out.push_back(std::uint8_t(times)); }
    for (int p = 0; p < planes; ++p) {
        const std::uint8_t* l = line.data() + std::size_t(p) * std::size_t(rowBytes);
        for (int i = 0; i < rowBytes;) {
            const std::uint8_t b = l[i];
            if (b == 0x00 || b == 0xFF) {
                int n = 1; while (i + n < rowBytes && n < 127 && l[i + n] == b) ++n;
                out.push_back(std::uint8_t((b ? 0x80 : 0x00) | n)); i += n;
            } else {
                int n = 1; while (i + n < rowBytes && n < 255 && l[i + n] != 0x00 && l[i + n] != 0xFF) ++n;
                out.push_back(0x80); out.push_back(std::uint8_t(n));
                out.insert(out.end(), l + i, l + i + n); i += n;
            }
        }
    }
}

}  // namespace

std::vector<std::uint8_t> encodeGemImg(const RgbImage& src, int maxW, int maxH) {
    std::vector<std::uint8_t> out;
    if (src.empty()) return out;
    const RgbImage in = fitWithin(src, maxW, maxH);
    const int w = in.w, h = in.h, rowBytes = (w + 7) / 8;
    const std::size_t npx = std::size_t(w) * std::size_t(h);
    auto key = [&](std::size_t i) { return (std::uint32_t(in.rgb[i * 3]) << 16) | (std::uint32_t(in.rgb[i * 3 + 1]) << 8) | in.rgb[i * 3 + 2]; };

    // Palette: every colour of the picture when there are 256 or fewer, else a median-cut of a 5-bit histogram.
    std::vector<std::uint32_t> pal;
    for (std::size_t i = 0; i < npx && pal.size() <= 256; ++i) {
        const std::uint32_t k = key(i);
        if (std::find(pal.begin(), pal.end(), k) == pal.end()) pal.push_back(k);
    }
    const bool exact = pal.size() <= 256;
    std::vector<std::uint8_t> index(npx);
    if (exact) {
        std::sort(pal.begin(), pal.end());
        for (std::size_t i = 0; i < npx; ++i) index[i] = std::uint8_t(std::lower_bound(pal.begin(), pal.end(), key(i)) - pal.begin());
    } else {
        struct Bin { std::uint32_t n = 0, r = 0, g = 0, b = 0; };
        std::vector<Bin> hist(32768);
        auto bin = [&](std::size_t i) { return (in.rgb[i * 3] >> 3) << 10 | (in.rgb[i * 3 + 1] >> 3) << 5 | (in.rgb[i * 3 + 2] >> 3); };
        for (std::size_t i = 0; i < npx; ++i) { Bin& b = hist[std::size_t(bin(i))]; ++b.n; b.r += in.rgb[i * 3]; b.g += in.rgb[i * 3 + 1]; b.b += in.rgb[i * 3 + 2]; }
        std::vector<Box> boxes(1);
        for (int i = 0; i < 32768; ++i) if (hist[std::size_t(i)].n) boxes[0].bins.push_back(i);
        auto chan = [](int bn, int c) { return c == 0 ? (bn >> 10) & 31 : c == 1 ? (bn >> 5) & 31 : bn & 31; };
        while (boxes.size() < 256) {
            std::size_t best = 0, bestScore = 0; int bestC = 0;
            for (std::size_t k = 0; k < boxes.size(); ++k) {
                if (boxes[k].bins.size() < 2) continue;
                std::size_t pop = 0; int lo[3] = {31, 31, 31}, hi[3] = {0, 0, 0};
                for (int bn : boxes[k].bins) { pop += hist[std::size_t(bn)].n; for (int c = 0; c < 3; ++c) { lo[c] = std::min(lo[c], chan(bn, c)); hi[c] = std::max(hi[c], chan(bn, c)); } }
                for (int c = 0; c < 3; ++c) { const std::size_t score = pop * std::size_t(hi[c] - lo[c] + 1); if (score > bestScore) { bestScore = score; best = k; bestC = c; } }
            }
            if (bestScore == 0) break;
            auto& bs = boxes[best].bins;
            std::sort(bs.begin(), bs.end(), [&](int a, int b) { return chan(a, bestC) < chan(b, bestC); });
            std::size_t total = 0; for (int bn : bs) total += hist[std::size_t(bn)].n;
            std::size_t acc = 0, cut = 1;
            for (std::size_t j = 0; j < bs.size(); ++j) { acc += hist[std::size_t(bs[j])].n; if (acc * 2 >= total) { cut = std::min(j + 1, bs.size() - 1); break; } }
            Box nb; nb.bins.assign(bs.begin() + std::ptrdiff_t(cut), bs.end()); bs.resize(cut);
            boxes.push_back(std::move(nb));
        }
        pal.clear();
        std::vector<std::uint8_t> binToIdx(32768, 0);
        for (std::size_t k = 0; k < boxes.size(); ++k) {
            std::uint64_t n = 0, r = 0, g = 0, b = 0;
            for (int bn : boxes[k].bins) { const Bin& e = hist[std::size_t(bn)]; n += e.n; r += e.r; g += e.g; b += e.b; binToIdx[std::size_t(bn)] = std::uint8_t(k); }
            pal.push_back(n ? (std::uint32_t(r / n) << 16) | (std::uint32_t(g / n) << 8) | std::uint32_t(b / n) : 0);
        }
        for (std::size_t i = 0; i < npx; ++i) index[i] = binToIdx[std::size_t(bin(i))];
    }

    const int planes = pal.size() <= 2 ? 1 : pal.size() <= 4 ? 2 : pal.size() <= 16 ? 4 : 8;
    pal.resize(std::size_t(1) << planes, 0xFFFFFF);                     // unused entries: white
    auto luma = [](std::uint32_t c) { return int(((c >> 16) & 255) * 299 + ((c >> 8) & 255) * 587 + (c & 255) * 114); };
    if (planes == 1 && luma(pal[0]) < luma(pal[1])) { std::swap(pal[0], pal[1]); for (auto& v : index) v ^= 1; }   // 1 = the darker colour, as in a plain IMG
    const bool plainBw = planes == 1 && pal[0] == 0xFFFFFF && pal[1] == 0x000000;

    auto put16 = [&](int v) { out.push_back(std::uint8_t(v >> 8)); out.push_back(std::uint8_t(v)); };
    const int headWords = plainBw ? 8 : 11 + 3 * (1 << planes);
    put16(1); put16(headWords); put16(planes); put16(1); put16(85); put16(85); put16(w); put16(h);   // version, header words, planes, pattern length, pixel size (microns), size
    if (!plainBw) {
        out.insert(out.end(), {'X', 'I', 'M', 'G'}); put16(0);          // colour model: RGB
        for (std::uint32_t c : pal) for (int s = 16; s >= 0; s -= 8) put16((int((c >> s) & 255) * 1000 + 127) / 255);
    }

    std::vector<std::uint8_t> prev, line(std::size_t(planes) * std::size_t(rowBytes));
    int same = 0;
    for (int y = 0; y < h; ++y) {
        std::fill(line.begin(), line.end(), std::uint8_t(0));
        for (int x = 0; x < w; ++x) {
            const int idx = index[std::size_t(y) * std::size_t(w) + std::size_t(x)];
            for (int p = 0; p < planes; ++p) if ((idx >> p) & 1) line[std::size_t(p) * std::size_t(rowBytes) + std::size_t(x >> 3)] |= std::uint8_t(0x80 >> (x & 7));
        }
        if (!prev.empty() && prev == line && same < 255) { ++same; continue; }
        if (!prev.empty()) emitLine(out, prev, planes, rowBytes, same);
        prev = line; same = 1;
    }
    if (!prev.empty()) emitLine(out, prev, planes, rowBytes, same);
    return out;
}

}  // namespace wst
