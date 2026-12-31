#include "zip_archive.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <iterator>

namespace wst {
namespace {

std::uint16_t rd16(const std::uint8_t* p) { return std::uint16_t(p[0] | (p[1] << 8)); }
std::uint32_t rd32(const std::uint8_t* p) { return std::uint32_t(p[0]) | (std::uint32_t(p[1]) << 8) | (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24); }

std::uint32_t crc32Impl(const std::uint8_t* d, std::size_t n) {
    static const auto table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) { std::uint32_t c = i; for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
        return t;
    }();
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) c = table[(c ^ d[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

struct Bits {
    const std::uint8_t* p; std::size_t n, pos = 0; std::uint32_t buf = 0; int cnt = 0; bool bad = false;
    std::uint32_t get(int k) {
        while (cnt < k) { if (pos >= n) { bad = true; return 0; } buf |= std::uint32_t(p[pos++]) << cnt; cnt += 8; }
        const std::uint32_t v = buf & ((1u << k) - 1u); buf >>= k; cnt -= k; return v;
    }
};

struct Huff {
    std::uint16_t count[16] = {}, symbol[288] = {};
    bool build(const std::uint8_t* len, int n) {
        std::memset(count, 0, sizeof count);
        for (int i = 0; i < n; ++i) count[len[i]]++;
        count[0] = 0;
        int left = 1;
        for (int l = 1; l < 16; ++l) { left <<= 1; left -= count[l]; if (left < 0) return false; }
        std::uint16_t offs[16]; offs[1] = 0;
        for (int l = 1; l < 15; ++l) offs[l + 1] = std::uint16_t(offs[l] + count[l]);
        for (int i = 0; i < n; ++i) if (len[i]) symbol[offs[len[i]]++] = std::uint16_t(i);
        return true;
    }
    int decode(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; ++l) {
            code |= int(b.get(1)); if (b.bad) return -1;
            const int c = count[l];
            if (code - c < first) return symbol[index + (code - first)];
            index += c; first += c; first <<= 1; code <<= 1;
        }
        return -1;
    }
};

} // namespace

bool inflateRaw(const std::uint8_t* in, std::size_t inSize, std::vector<std::uint8_t>& out, std::size_t expected) {
    static const std::uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const std::uint8_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const std::uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const std::uint8_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    out.clear(); out.reserve(expected);
    Bits b{in, inSize};
    for (bool last = false; !last;) {
        last = b.get(1) != 0;
        const std::uint32_t type = b.get(2);
        if (b.bad) return false;
        if (type == 0) {
            b.buf = 0; b.cnt = 0;                                   // stored block: byte aligned
            if (b.pos + 4 > b.n) return false;
            const std::uint16_t len = rd16(b.p + b.pos), nlen = rd16(b.p + b.pos + 2); b.pos += 4;
            if (std::uint16_t(~nlen) != len || b.pos + len > b.n) return false;
            out.insert(out.end(), b.p + b.pos, b.p + b.pos + len); b.pos += len;
        } else if (type == 1 || type == 2) {
            Huff lit, dist;
            if (type == 1) {
                std::uint8_t l[288]; for (int i = 0; i < 144; ++i) l[i] = 8; for (int i = 144; i < 256; ++i) l[i] = 9; for (int i = 256; i < 280; ++i) l[i] = 7; for (int i = 280; i < 288; ++i) l[i] = 8;
                lit.build(l, 288);
                std::uint8_t d[30]; for (auto& x : d) x = 5; dist.build(d, 30);
            } else {
                const int nlen = int(b.get(5)) + 257, ndist = int(b.get(5)) + 1, ncode = int(b.get(4)) + 4;
                if (b.bad || nlen > 286 || ndist > 30) return false;
                static const std::uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                std::uint8_t lens[320] = {};
                for (int i = 0; i < ncode; ++i) lens[order[i]] = std::uint8_t(b.get(3));
                Huff cl; if (!cl.build(lens, 19)) return false;
                std::uint8_t all[320] = {};
                for (int i = 0; i < nlen + ndist;) {
                    const int s = cl.decode(b); if (s < 0) return false;
                    if (s < 16) all[i++] = std::uint8_t(s);
                    else {
                        int rep, val = 0;
                        if (s == 16) { if (i == 0) return false; val = all[i - 1]; rep = 3 + int(b.get(2)); }
                        else if (s == 17) rep = 3 + int(b.get(3)); else rep = 11 + int(b.get(7));
                        if (b.bad || i + rep > nlen + ndist) return false;
                        while (rep--) all[i++] = std::uint8_t(val);
                    }
                }
                if (!lit.build(all, nlen) || !dist.build(all + nlen, ndist)) return false;
            }
            for (;;) {
                const int s = lit.decode(b); if (s < 0) return false;
                if (s < 256) out.push_back(std::uint8_t(s));
                else if (s == 256) break;
                else {
                    const int li = s - 257; if (li >= 29) return false;
                    const int len = lbase[li] + int(b.get(lext[li]));
                    const int ds = dist.decode(b); if (ds < 0 || ds >= 30) return false;
                    const std::size_t d = dbase[ds] + b.get(dext[ds]);
                    if (b.bad || d > out.size()) return false;
                    for (int k = 0; k < len; ++k) out.push_back(out[out.size() - d]);
                }
                if (out.size() > expected + 65536) return false;     // corrupt or a bomb
            }
        } else return false;
    }
    return true;
}

static bool parseCd(const std::uint8_t* z, std::size_t zsize, std::size_t p, unsigned n, std::vector<ZipEntry>& out) {
    for (unsigned i = 0; i < n; ++i) {
        if (p + 46 > zsize || rd32(&z[p]) != 0x02014B50u) return false;
        ZipEntry e;
        const std::uint16_t flags = rd16(&z[p + 8]);
        e.method = rd16(&z[p + 10]); e.crc = rd32(&z[p + 16]); e.csize = rd32(&z[p + 20]); e.usize = rd32(&z[p + 24]);
        const std::size_t nl = rd16(&z[p + 28]), xl = rd16(&z[p + 30]), cl = rd16(&z[p + 32]);
        e.offset = rd32(&z[p + 42]);
        if (p + 46 + nl + xl + cl > zsize) return false;
        e.name.assign(reinterpret_cast<const char*>(&z[p + 46]), nl);
        for (auto& c : e.name) if (c == '\\') c = '/';
        p += 46 + nl + xl + cl;
        if (flags & 1) continue;                                        // encrypted: ignored
        if (!e.name.empty() && e.name.back() != '/') out.push_back(std::move(e));
    }
    return true;
}

bool zipList(const std::vector<std::uint8_t>& z, std::vector<ZipEntry>& out) {
    out.clear();
    if (z.size() < 22) return false;
    std::size_t eocd = std::string::npos;
    for (std::size_t i = z.size() - 22 + 1; i-- > 0 && z.size() - i <= 22 + 65535;)
        if (rd32(&z[i]) == 0x06054B50u) { eocd = i; break; }
    if (eocd == std::string::npos) return false;
    return parseCd(z.data(), z.size(), rd32(&z[eocd + 16]), rd16(&z[eocd + 10]), out);
}

bool zipExtract(const std::vector<std::uint8_t>& z, const ZipEntry& e, std::vector<std::uint8_t>& out) {
    const std::size_t p = e.offset;
    if (p + 30 > z.size() || rd32(&z[p]) != 0x04034B50u) return false;
    const std::size_t data = p + 30 + rd16(&z[p + 26]) + rd16(&z[p + 28]);
    if (data + e.csize > z.size() || e.usize > (256u << 20)) return false;
    if (e.method == 0) out.assign(z.begin() + std::ptrdiff_t(data), z.begin() + std::ptrdiff_t(data + e.csize));
    else if (e.method == 8) { if (!inflateRaw(&z[data], e.csize, out, e.usize)) return false; }
    else return false;
    return out.size() == e.usize && zipCrc32(out.data(), out.size()) == e.crc;
}

namespace {

bool slurp(const std::string& p, std::vector<std::uint8_t>& v) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    v.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

std::string lower(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

bool isDiskName(const std::string& n) {
    const std::string l = lower(n);
    if (l.rfind("__macosx/", 0) == 0 || l.find("/._") != std::string::npos || l.rfind("._", 0) == 0) return false;
    const auto dot = l.rfind('.');
    if (dot == std::string::npos) return false;
    const std::string e = l.substr(dot);
    return e == ".st" || e == ".msa" || e == ".stx";
}

bool naturalLess(const std::string& a, const std::string& b) {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) && std::isdigit(static_cast<unsigned char>(b[j]))) {
            std::size_t i2 = i, j2 = j;
            while (i2 < a.size() && std::isdigit(static_cast<unsigned char>(a[i2]))) ++i2;
            while (j2 < b.size() && std::isdigit(static_cast<unsigned char>(b[j2]))) ++j2;
            const std::string x = a.substr(i, i2 - i), y = b.substr(j, j2 - j);
            std::size_t xs = x.find_first_not_of('0'), ys = y.find_first_not_of('0');
            const std::string xt = xs == std::string::npos ? "" : x.substr(xs), yt = ys == std::string::npos ? "" : y.substr(ys);
            if (xt.size() != yt.size()) return xt.size() < yt.size();
            if (xt != yt) return xt < yt;
            i = i2; j = j2;
        } else {
            const char ca = char(std::tolower(static_cast<unsigned char>(a[i]))), cb = char(std::tolower(static_cast<unsigned char>(b[j])));
            if (ca != cb) return ca < cb;
            ++i; ++j;
        }
    }
    return a.size() - i < b.size() - j;
}

} // namespace

