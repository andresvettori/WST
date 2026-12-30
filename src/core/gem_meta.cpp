#include "gem_meta.h"

namespace wst {

bool parseGemMeta(const std::uint8_t* d, std::size_t n, GemMeta& out, std::string* err) {
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    auto w = [&](std::size_t i) { return std::int16_t(std::uint16_t(d[i * 2] | (d[i * 2 + 1] << 8))); };
    const std::size_t words = n / 2;
    if (words < 8 || w(0) != -1) return fail("not a GEM metafile");
    const std::size_t hl = std::size_t(std::uint16_t(w(1)));
    if (hl < 8 || hl > words) return fail("bad header length");
    out = GemMeta{};
    out.version = w(2); out.coords = w(3);
    out.xmin = w(4); out.ymin = w(5); out.xmax = w(6); out.ymax = w(7);
    if (hl > 9) { out.xpage = w(8); out.ypage = w(9); }
    if (hl > 13) { out.xminc = w(10); out.yminc = w(11); out.xmaxc = w(12); out.ymaxc = w(13); }
    if (hl > 14) out.flags = w(14);
    std::size_t i = hl;
    while (i + 4 <= words && out.recs.size() < 1000000) {
        const int op = w(i);
        if (op == -1) break;
        const std::size_t np = std::size_t(std::uint16_t(w(i + 1))), ni = std::size_t(std::uint16_t(w(i + 2)));
        if (i + 4 + np * 2 + ni > words) break;                       // cut record
        GemRecord r; r.op = op; r.sub = w(i + 3);
        for (std::size_t k = 0; k < np * 2; ++k) r.pts.push_back(w(i + 4 + k));
        for (std::size_t k = 0; k < ni; ++k) r.ints.push_back(w(i + 4 + np * 2 + k));
        out.recs.push_back(std::move(r));
        i += 4 + np * 2 + ni;
    }
    return true;
}

std::string gemMetaBitmapName(const GemMeta& m) {
    for (const auto& r : m.recs)
        if (r.op == 5 && r.sub == 23 && r.ints.size() > 5) {          // escape 23: 2 points (extents), then aspect, 2 scaling, 2 alignment and the file name as integers
            std::string s;
            for (std::size_t k = 5; k < r.ints.size(); ++k) if (r.ints[k] > 0 && r.ints[k] < 256) s.push_back(char(r.ints[k]));
            return s;
        }
    return {};
}

bool gemMetaHasDrawing(const GemMeta& m) {
    for (const auto& r : m.recs)
        switch (r.op) {
        case 6: case 7: case 8: case 9: case 10: case 11: case 114: case 103: return true;
        default: break;
        }
    return false;
}

}  // namespace wst
