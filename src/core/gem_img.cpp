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
            for (int c = 0; c < 3; ++c) pal.push_back(std::uint8_t(std::min(1000, be16(data + 22 + (i * 3 + c) * 2)) * 255 / 1000));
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

std::vector<std::uint8_t> encodeGemImgMono(const RgbImage& src, int maxW, int maxH) {
    std::vector<std::uint8_t> out;
    if (src.empty()) return out;
    const RgbImage in = fitWithin(src, maxW, maxH);
    const int w = in.w, h = in.h, rowBytes = (w + 7) / 8;
    auto put16 = [&](int v) { out.push_back(std::uint8_t(v >> 8)); out.push_back(std::uint8_t(v)); };
    put16(1); put16(8); put16(1); put16(1); put16(85); put16(85); put16(w); put16(h);   // version, header words, planes, pattern length, pixel size (microns), size

    // Floyd-Steinberg on the luminance, black = 1
    std::vector<int> err0(std::size_t(w) + 2, 0), err1(std::size_t(w) + 2, 0);
    std::vector<std::uint8_t> prev;
    std::vector<std::uint8_t> row(static_cast<std::size_t>(rowBytes));
    int sameCount = 0;                                                 // lines equal to `prev` not yet written
    auto flushLine = [&](const std::vector<std::uint8_t>& l, int times) {
        if (times > 1) { out.push_back(0); out.push_back(0); out.push_back(0xFF); out.push_back(std::uint8_t(times)); }
        for (int i = 0; i < rowBytes;) {
            const std::uint8_t b = l[std::size_t(i)];
            if (b == 0x00 || b == 0xFF) {
                int n = 1; while (i + n < rowBytes && n < 127 && l[std::size_t(i + n)] == b) ++n;
                out.push_back(std::uint8_t((b ? 0x80 : 0x00) | n)); i += n;
            } else {
                int n = 1; while (i + n < rowBytes && n < 255 && l[std::size_t(i + n)] != 0x00 && l[std::size_t(i + n)] != 0xFF) ++n;
                out.push_back(0x80); out.push_back(std::uint8_t(n));
                out.insert(out.end(), l.begin() + i, l.begin() + i + n); i += n;
            }
        }
    };
    for (int y = 0; y < h; ++y) {
        std::fill(row.begin(), row.end(), std::uint8_t(0));
        std::fill(err1.begin(), err1.end(), 0);
        for (int x = 0; x < w; ++x) {
            const std::uint8_t* p = &in.rgb[(std::size_t(y) * std::size_t(w) + std::size_t(x)) * 3];
            int v = (p[0] * 299 + p[1] * 587 + p[2] * 114) / 1000 + err0[std::size_t(x) + 1] / 16;
            v = std::clamp(v, -255, 510);
            const int q = v < 128 ? 0 : 255;
            if (q == 0) row[std::size_t(x >> 3)] |= std::uint8_t(0x80 >> (x & 7));
            const int e = v - q;
            err0[std::size_t(x) + 2] += e * 7;
            err1[std::size_t(x)] += e * 3; err1[std::size_t(x) + 1] += e * 5; err1[std::size_t(x) + 2] += e;
        }
        err0.swap(err1);
        if (!prev.empty() && prev == row && sameCount < 255) { ++sameCount; continue; }
        if (!prev.empty()) flushLine(prev, sameCount);
        prev = row; sameCount = 1;
    }
    if (!prev.empty()) flushLine(prev, sameCount);
    return out;
}

}  // namespace wst
