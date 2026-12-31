#include "image_games.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>

#include "fat_image.h"
#include "library.h"

namespace wst {
namespace fs = std::filesystem;

namespace {
std::string lower(std::string s) { for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c))); return s; }
std::string trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n' || s.back() == '\t' || s.back() == 0)) s.pop_back();
    std::size_t i = 0;
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    return s.substr(i);
}
// The game list is in the Atari ST character set; the rest of the program (JSON, web page) is UTF-8.
std::string atariToUtf8(const std::string& s) {
    static const unsigned short hi[64] = {0xC7,0xFC,0xE9,0xE2,0xE4,0xE0,0xE5,0xE7,0xEA,0xEB,0xE8,0xEF,0xEE,0xEC,0xC4,0xC5,0xC9,0xE6,0xC6,0xF4,0xF6,0xF2,0xFB,0xF9,0xFF,0xD6,0xDC,0xA2,0xA3,0xA5,0xDF,0x192,
                                          0xE1,0xED,0xF3,0xFA,0xF1,0xD1,0xAA,0xBA,0xBF,0x2310,0xAC,0xBD,0xBC,0xA1,0xAB,0xBB,0xE3,0xF5,0xD8,0xF8,0x153,0x152,0xC0,0xC3,0xD5,0xA8,0xB4,0x2020,0xB6,0xA9,0xAE,0x2122};
    std::string o;
    for (unsigned char c : s) {
        if (c < 0x80) { if (c >= 0x20) o += static_cast<char>(c); }
        else if (c < 0xC0) {
            const unsigned cp = hi[c - 0x80];
            if (cp < 0x800) { o += static_cast<char>(0xC0 | (cp >> 6)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
            else { o += static_cast<char>(0xE0 | (cp >> 12)); o += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); o += static_cast<char>(0x80 | (cp & 0x3F)); }
        } else o += '?';
    }
    return o;
}
bool isProgram(const std::string& name) {
    const auto dot = name.rfind('.');
    if (dot == std::string::npos) return false;
    const std::string e = lower(name.substr(dot));
    return e == ".prg" || e == ".app" || e == ".tos" || e == ".ttp";
}
bool naturalCmp(const std::string& a, const std::string& b) {          // case-insensitive, digit runs compared as numbers
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (std::isdigit(static_cast<unsigned char>(a[i])) && std::isdigit(static_cast<unsigned char>(b[j]))) {
            std::size_t ie = i, je = j;
            while (ie < a.size() && std::isdigit(static_cast<unsigned char>(a[ie]))) ++ie;
            while (je < b.size() && std::isdigit(static_cast<unsigned char>(b[je]))) ++je;
            const std::string x = a.substr(i, ie - i), y = b.substr(j, je - j);
            const auto xs = x.find_first_not_of('0'), ys = y.find_first_not_of('0');
            const std::string xt = xs == std::string::npos ? "" : x.substr(xs), yt = ys == std::string::npos ? "" : y.substr(ys);
            if (xt.size() != yt.size()) return xt.size() < yt.size();
            if (xt != yt) return xt < yt;
            i = ie; j = je;
        } else {
            const int ca = std::tolower(static_cast<unsigned char>(a[i])), cb = std::tolower(static_cast<unsigned char>(b[j]));
            if (ca != cb) return ca < cb;
            ++i; ++j;
        }
    }
    return a.size() - i < b.size() - j;
}
}

bool imageParseAkaLine(const std::string& line, std::string& alt, unsigned& part, std::string& dir) {
    std::string t, n;
    if (!imageParseListLine(line, t, part, dir, &n)) return false;
    alt = t;
    return true;
}