bool isZipFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    char m[4] = {};
    return in.read(m, 4) && m[0] == 'P' && m[1] == 'K' && ((m[2] == 3 && m[3] == 4) || (m[2] == 5 && m[3] == 6));
}

bool splitZipPath(const std::string& path, std::string& archive, std::string& entry) {
    const auto bar = path.find('|');
    if (bar != std::string::npos) { archive = path.substr(0, bar); entry = path.substr(bar + 1); return true; }
    archive = path; entry.clear();
    const std::string l = lower(path);
    return l.size() > 4 && l.compare(l.size() - 4, 4, ".zip") == 0;
}

std::vector<std::string> zipDiskNames(const std::string& archive) {
    std::vector<std::string> names;
    std::vector<ZipEntry> es;
    if (!zipListFile(archive, es)) return names;
    for (const auto& e : es) if (isDiskName(e.name)) names.push_back(e.name);
    std::sort(names.begin(), names.end(), naturalLess);
    return names;
}

bool readImageBytes(const std::string& path, std::vector<std::uint8_t>& bytes) {
    std::string archive, entry;
    if (!splitZipPath(path, archive, entry)) return slurp(path, bytes);
    std::vector<std::uint8_t> z; std::vector<ZipEntry> es;
    if (!slurp(archive, z) || !zipList(z, es)) return false;
    if (entry.empty()) {
        std::vector<std::string> names;
        for (const auto& e : es) if (isDiskName(e.name)) names.push_back(e.name);
        if (names.empty()) return false;
        entry = *std::min_element(names.begin(), names.end(), naturalLess);
    }
    for (const auto& e : es) if (e.name == entry) return zipExtract(z, e, bytes);
    return false;
}

} // namespace wst