bool imageParseListLine(const std::string& line, std::string& title, unsigned& part, std::string& dir, std::string* notes) {
    if (notes) notes->clear();
    const auto star = line.rfind('*');
    if (star == std::string::npos || star + 3 >= line.size() || line[star + 2] != ':' || !std::isalpha(static_cast<unsigned char>(line[star + 1]))) return false;
    const int letter = std::toupper(static_cast<unsigned char>(line[star + 1])) - 'A';
    if (letter < 2) return false;                                           // A:, B: are floppies
    part = static_cast<unsigned>(letter - 2);
    std::string path = trim(line.substr(star + 3));
    for (auto& c : path) if (c == '\\') c = '/';
    while (path.size() > 1 && path.back() == '/') path.pop_back();
    if (path.empty() || path[0] != '/') path.insert(path.begin(), '/');
    dir = path;
    std::string t = line.substr(0, star);
    if (const auto caret = t.find('^'); caret != std::string::npos) {                      // "^C M KE": five slots (Colour, Black and white, Mouse, Joystick, Keyboard), then a category code
        if (notes) {
            const std::string f = t.substr(caret + 1);
            static const char* names[5] = {"Colour", "Monochrome", "Mouse", "Joystick", "Keyboard"};
            static const char keys[5] = {'C', 'B', 'M', 'J', 'K'};
            std::string n;
            for (int i = 0; i < 5 && i < static_cast<int>(f.size()); ++i) if (f[i] == keys[i]) n += (n.empty() ? "" : ", ") + std::string(names[i]);
            *notes = n;
        }
        t.resize(caret);
    }
    title = trim(atariToUtf8(t));
    return !title.empty() && dir.size() > 1;
}

bool imageGames(const std::string& image, std::vector<ImageGame>& out, std::string& err, const std::atomic<bool>* cancel, const std::function<void(unsigned, unsigned)>& step) {
    out.clear();
    FatImage fi;
    if (!fi.open(image, false, err)) return false;
    if (!fi.mount(0, err)) return false;
    std::vector<std::uint8_t> raw;
    std::string e2;
    if (!fi.readFile("/GAMELIST.TXT", raw, e2) && !fi.readFile("/NEWLIST.TXT", raw, e2)) { err = "no GAMELIST.TXT in the first partition"; return false; }
    std::map<unsigned, std::vector<ImageGame>> byPart;
    std::size_t i = 0;
    unsigned total = 0;
    while (i < raw.size()) {
        std::size_t j = i;
        while (j < raw.size() && raw[j] != '\n') ++j;
        ImageGame g; std::string t, d; unsigned p = 0;
        std::string nt;
        if (imageParseListLine(std::string(raw.begin() + static_cast<std::ptrdiff_t>(i), raw.begin() + static_cast<std::ptrdiff_t>(j)), t, p, d, &nt)) { g.title = t; g.part = p; g.dir = d; g.notes = nt; byPart[p].push_back(std::move(g)); ++total; }
        i = j + 1;
    }
    std::map<std::string, std::vector<std::string>> aka;                                  // "part:DIR" (upper case) -> other names
    {
        std::vector<std::uint8_t> ar; std::string ea;
        if (fi.readFile("/AKAGAMS.TXT", ar, ea)) {
            std::size_t a = 0;
            while (a < ar.size()) {
                std::size_t b = a;
                while (b < ar.size() && ar[b] != '\n') ++b;
                std::string alt, d; unsigned p = 0;
                if (imageParseAkaLine(std::string(ar.begin() + static_cast<std::ptrdiff_t>(a), ar.begin() + static_cast<std::ptrdiff_t>(b)), alt, p, d)) {
                    std::string k = std::to_string(p) + ":" + d; for (auto& ch : k) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                    aka[k].push_back(alt);
                }
                a = b + 1;
            }
        }
    }
    unsigned checked = 0;
    for (auto& [part, games] : byPart) {
        std::string em;
        if (!fi.mount(part, em)) { checked += static_cast<unsigned>(games.size()); if (step) step(checked, total); continue; }
        for (ImageGame& g : games) {
            if (cancel && cancel->load()) { out.clear(); return false; }
            ++checked;
            std::vector<FatEntry> kids;
            std::string el;
            if (fi.list(g.dir, kids, el)) {
                for (const auto& k : kids) if (!k.dir && isProgram(k.name)) g.programs.push_back(k.name);
                if (g.programs.empty())
                    for (const auto& k : kids) {
                        if (!k.dir || k.name == "." || k.name == "..") continue;
                        std::vector<FatEntry> sub;
                        if (fi.list(g.dir + "/" + k.name, sub, el)) for (const auto& s : sub) if (!s.dir && isProgram(s.name)) g.programs.push_back(k.name + "/" + s.name);
                    }
                const std::string base = lower(fs::path(g.dir).filename().string());
                std::sort(g.programs.begin(), g.programs.end(), [&](const std::string& a, const std::string& b) {
                    const std::string sa = lower(fs::path(a).stem().string()), sb = lower(fs::path(b).stem().string());
                    const int ra = sa == "runme" ? 0 : sa == base ? 1 : 2, rb = sb == "runme" ? 0 : sb == base ? 1 : 2;      // the collection'"'"'s own starter first
                    return ra != rb ? ra < rb : naturalCmp(a, b);
                });
                if (g.programs.size() > 8) g.programs.resize(8);
                {
                    std::string k = std::to_string(g.part) + ":" + g.dir; for (auto& ch : k) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
                    const auto ai = aka.find(k);
                    if (ai != aka.end()) for (const auto& a : ai->second) if (a != g.title) g.alts.push_back(a);
                }
                if (!g.programs.empty()) out.push_back(g);
            }
            if (step && (checked % 25 == 0 || checked == total)) step(checked, total);
        }
    }
    std::sort(out.begin(), out.end(), [](const ImageGame& a, const ImageGame& b) { return naturalCmp(a.title, b.title); });
    return true;
}

std::string imageSpec(const std::string& image, unsigned part, const std::string& dir, const std::string& starter) {
    return image + "|" + std::to_string(part) + ":" + dir + "|" + starter;
}

bool imageSplitSpec(const std::string& spec, std::string& image, unsigned& part, std::string& dir, std::string& starter) {
    const auto b1 = spec.find('|');
    if (b1 == std::string::npos) return false;
    const std::string img = spec.substr(0, b1), l = lower(img);
    const bool hd = [&] { for (const char* e : {".img", ".hd", ".hdf", ".vhd"}) { const std::string x = e; if (l.size() > x.size() && l.compare(l.size() - x.size(), x.size(), x) == 0) return true; } return false; }();
    if (!hd) return false;
    const auto b2 = spec.find('|', b1 + 1);
    if (b2 == std::string::npos) return false;
    const std::string mid = spec.substr(b1 + 1, b2 - b1 - 1);
    const auto colon = mid.find(':');
    if (colon == std::string::npos || colon == 0 || mid.size() <= colon + 1 || mid[colon + 1] != '/') return false;
    for (std::size_t k = 0; k < colon; ++k) if (!std::isdigit(static_cast<unsigned char>(mid[k]))) return false;
    image = img; part = static_cast<unsigned>(std::stoul(mid.substr(0, colon))); dir = mid.substr(colon + 1); starter = spec.substr(b2 + 1);
    return !starter.empty();
}

namespace {
bool extractDir(FatImage& fi, const std::string& dir, const fs::path& dest, std::uint64_t& left, std::string& err, int depth) {
    if (depth > 12) { err = "folders nested too deeply"; return false; }
    std::vector<FatEntry> kids;
    if (!fi.list(dir, kids, err)) return false;
    std::error_code ec;
    fs::create_directories(dest, ec);
    for (const auto& k : kids) {
        if (k.name == "." || k.name == "..") continue;
        if (k.dir) { if (!extractDir(fi, dir + "/" + k.name, dest / k.name, left, err, depth + 1)) return false; continue; }
        if (k.size > left) { err = "the folder is larger than the limit"; return false; }
        left -= k.size;
        std::vector<std::uint8_t> data;
        if (!fi.readFile(dir + "/" + k.name, data, err)) return false;
        std::ofstream o(dest / k.name, std::ios::binary | std::ios::trunc);
        o.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!o) { err = "cannot write " + (dest / k.name).string(); return false; }
    }
    return true;
}
}

bool imageExtractFolder(const std::string& image, unsigned part, const std::string& dir, const fs::path& dest, std::uint64_t maxBytes, std::string& err) {
    FatImage fi;
    if (!fi.open(image, false, err) || !fi.mount(part, err)) return false;
    std::uint64_t left = maxBytes;
    return extractDir(fi, dir, dest, left, err, 0);
}

}