namespace wst {
std::uint32_t zipCrc32(const std::uint8_t* d, std::size_t n) { return crc32Impl(d, n); }
}

#include <filesystem>
namespace wst {

bool isProgramName(const std::string& n) {
    std::string l = n; for (auto& c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    if (l.rfind("__macosx/", 0) == 0 || l.find("/._") != std::string::npos || l.rfind("._", 0) == 0) return false;
    const auto dot = l.rfind('.');
    if (dot == std::string::npos) return false;
    const std::string e = l.substr(dot);
    return e == ".prg" || e == ".app" || e == ".tos" || e == ".ttp";
}

std::vector<std::string> zipProgramNames(const std::string& archive) {
    std::vector<std::string> names;
    std::vector<ZipEntry> es;
    if (!zipListFile(archive, es)) return names;
    for (const auto& e : es) if (isProgramName(e.name)) names.push_back(e.name);
    std::string stem = std::filesystem::path(archive).stem().string(); for (auto& c : stem) c = char(std::tolower(static_cast<unsigned char>(c)));
    auto depth = [](const std::string& s) { return std::count(s.begin(), s.end(), '/'); };
    auto sameStem = [&](const std::string& s) { std::string b = std::filesystem::path(s).stem().string(); for (auto& c : b) c = char(std::tolower(static_cast<unsigned char>(c))); return b == stem; };
    std::stable_sort(names.begin(), names.end(), [&](const std::string& a, const std::string& b) {
        if (depth(a) != depth(b)) return depth(a) < depth(b);
        if (sameStem(a) != sameStem(b)) return sameStem(a);
        return naturalLess(a, b);
    });
    return names;
}

bool zipExtractAll(const std::string& archive, const std::string& destDir, std::string& err) {
    namespace fs = std::filesystem;
    err.clear();
    std::vector<std::uint8_t> z; std::vector<ZipEntry> es;
    if (!slurp(archive, z) || !zipList(z, es)) { err = "cannot read the ZIP archive"; return false; }
    std::error_code ec;
    fs::create_directories(destDir, ec);
    for (const auto& e : es) {
        const fs::path rel = fs::path(e.name).lexically_normal();
        bool bad = rel.empty() || rel.is_absolute() || rel.has_root_name() || rel.has_root_directory();
        for (const auto& part : rel) if (part == ".." || part.string().find(':') != std::string::npos) bad = true;
        if (bad) { err = "unsafe name in the ZIP: " + e.name; return false; }
        std::vector<std::uint8_t> data;
        if (!zipExtract(z, e, data)) { err = "cannot extract " + e.name; return false; }
        const fs::path out = fs::path(destDir) / rel;
        fs::create_directories(out.parent_path(), ec);
        std::ofstream f(out, std::ios::binary | std::ios::trunc);
        if (!f) { err = "cannot write " + out.string(); return false; }
        f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        if (!f) { err = "cannot write " + out.string(); return false; }
    }
    return true;
}

} // namespace wst

namespace wst {

bool zipListFile(const std::string& path, std::vector<ZipEntry>& out) {
    out.clear();
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    const std::uint64_t size = std::uint64_t(in.tellg());
    if (size < 22 || size > 0xFFFFFFFFull) return false;
    const std::uint64_t tail = std::min<std::uint64_t>(size, 22 + 65535);
    std::vector<std::uint8_t> t(static_cast<std::size_t>(tail));
    in.seekg(std::streamoff(size - tail));
    if (!in.read(reinterpret_cast<char*>(t.data()), std::streamsize(tail))) return false;
    std::size_t e = std::string::npos;
    for (std::size_t i = t.size() - 22 + 1; i-- > 0;) if (rd32(&t[i]) == 0x06054B50u) { e = i; break; }
    if (e == std::string::npos) return false;
    const std::uint32_t cdSize = rd32(&t[e + 12]), cdOff = rd32(&t[e + 16]);
    if (std::uint64_t(cdOff) + cdSize > size || cdSize > (64u << 20)) return false;
    const unsigned n = rd16(&t[e + 10]);
    std::vector<std::uint8_t> cd(cdSize);
    in.seekg(std::streamoff(cdOff));
    if (cdSize && !in.read(reinterpret_cast<char*>(cd.data()), std::streamsize(cdSize))) return false;
    return parseCd(cd.data(), cd.size(), 0, n, out);
}

}
