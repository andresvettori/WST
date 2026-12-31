#include "gemdos_bridge.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <set>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace wst {
namespace fs = std::filesystem;

namespace {

constexpr std::uint32_t kCartBase = 0xFA0000;
constexpr std::uint32_t kCartInit = 0x28, kCartTrap1 = 0x50, kCartRte = 0x52, kCartPexec = 0x54;
constexpr std::uint32_t kCartPexecLoad = 0x68, kCartPexecFail = 0x6A, kCartTrap2 = 0x86, kCartSize = 0x88;

// GEMDOS errors
constexpr std::int32_t E_OK = 0, EFILNF = -33, EPTHNF = -34, ENHNDL = -35, EACCDN = -36, EIHNDL = -37,
                       ENSMEM = -39, EIMBA = -40, ENMFIL = -49, EPLFMT = -66, EWRPRO = -13, E_RANGE = -64, EDRIVE = -46;

// TOS system variables / basepage
constexpr std::uint32_t SV_TRAP1 = 0x84, SV_TRAP2 = 0x88, SV_BOOTDEV = 0x446, SV_DRVBITS = 0x4C2, SV_SYSBASE = 0x4F2;
constexpr std::uint32_t BP_HITPA = 0x04, BP_TBASE = 0x08, BP_TLEN = 0x0C, BP_DBASE = 0x10, BP_DLEN = 0x14,
                        BP_BBASE = 0x18, BP_BLEN = 0x1C, BP_DTA = 0x20, BP_DEFDRV = 0x37;
// DTA
constexpr std::uint32_t DTA_MAGIC = 0x47484453, DTA_SLOT = 4, DTA_ATTRIB = 21, DTA_TIME = 22, DTA_DATE = 24,
                        DTA_LENGTH = 26, DTA_NAME = 30;
constexpr std::uint8_t FA_RDONLY = 1, FA_LABEL = 8, FA_DIR = 0x10;
constexpr int BASE_HANDLE = 64, MAX_FILES = 32, MAX_SEARCHES = 8;

bool iequals(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return std::toupper(static_cast<unsigned char>(x)) == std::toupper(static_cast<unsigned char>(y)); });
}

// Host name -> upper-case 8.3 ST name
std::string nameTo83(const std::string& host) {
    size_t dot = host.rfind('.');
    if (dot == 0) dot = std::string::npos;
    std::string out;
    for (size_t i = 0; i < host.size() && i != dot && out.size() < 8; ++i) {
        const unsigned char c = static_cast<unsigned char>(host[i]);
        if (c == ' ') continue;
        out += (std::strchr(".+,;=[]*?\\/:\"<>|", c) || c > 127) ? '_' : char(std::toupper(c));
    }
    if (dot != std::string::npos && dot + 1 < host.size()) {
        out += '.';
        int e = 0;
        for (size_t i = dot + 1; i < host.size() && e < 3; ++i, ++e) {
            const unsigned char c = static_cast<unsigned char>(host[i]);
            out += (std::strchr(".+,;=[]*?\\/:\"<>| ", c) || c > 127) ? '_' : char(std::toupper(c));
        }
    }
    return out;
}

bool skipHostEntry(const std::string& n) { return n.empty() || n[0] == '.' || n == "System Volume Information"; }

constexpr std::uint8_t FA_HIDDEN = 2, FA_SYSTEM = 4;

// DOS attribute bits of a host entry (directory, read-only, hidden, system).
std::uint8_t hostAttr(const fs::path& p) {
    std::error_code ec;
    std::uint8_t a = fs::is_directory(p, ec) ? FA_DIR : 0;
#ifdef _WIN32
    const DWORD w = GetFileAttributesW(p.c_str());
    if (w != INVALID_FILE_ATTRIBUTES) {
        if (w & FILE_ATTRIBUTE_READONLY) a |= FA_RDONLY;
        if (w & FILE_ATTRIBUTE_HIDDEN) a |= FA_HIDDEN;
        if (w & FILE_ATTRIBUTE_SYSTEM) a |= FA_SYSTEM;
    }
#else
    if ((fs::status(p, ec).permissions() & fs::perms::owner_write) == fs::perms::none) a |= FA_RDONLY;
#endif
    return a;
}
// Sets read-only / hidden / system from DOS attribute bits (other host attributes are kept).
void setHostAttr(const fs::path& p, std::uint8_t attr) {
#ifdef _WIN32
    DWORD w = GetFileAttributesW(p.c_str());
    if (w == INVALID_FILE_ATTRIBUTES) return;
    auto put = [&](bool on, DWORD bit) { w = on ? (w | bit) : (w & ~bit); };
    put(attr & FA_RDONLY, FILE_ATTRIBUTE_READONLY); put(attr & FA_HIDDEN, FILE_ATTRIBUTE_HIDDEN); put(attr & FA_SYSTEM, FILE_ATTRIBUTE_SYSTEM);
    if (w == 0) w = FILE_ATTRIBUTE_NORMAL;
    SetFileAttributesW(p.c_str(), w);
#else
    std::error_code ec;
    fs::permissions(p, fs::perms::owner_write, (attr & FA_RDONLY) ? fs::perm_options::remove : fs::perm_options::add, ec);
#endif
}

// Unique 8.3 names for a directory's host names (same order as `hosts`). A name that is already a valid 8.3 name
// keeps it; the others that map to a taken name get "~N" (LONGNA~1.TXT), as TOS-friendly tools do.
std::vector<std::string> assign83(const std::vector<std::string>& hosts) {
    std::vector<std::string> out(hosts.size());
    std::set<std::string> used;
    std::vector<size_t> order(hosts.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    auto natural = [&](size_t i) { std::string u = hosts[i]; for (auto& c : u) c = char(std::toupper(static_cast<unsigned char>(c))); return u == nameTo83(hosts[i]); };
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return natural(a) && !natural(b); });
    for (size_t i : order) {
        std::string n = nameTo83(hosts[i]);
        if (used.count(n)) {
            const size_t dot = n.find('.');
            const std::string base = n.substr(0, dot), ext = dot == std::string::npos ? "" : n.substr(dot);
            for (int k = 1; k < 100000; ++k) {
                const std::string suffix = "~" + std::to_string(k);
                const std::string cand = base.substr(0, base.size() > 8 - suffix.size() ? 8 - suffix.size() : base.size()) + suffix + ext;
                if (!used.count(cand)) { n = cand; break; }
            }
        }
        used.insert(n);
        out[i] = n;
    }
    return out;
}

void toFcb(const std::string& name, char* fcb) {
    std::memset(fcb, ' ', 11);
    const size_t dot = name.find('.');
    int n = 0;
    for (size_t i = 0; i < name.size() && i != dot && n < 8; ++i) {
        if (name[i] == '*') { while (n < 8) fcb[n++] = '?'; break; }
        fcb[n++] = char(std::toupper(static_cast<unsigned char>(name[i])));
    }
    if (dot != std::string::npos) {
        n = 8;
        for (size_t i = dot + 1; i < name.size() && n < 11; ++i) {
            if (name[i] == '*') { while (n < 11) fcb[n++] = '?'; break; }
            fcb[n++] = char(std::toupper(static_cast<unsigned char>(name[i])));
        }
    }
}
bool wildcardMatch(const std::string& pattern, const std::string& name) {
    char p[11], n[11];
    toFcb(pattern == "*" ? "*.*" : pattern, p);
    toFcb(name, n);
    for (int i = 0; i < 11; ++i) if (p[i] != '?' && p[i] != n[i]) return false;
    return true;
}

void dosDatetime(std::time_t t, std::uint16_t& time, std::uint16_t& date) {
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    int year = tm.tm_year + 1900;
    if (year < 1980) year = 1980;
    time = std::uint16_t(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2);
    date = std::uint16_t((year - 1980) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
}
std::time_t fromDos(std::uint16_t time, std::uint16_t date) {
    std::tm tm{};
    tm.tm_year = 80 + (date >> 9); tm.tm_mon = ((date >> 5) & 15) - 1; tm.tm_mday = date & 31;
    tm.tm_hour = time >> 11; tm.tm_min = (time >> 5) & 63; tm.tm_sec = (time & 31) * 2; tm.tm_isdst = -1;
    return std::mktime(&tm);
}
std::time_t fileTime(const fs::path& p) {
    std::error_code ec;
    const auto ft = fs::last_write_time(p, ec);
    if (ec) return std::time(nullptr);
    const auto sys = std::chrono::system_clock::now() +
                     std::chrono::duration_cast<std::chrono::system_clock::duration>(ft - fs::file_time_type::clock::now());
    return std::chrono::system_clock::to_time_t(sys);
}
void setFileTime(const fs::path& p, std::time_t t) {
    if (t == std::time_t(-1)) return;
    std::error_code ec;
    const auto delta = std::chrono::system_clock::from_time_t(t) - std::chrono::system_clock::now();
    fs::last_write_time(p, fs::file_time_type::clock::now() +
                               std::chrono::duration_cast<fs::file_time_type::duration>(delta), ec);
}

std::FILE* openFile(const fs::path& p, const char* mode) {
#ifdef _WIN32
    const std::wstring m(mode, mode + std::strlen(mode));
    return _wfopen(p.c_str(), m.c_str());
#else
    return std::fopen(p.c_str(), mode);
#endif
}

std::uint32_t be32(const std::uint8_t* p) {
    return std::uint32_t(p[0]) << 24 | std::uint32_t(p[1]) << 16 | std::uint32_t(p[2]) << 8 | p[3];
}

// The cartridge: ca_init installs the hook; the trap1 / pexec_load addresses are replaced by the host.
std::vector<std::uint8_t> buildCartridge() {
    std::vector<std::uint8_t> c(kCartSize, 0);
    auto w16 = [&](size_t o, unsigned v) { c[o] = std::uint8_t(v >> 8); c[o + 1] = std::uint8_t(v); };
    auto w32 = [&](size_t o, std::uint32_t v) { w16(o, v >> 16); w16(o + 2, v & 0xFFFF); };
    const unsigned NOP = 0x4E71, RTS = 0x4E75, RTE = 0x4E73;
    w32(0x00, 0xABCDEF42);
    w32(0x04, 0);
    w32(0x08, 0x08000000 | (kCartBase + kCartInit));       // ca_init, flag $08: run before the disk boot
    w32(0x0C, kCartBase + 0x4E);                           // ca_run: rts
    w32(0x10, 0); w32(0x14, 0);
    std::memcpy(&c[0x18], "EMUDRIVE.TOS", 12);
    for (size_t o = 0x28; o < 0x46; o += 2) w16(o, NOP);   // 0x28: host INSTALL, then falls through to rts
    for (size_t o = 0x46; o <= 0x4E; o += 2) w16(o, RTS);
    w16(kCartTrap1, NOP);                                  // host GEMDOS
    w16(kCartTrap2, NOP);                                  // host AES (scrap calls only)
    w16(kCartRte, RTE);
    // pexec: move.l a1,-(sp); move.l a0,-(sp); clr.l -(sp); move.w #5,-(sp); move.w #$4b,-(sp); trap #1; lea 16(sp),sp
    static const unsigned pexec[] = {0x2F09, 0x2F08, 0x42A7, 0x3F3C, 0x0005, 0x3F3C, 0x004B, 0x4E41, 0x4FEF, 0x0010};
    size_t o = kCartPexec;
    for (unsigned v : pexec) { w16(o, v); o += 2; }
    w16(kCartPexecLoad, NOP);                              // host PEXEC_LOAD
    // fail: move.l d0,-(sp); move.l a0,-(sp); move.l 44(a0),-(sp); move.w #$49,-(sp); trap #1; addq.l #6,sp;
    //       move.w #$49,-(sp); trap #1; addq.l #6,sp; move.l (sp)+,d0; rte
    static const unsigned fail[] = {0x2F00, 0x2F08, 0x2F28, 0x002C, 0x3F3C, 0x0049, 0x4E41, 0x5C8F,
                                    0x3F3C, 0x0049, 0x4E41, 0x5C8F, 0x201F, 0x4E73};
    o = kCartPexecFail;
    for (unsigned v : fail) { w16(o, v); o += 2; }
    return c;
}

struct HostFile {
    std::FILE* f = nullptr;
    std::uint32_t owner = 0;
    fs::path path;
    bool written = false, dated = false, readOnly = false;
    std::uint16_t time = 0, date = 0;
};

struct Entry { std::string name; std::uint8_t attr = 0; std::uint16_t time = 0, date = 0; std::uint32_t size = 0; };
struct Search { std::vector<Entry> entries; size_t next = 0; std::uint32_t dta = 0; bool used = false; };

struct Drive {
    bool mapped = false, readOnly = false;
    fs::path upper;                        // overlay layer (empty: writes go straight to root)
    std::set<std::string> whiteouts;       // lower entries deleted through the overlay (lower-case rel paths)
    fs::path root;
    std::string cwd;                       // "" = root, "A\B"
};

enum class Dispatch { Pass, Done, Pexec };

}  // namespace

struct GemdosBridge::Impl {
    StMachine& m;
    std::array<Drive, 16> drives{};
    int bootDrive = -1;
    std::uint32_t oldTrap1 = 0;
    std::uint32_t oldTrap2 = 0;
    std::uint32_t trap2First = 0;
    int clipDrive = -1;                    // hidden drive that holds the GEM clipboard (scrp_read answers with its CLIPBRD folder)
    std::array<HostFile, MAX_FILES> files{};
    std::array<Search, MAX_SEARCHES> searches{};
    int nextSearch = 0;
    int pexecMode = 0;
    std::uint32_t pexecArgs = 0;
    fs::path pexecPath;
    std::string autorunInf;                // when set, EMUDESK.INF on the boot drive is this text
    fs::path virtualInf;

    explicit Impl(StMachine& machine) : m(machine) {}

    // --- ST memory helpers (RAM/ROM through the machine's bus)
    std::uint8_t p8(std::uint32_t a) const { return m.read8(a & 0xFFFFFF); }
    std::uint16_t p16(std::uint32_t a) const { return m.read16(a & 0xFFFFFF); }
    std::uint32_t p32(std::uint32_t a) const { return m.read32(a & 0xFFFFFF); }
    void w8(std::uint32_t a, std::uint8_t v) { m.write8(a & 0xFFFFFF, v); }
    void w16(std::uint32_t a, std::uint16_t v) { m.write16(a & 0xFFFFFF, v); }
    void w32(std::uint32_t a, std::uint32_t v) { m.write32(a & 0xFFFFFF, v); }
    bool ramRange(std::uint32_t a, std::uint32_t len) const {
        a &= 0xFFFFFF;
        return std::uint64_t(a) + len <= m.ramSize();
    }
    std::string readString(std::uint32_t a, size_t max = 255) const {
        std::string s;
        for (size_t i = 0; i < max; ++i) {
            const char c = char(p8(a + std::uint32_t(i)));
            if (!c) break;
            s += c;
        }
        return s;
    }

    std::uint32_t currentBasepage() const { return p32(p32(p32(SV_SYSBASE) + 0x28)); }
    int currentDrive() const { return p8(currentBasepage() + BP_DEFDRV); }

    // --- overlay helpers. With `upper` set, `root` is only read: writes go to `upper`, deletions are
    // recorded as whiteouts, a directory re-created over a deleted one is "opaque" (hides the lower one).
    static std::string relKey(const fs::path& rel) {
        std::string s = rel.generic_string();
        for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }
    static bool whitedOut(const Drive& d, const fs::path& rel) { return d.whiteouts.count(relKey(rel)) != 0; }
    static void saveWhiteouts(const Drive& d) {
        if (d.upper.empty()) return;
        std::error_code ec;
        fs::create_directories(d.upper, ec);
        std::ofstream o(d.upper / ".wst-whiteouts", std::ios::trunc);
        for (const auto& k : d.whiteouts) o << k << "\n";
    }
    static void loadWhiteouts(Drive& d) {
        d.whiteouts.clear();
        if (d.upper.empty()) return;
        std::ifstream in(d.upper / ".wst-whiteouts");
        for (std::string line; std::getline(in, line);) if (!line.empty()) d.whiteouts.insert(line);
    }
    static void addWhiteout(Drive& d, const fs::path& rel) { if (d.whiteouts.insert(relKey(rel)).second) saveWhiteouts(d); }
    static void clearWhiteout(Drive& d, const fs::path& rel) { if (d.whiteouts.erase(relKey(rel))) saveWhiteouts(d); }
    static bool opaque(const Drive& d, const fs::path& rel) {
        std::error_code ec;
        return !d.upper.empty() && fs::exists(d.upper / rel / ".wst-opaque", ec);
    }
    static bool inUpper(const Drive& d, const fs::path& rel) { std::error_code ec; return !d.upper.empty() && fs::exists(d.upper / rel, ec); }
    // Does the lower layer (the real folder) have `rel` and is it visible?
    static bool inLower(const Drive& d, const fs::path& rel) {
        std::error_code ec;
        if (!d.upper.empty()) {
            for (fs::path p = rel; !p.empty(); p = p.parent_path()) {
                if (whitedOut(d, p)) return false;
                if (p.parent_path() != p && opaque(d, p.parent_path())) return false;
                if (p == p.parent_path()) break;
            }
        }
        return fs::exists(d.root / rel, ec);
    }
    // Where a write to `rel` goes (parents created); copyUp brings an existing lower file along first.
    static fs::path writeTarget(const Drive& d, const fs::path& rel, bool copyUp) {
        if (d.upper.empty()) return d.root / rel;
        std::error_code ec;
        const fs::path t = d.upper / rel;
        fs::create_directories(t.parent_path(), ec);
        if (copyUp && !fs::exists(t, ec) && inLower(d, rel) && fs::is_regular_file(d.root / rel, ec)) fs::copy_file(d.root / rel, t, ec);
        return t;
    }
    static bool anyLayer(const Drive& d, const fs::path& rel) { return inUpper(d, rel) || inLower(d, rel); }
    static fs::path readPath(const Drive& d, const fs::path& rel) { return inUpper(d, rel) ? d.upper / rel : d.root / rel; }

    // Merged directory listing: upper entries, then visible lower ones not shadowed.
    static std::vector<std::pair<std::string, fs::path>> listDir(const Drive& d, const fs::path& rel) {
        std::vector<std::pair<std::string, fs::path>> out;
        std::set<std::string> seen;
        std::error_code ec;
        auto scan = [&](const fs::path& dir, bool lower) {
            for (const auto& e : fs::directory_iterator(dir, ec)) {
                const std::string n = e.path().filename().string();
                if (skipHostEntry(n)) continue;
                std::string key = n;
                for (auto& c : key) c = char(std::tolower(static_cast<unsigned char>(c)));
                if (lower && (whitedOut(d, rel / n) || seen.count(key))) continue;
                if (seen.insert(key).second) out.push_back({n, e.path()});
            }
        };
        if (!d.upper.empty()) scan(d.upper / rel, false);
        if (d.upper.empty() || (!opaque(d, rel) && inLower(d, rel))) scan(d.root / rel, true);
        return out;
    }

    // Copies the merged view of directory `src` into the writable layer at `dst` (recursively).
    static void materialize(const Drive& d, const fs::path& src, const fs::path& dst) {
        std::error_code ec;
        fs::create_directories(d.upper / dst, ec);
        for (const auto& [name, path] : listDir(d, src)) {
            if (fs::is_directory(path, ec)) materialize(d, src / name, dst / name);
            else fs::copy_file(path, d.upper / dst / name, fs::copy_options::overwrite_existing, ec);
        }
    }

    // --- path resolution: 1 (ok), 0 (not ours) or a GEMDOS error. `rel` = path within the drive using host names.
    bool findHostName(const Drive& d, const fs::path& rel, const std::string& stName, std::string& out) const {
        const auto list = listDir(d, rel);
        std::vector<std::string> hosts;
        for (const auto& e : list) hosts.push_back(e.first);
        const auto n83 = assign83(hosts);
        for (size_t i = 0; i < list.size(); ++i)
            if (iequals(n83[i], stName) || iequals(hosts[i], stName)) { out = hosts[i]; return true; }
        return false;
    }

    int resolve(const std::string& stPath, bool create, int& driveOut, fs::path& host, std::string* stAbs = nullptr,
                fs::path* relOut = nullptr) const {
        const char* p = stPath.c_str();
        int drive;
        if (p[0] && p[1] == ':') { drive = std::toupper(static_cast<unsigned char>(p[0])) - 'A'; p += 2; }
        else {
            if (std::strchr(p, ':')) return 0;          // device name such as CON:
            drive = currentDrive();
        }
        if (drive < 0 || drive > 15 || !drives[drive].mapped) return 0;
        driveOut = drive;
        const Drive& d = drives[drive];
        std::string abs;
        if (*p == '\\' || *p == '/') ++p; else abs = d.cwd;
        while (*p) {
            const size_t n = std::strcspn(p, "\\/");
            const std::string comp(p, n);
            p += n;
            if (*p) ++p;
            if (comp.empty() || comp == ".") continue;
            if (comp == "..") { const size_t k = abs.rfind('\\'); abs = k == std::string::npos ? "" : abs.substr(0, k); continue; }
            abs += (abs.empty() ? "" : "\\") + comp;
        }
        if (stAbs) *stAbs = abs;
        if (drive == bootDrive && !autorunInf.empty() && (iequals(abs, "EMUDESK.INF") || iequals(abs, "DESKTOP.INF"))) { host = virtualInf; return 1; }
        fs::path rel;
        size_t pos = 0;
        while (pos < abs.size()) {
            const size_t e = abs.find('\\', pos);
            const bool last = e == std::string::npos;
            const std::string comp = abs.substr(pos, last ? std::string::npos : e - pos);
            pos = last ? abs.size() : e + 1;
            std::string name;
            if (findHostName(d, rel, comp, name)) rel /= name;
            else if (last && create) rel /= comp;
            else return last ? EFILNF : EPTHNF;
        }
        if (relOut) *relOut = rel;
        if (d.upper.empty()) host = d.root / rel;
        else host = anyLayer(d, rel) ? readPath(d, rel) : d.upper / rel;      // a new name lives in the writable layer
        return 1;
    }

    bool writeBlocked(int drive) const { return drives[drive].readOnly; }

    // --- files
    HostFile* fileFromHandle(int h) { const int i = h - BASE_HANDLE; return (i < 0 || i >= MAX_FILES || !files[i].f) ? nullptr : &files[i]; }
    static bool isOurHandle(int h) { return h >= BASE_HANDLE && h < BASE_HANDLE + MAX_FILES; }

    std::int32_t openFileSlot(const fs::path& host, const char* mode, bool created, bool ro) {
        for (int i = 0; i < MAX_FILES; ++i) {
            if (!files[i].f) {
                std::FILE* f = openFile(host, mode);
                if (!f) return errno == EACCES ? EACCDN : EFILNF;
                files[i] = HostFile{};
                files[i].f = f; files[i].owner = currentBasepage(); files[i].path = host;
                files[i].written = created; files[i].readOnly = ro;
                return BASE_HANDLE + i;
            }
        }
        return ENHNDL;
    }
    void closeFile(HostFile& hf) {
        std::fclose(hf.f);
        hf.f = nullptr;
        if (hf.dated || hf.written) setFileTime(hf.path, hf.dated ? fromDos(hf.time, hf.date) : std::time(nullptr));
    }
    void closeFilesOf(std::uint32_t bp) { for (auto& f : files) if (f.f && f.owner == bp) closeFile(f); }
    void closeAll() { for (auto& f : files) if (f.f) closeFile(f); for (auto& s : searches) s = Search{}; }

    std::int32_t transfer(int handle, std::uint32_t count, std::uint32_t buf, bool write) {
        HostFile* hf = fileFromHandle(handle);
        if (!hf) return EIHNDL;
        if (write && hf->readOnly) return EWRPRO;
        if (!write) {   // TOS reads what is left whatever the count
            const long cur = std::ftell(hf->f);
            if (cur >= 0 && std::fseek(hf->f, 0, SEEK_END) == 0) {
                const long size = std::ftell(hf->f);
                std::fseek(hf->f, cur, SEEK_SET);
                if (size >= cur && count > std::uint32_t(size - cur)) count = std::uint32_t(size - cur);
            }
        }
        if (!ramRange(buf, count)) return EIMBA;
        std::uint8_t* ram = m.ramData() + (buf & 0xFFFFFF);
        const size_t got = write ? std::fwrite(ram, 1, count, hf->f) : std::fread(ram, 1, count, hf->f);
        if (write) { std::fflush(hf->f); hf->written |= got > 0; }
        return std::int32_t(got);
    }

    // --- directory search
    void fillDta(std::uint32_t dta, const Entry& e) {
        w8(dta + DTA_ATTRIB, e.attr); w16(dta + DTA_TIME, e.time); w16(dta + DTA_DATE, e.date); w32(dta + DTA_LENGTH, e.size);
        for (int i = 0; i < 14; ++i) w8(dta + DTA_NAME + i, i < int(e.name.size()) ? std::uint8_t(e.name[i]) : 0);
    }
    std::int32_t searchNext(std::uint32_t dta) {
        if (p32(dta) != DTA_MAGIC) return ENMFIL;
        Search& s = searches[p8(dta + DTA_SLOT) % MAX_SEARCHES];
        if (!s.used || s.dta != dta || s.next >= s.entries.size()) return ENMFIL;
        fillDta(dta, s.entries[s.next++]);
        return E_OK;
    }
    std::int32_t searchFirst(const std::string& spec, std::uint16_t attr, std::uint32_t dta, int drive, const fs::path& rel) {
        if (attr == FA_LABEL) return EFILNF;
        const Drive& dr = drives[drive];
        const size_t k = spec.rfind('\\');
        std::string pattern = k != std::string::npos ? spec.substr(k + 1) : (spec.size() > 1 && spec[1] == ':' ? spec.substr(2) : spec);
        if (pattern.empty()) pattern = "*.*";
        const int slot = nextSearch++ % MAX_SEARCHES;
        Search& s = searches[slot];
        s = Search{};
        s.dta = dta; s.used = true;
        std::error_code ec;
        if (!fs::is_directory(readPath(dr, rel), ec) && !inUpper(dr, rel)) return EPTHNF;
        if (!rel.empty() && (attr & FA_DIR)) {
            for (const char* dots : {".", ".."}) {
                if (wildcardMatch(pattern, dots)) { Entry e; e.name = dots; e.attr = FA_DIR; s.entries.push_back(e); }
            }
        }
        const auto listing = listDir(dr, rel);
        std::vector<std::string> hostNames;
        for (const auto& le : listing) hostNames.push_back(le.first);
        const auto names83 = assign83(hostNames);
        for (size_t li = 0; li < listing.size(); ++li) {
            const fs::path& path = listing[li].second;
            const std::string& n83 = names83[li];
            if (!wildcardMatch(pattern, n83)) continue;
            std::error_code e2;
            const bool isDir = fs::is_directory(path, e2);
            if (isDir && !(attr & FA_DIR)) continue;
            Entry e;
            e.name = n83;
            const std::uint8_t ha = hostAttr(path);
            // hidden / system entries are only returned when the search asks for them
            if ((ha & FA_HIDDEN) && !(attr & FA_HIDDEN)) continue;
            if ((ha & FA_SYSTEM) && !(attr & FA_SYSTEM)) continue;
            e.attr = ha;
            e.size = isDir ? 0 : std::uint32_t(fs::file_size(path, e2));
            dosDatetime(fileTime(path), e.time, e.date);
            s.entries.push_back(e);
        }
        w32(dta, DTA_MAGIC);
        w8(dta + DTA_SLOT, std::uint8_t(slot));
        if (s.entries.empty()) return EFILNF;
        return searchNext(dta);
    }

    // --- Pexec: load the program into the basepage Pexec 5 created
    std::int32_t loadProgram(std::uint32_t bp) {
        std::FILE* f = openFile(pexecPath, "rb");
        if (!f) return EFILNF;
        std::uint8_t h[28];
        if (std::fread(h, 1, sizeof(h), f) != sizeof(h) || h[0] != 0x60 || h[1] != 0x1A) { std::fclose(f); return EPLFMT; }
        const std::uint32_t tlen = be32(h + 2), dlen = be32(h + 6), blen = be32(h + 10), slen = be32(h + 14);
        const bool absolute = h[26] || h[27];
        const std::uint32_t text = bp + 256, hitpa = p32(bp + BP_HITPA);
        if (text + tlen + dlen + blen > hitpa || !ramRange(text, tlen + dlen + blen)) { std::fclose(f); return ENSMEM; }
        std::uint8_t* ram = m.ramData() + (text & 0xFFFFFF);
        const size_t got = std::fread(ram, 1, tlen + dlen, f);
        if (got < tlen + dlen) std::memset(ram + got, 0, tlen + dlen - got);   // short packers' output: zero-fill, as TOS 4
        if (!absolute && std::fseek(f, long(28 + tlen + dlen + slen), SEEK_SET) == 0) {
            std::uint8_t b[4];
            if (std::fread(b, 1, 4, f) == 4) {
                const std::uint32_t offset = be32(b);
                if (offset) {
                    std::uint32_t a = text + offset;
                    int c;
                    do {
                        if ((a & 1) || a + 4 > text + tlen + dlen) { std::fclose(f); return EPLFMT; }
                        w32(a, p32(a) + text);
                        while ((c = std::fgetc(f)) == 1) a += 254;
                        a += c > 0 ? std::uint32_t(c) : 0;
                    } while (c > 0);
                }
            }
        }
        std::fclose(f);
        std::memset(ram + tlen + dlen, 0, blen);
        w32(bp + BP_TBASE, text); w32(bp + BP_TLEN, tlen);
        w32(bp + BP_DBASE, text + tlen); w32(bp + BP_DLEN, dlen);
        w32(bp + BP_BBASE, text + tlen + dlen); w32(bp + BP_BLEN, blen);
        return E_OK;
    }

    // --- the GEMDOS call
    Dispatch call(std::uint32_t args, std::int32_t& ret) {
        const std::uint16_t fn = p16(args);
        auto a16 = [&](std::uint32_t o) { return p16(args + o); };
        auto a32 = [&](std::uint32_t o) { return p32(args + o); };
        int drive = 0;
        fs::path host, rel;
        std::string abs;
        int r;
        // Resolve the string argument at `off`; false = the call is not ours (Pass) or failed (Done, ret set).
        auto res = [&](std::uint32_t off, bool create, Dispatch& out) {
            r = resolve(readString(a32(off)), create, drive, host, &abs, &rel);
            if (r > 0) return true;
            if (r == 0) out = Dispatch::Pass; else { ret = r; out = Dispatch::Done; }
            return false;
        };
        Dispatch out = Dispatch::Done;
        switch (fn) {
        case 0x00: case 0x31: case 0x4C:                    // Pterm0, Ptermres, Pterm
            closeFilesOf(currentBasepage());
            return Dispatch::Pass;
        case 0x36: {                                        // Dfree(buf, drive)
            int d = a16(6); d = d ? d - 1 : currentDrive();
            if (d < 0 || d > 15 || !drives[d].mapped) return Dispatch::Pass;
            std::error_code ec;
            const auto sp = fs::space(drives[d].upper.empty() ? drives[d].root : drives[d].upper, ec);
            const std::uint64_t cluster = 1024, mx = 0x7FFFFFFF / cluster;
            const std::uint64_t fr = ec ? 0 : sp.available / cluster, tt = ec ? 0 : sp.capacity / cluster;
            const std::uint32_t buf = a32(2);
            w32(buf, std::uint32_t(std::min(fr, mx))); w32(buf + 4, std::uint32_t(std::min(tt, mx)));
            w32(buf + 8, 512); w32(buf + 12, 2);
            ret = E_OK; return Dispatch::Done;
        }
        case 0x39: case 0x3A: {                             // Dcreate / Ddelete
            if (!res(2, fn == 0x39, out)) return out;
            if (writeBlocked(drive)) { ret = EWRPRO; return Dispatch::Done; }
            std::error_code ec;
            Drive& dr = drives[drive];
            if (fn == 0x39) {
                if (anyLayer(dr, rel)) { ret = EACCDN; return Dispatch::Done; }
                const fs::path t = writeTarget(dr, rel, false);
                if (!fs::create_directory(t, ec) || ec) { ret = EACCDN; return Dispatch::Done; }
                // Re-creating a directory that was deleted over a lower one: hide the lower contents.
                if (!dr.upper.empty() && whitedOut(dr, rel)) { std::ofstream(t / ".wst-opaque") << "1"; }
                clearWhiteout(dr, rel);
                ret = E_OK;
            } else {
                if (rel.empty()) { ret = EACCDN; return Dispatch::Done; }                                     // the root of a drive
                if (!fs::is_directory(host, ec) || !listDir(dr, rel).empty()) { ret = EACCDN; return Dispatch::Done; }
                if (inUpper(dr, rel)) fs::remove_all(dr.upper / rel, ec);
                if (dr.upper.empty()) fs::remove(dr.root / rel, ec);
                else if (inLower(dr, rel)) addWhiteout(dr, rel);
                ret = ec ? EACCDN : E_OK;
            }
            return Dispatch::Done;
        }
        case 0x3B: {                                        // Dsetpath
            if (!res(2, false, out)) { if (out == Dispatch::Done) ret = EPTHNF; return out; }
            std::error_code ec;
            if (!fs::is_directory(host, ec)) { ret = EPTHNF; return Dispatch::Done; }
            drives[drive].cwd = abs;
            ret = E_OK; return Dispatch::Done;
        }
        case 0x47: {                                        // Dgetpath(buf, drive)
            int d = a16(6); d = d ? d - 1 : currentDrive();
            if (d < 0 || d > 15 || !drives[d].mapped) return Dispatch::Pass;
            const std::uint32_t buf = a32(2);
            const std::string s = drives[d].cwd.empty() ? "" : "\\" + drives[d].cwd;
            for (size_t i = 0; i < s.size(); ++i) w8(buf + std::uint32_t(i), std::uint8_t(s[i]));
            w8(buf + std::uint32_t(s.size()), 0);
            ret = E_OK; return Dispatch::Done;
        }
        case 0x3C: case 0x3D: {                             // Fcreate / Fopen
            if (!res(2, fn == 0x3C, out)) return out;
            const bool virt = !virtualInf.empty() && host == virtualInf;
            Drive& dr = drives[drive];
            if (fn == 0x3C) {
                if (writeBlocked(drive)) ret = EWRPRO;
                else {
                    const fs::path t = virt ? host : writeTarget(dr, rel, false);
                    if (!virt) clearWhiteout(dr, rel);
                    ret = openFileSlot(t, "w+b", true, false);
                }
            } else {
                const unsigned mode = a16(6) & 3;
                std::error_code ec;
                if (fs::is_directory(host, ec)) ret = EFILNF;
                else if (writeBlocked(drive) && mode != 0) ret = EACCDN;
                else if (virt || writeBlocked(drive) || mode == 0) ret = openFileSlot(host, "rb", false, writeBlocked(drive) || virt);
                else ret = openFileSlot(writeTarget(dr, rel, true), "r+b", false, false);   // copy-up on first write access
            }
            return Dispatch::Done;
        }
        case 0x3E: {                                        // Fclose
            const int h = std::int16_t(a16(2));
            if (!isOurHandle(h)) return Dispatch::Pass;
            HostFile* hf = fileFromHandle(h);
            if (hf) { closeFile(*hf); ret = E_OK; } else ret = EIHNDL;
            return Dispatch::Done;
        }
        case 0x3F: case 0x40: {                             // Fread / Fwrite
            const int h = std::int16_t(a16(2));
            if (!isOurHandle(h)) return Dispatch::Pass;
            ret = transfer(h, a32(4), a32(8), fn == 0x40);
            return Dispatch::Done;
        }
        case 0x41: {                                        // Fdelete
            if (!res(2, false, out)) return out;
            if (writeBlocked(drive)) { ret = EWRPRO; return Dispatch::Done; }
            std::error_code ec;
            Drive& dr = drives[drive];
            if (fs::is_directory(host, ec)) { ret = EACCDN; return Dispatch::Done; }
            if (inUpper(dr, rel)) fs::remove(dr.upper / rel, ec);
            if (dr.upper.empty()) fs::remove(dr.root / rel, ec);
            else if (inLower(dr, rel)) addWhiteout(dr, rel);                  // hide the real file, never touch it
            ret = ec ? EACCDN : E_OK;
            return Dispatch::Done;
        }
        case 0x42: {                                        // Fseek(offset, handle, mode)
            const int h = std::int16_t(a16(6));
            if (!isOurHandle(h)) return Dispatch::Pass;
            HostFile* hf = fileFromHandle(h);
            if (!hf) { ret = EIHNDL; return Dispatch::Done; }
            const int mode = a16(8);
            const long cur = std::ftell(hf->f);
            long size = -1;
            if (cur >= 0 && std::fseek(hf->f, 0, SEEK_END) == 0) { size = std::ftell(hf->f); std::fseek(hf->f, cur, SEEK_SET); }
            const long target = (mode == 0 ? 0 : mode == 1 ? cur : size) + std::int32_t(a32(2));
            if (mode > 2 || size < 0 || target < 0 || target > size || std::fseek(hf->f, target, SEEK_SET) != 0) ret = E_RANGE;
            else ret = std::int32_t(target);
            return Dispatch::Done;
        }
        case 0x43: {                                        // Fattrib(fname, wflag, attr)
            if (!res(2, false, out)) return out;
            std::error_code ec;
            if (!fs::exists(host, ec)) { ret = EFILNF; return Dispatch::Done; }
            if (a16(6)) {
                if (writeBlocked(drive)) { ret = EWRPRO; return Dispatch::Done; }
                if (rel.empty()) { ret = EACCDN; return Dispatch::Done; }          // the root of a drive
                Drive& dr = drives[drive];
                fs::path t = host;
                if (!dr.upper.empty()) {
                    if (fs::is_directory(host, ec)) { t = dr.upper / rel; fs::create_directories(t, ec); }      // attributes live in the writable layer
                    else t = writeTarget(dr, rel, true);                                                       // copy-up
                }
                setHostAttr(t, std::uint8_t(a16(8) & (FA_RDONLY | FA_HIDDEN | FA_SYSTEM)));
                host = t;
            }
            ret = hostAttr(host);
            return Dispatch::Done;
        }
        case 0x4B: {                                        // Pexec(mode, fname, cmdline, env)
            const int mode = a16(2);
            if (mode != 0 && mode != 3) return Dispatch::Pass;
            r = resolve(readString(a32(4)), false, drive, host);
            if (r == 0) return Dispatch::Pass;
            if (r < 0) { ret = r; return Dispatch::Done; }
            pexecMode = mode;
            pexecPath = host;
            m.setA(0, a32(8));
            m.setA(1, a32(12));
            return Dispatch::Pexec;
        }
        case 0x4E: {                                        // Fsfirst(fspec, attr)
            const std::string spec = readString(a32(2));
            std::string dirPart = spec;
            const size_t k = dirPart.rfind('\\');
            if (k != std::string::npos) dirPart = dirPart.substr(0, k + 1);
            else if (dirPart.size() > 1 && dirPart[1] == ':') dirPart = dirPart.substr(0, 2);
            else dirPart.clear();
            if (dirPart.empty()) {
                const int cd = currentDrive();
                if (cd < 0 || cd > 15 || !drives[cd].mapped) return Dispatch::Pass;
                dirPart = ".";
            }
            r = resolve(dirPart, false, drive, host, &abs, &rel);
            if (r == 0) return Dispatch::Pass;
            if (r < 0) { ret = EPTHNF; return Dispatch::Done; }
            ret = searchFirst(spec, std::uint16_t(a16(6)), p32(currentBasepage() + BP_DTA), drive, rel);
            return Dispatch::Done;
        }
        case 0x4F: {                                        // Fsnext
            const std::uint32_t dta = p32(currentBasepage() + BP_DTA);
            if (p32(dta) != DTA_MAGIC) return Dispatch::Pass;
            ret = searchNext(dta);
            return Dispatch::Done;
        }
        case 0x56: {                                        // Frename(0, old, new)
            if (!res(4, false, out)) return out;
            const int d1 = drive;
            const fs::path rel1 = rel;
            fs::path h2, rel2;
            r = resolve(readString(a32(8)), true, drive, h2, nullptr, &rel2);
            if (r <= 0) { ret = r == 0 ? EDRIVE : r; return Dispatch::Done; }
            if (drive != d1) { ret = EDRIVE; return Dispatch::Done; }
            if (writeBlocked(d1)) { ret = EWRPRO; return Dispatch::Done; }
            Drive& dr = drives[d1];
            std::error_code ec;
            if (rel1.empty()) { ret = EACCDN; return Dispatch::Done; }                       // the root of a drive
            const bool sameEntry = relKey(rel1) == relKey(rel2);
            if (!sameEntry && anyLayer(dr, rel2)) { ret = EACCDN; return Dispatch::Done; }   // the target exists
            const bool srcIsDir = fs::is_directory(host, ec);
            if (srcIsDir && relKey(rel2).compare(0, relKey(rel1).size() + 1, relKey(rel1) + "/") == 0) { ret = EACCDN; return Dispatch::Done; }   // into itself
            if (srcIsDir && sameEntry && !dr.upper.empty()) { ret = E_OK; return Dispatch::Done; }   // case-only rename of a merged directory
            if (srcIsDir) {
                if (dr.upper.empty()) fs::rename(host, dr.root / rel2, ec);
                else {
                    // Overlay: build the renamed tree in the writable layer, hide the old one.
                    const bool wasWhite = whitedOut(dr, rel2);
                    const bool lower = inLower(dr, rel1);
                    materialize(dr, rel1, rel2);
                    if (wasWhite) std::ofstream(dr.upper / rel2 / ".wst-opaque") << "1";
                    clearWhiteout(dr, rel2);
                    if (inUpper(dr, rel1)) fs::remove_all(dr.upper / rel1, ec);
                    if (lower) addWhiteout(dr, rel1);
                }
            } else {
                const fs::path src = writeTarget(dr, rel1, true);
                fs::rename(src, writeTarget(dr, rel2, false), ec);
                if (!ec && !dr.upper.empty() && inLower(dr, rel1)) addWhiteout(dr, rel1);
                if (!ec) clearWhiteout(dr, rel2);
            }
            ret = ec ? EACCDN : E_OK;
            return Dispatch::Done;
        }
        case 0x57: {                                        // Fdatime(timeptr, handle, wflag)
            const int h = std::int16_t(a16(6));
            if (!isOurHandle(h)) return Dispatch::Pass;
            HostFile* hf = fileFromHandle(h);
            if (!hf) { ret = EIHNDL; return Dispatch::Done; }
            const std::uint32_t ptr = a32(2);
            if (!ramRange(ptr, 4)) ret = EIMBA;
            else if (a16(8) == 0) {
                std::uint16_t t = hf->time, d = hf->date;
                if (!hf->dated) dosDatetime(hf->written ? std::time(nullptr) : fileTime(hf->path), t, d);
                w16(ptr, t); w16(ptr + 2, d); ret = E_OK;
            } else { hf->time = p16(ptr); hf->date = p16(ptr + 2); hf->dated = true; ret = E_OK; }
            return Dispatch::Done;
        }
        default:
            return Dispatch::Pass;
        }
    }

    // --- cartridge entry points (called from the PC hook)
    void nativeInstall() {
        closeAll();
        for (auto& d : drives) d.cwd.clear();
        const std::uint32_t trap1 = p32(SV_TRAP1);
        if (trap1 != kCartBase + kCartTrap1) { oldTrap1 = trap1; w32(SV_TRAP1, kCartBase + kCartTrap1); }
        std::uint32_t bits = p32(SV_DRVBITS);
        for (int i = 0; i < 16; ++i) if (drives[i].mapped && i != clipDrive) bits |= 1u << i;
        w32(SV_DRVBITS, bits);
        // A disk in A: boots from there (games); otherwise the first mapped drive is the boot drive.
        if (bootDrive >= 0 && !m.fdc().disk(0).present()) {
            w16(SV_BOOTDEV, std::uint16_t(bootDrive));
            const std::uint32_t bp = p32(p32(m.romBase() + 0x28));
            if (ramRange(bp, 256)) w8(bp + BP_DEFDRV, std::uint8_t(bootDrive));
        }
    }

    // AES init (ROM, or MiNT/MagiC later) sets the trap #2 vector after our cartridge ran, so the hook is put on top of whatever
    // vector is there whenever a GEMDOS call arrives (cheap check). Only scrap calls are answered here.
    void hookAes() {
        if (clipDrive < 0) return;
        // ROM TOS and EmuTOS first install the VDI handler and later the AES one on top of it; that AES handler keeps the previous
        // vector and calls it for VDI. Hooking before the AES one exists would put us under it, and it would chain back into us (a
        // loop), so the first vector seen is left alone and we hook over any different vector that follows. The AES init rewrites the
        // vector later too (per program start), so this is checked on every GEMDOS call.
        const std::uint32_t v = p32(SV_TRAP2);
        if (v < 0x400 || v == kCartBase + kCartTrap2) return;
        if (!trap2First) { trap2First = v; return; }
        if (v == trap2First) return;
        oldTrap2 = v; w32(SV_TRAP2, kCartBase + kCartTrap2);
    }

    // scrp_read (80) / scrp_write (81) / scrp_clear (82): answered from the host, the guest always sees <clip drive>:\CLIPBRD\.
    void nativeAes() {
        if (std::uint16_t(m.getD(0)) == 200) {
            const std::uint32_t pb = m.getD(1);
            if (ramRange(pb, 24)) {
                const std::uint32_t control = p32(pb), intOut = p32(pb + 12), addrIn = p32(pb + 16);
                const std::uint16_t op = p16(control);
                if (op == 80 || op == 81 || op == 82) {
                    if (op == 80) {
                        const std::string path = std::string(1, char('A' + clipDrive)) + ":\\CLIPBRD\\";
                        const std::uint32_t buf = p32(addrIn);
                        if (ramRange(buf, 128)) { for (size_t i = 0; i <= path.size(); ++i) w8(buf + std::uint32_t(i), i < path.size() ? std::uint8_t(path[i]) : 0); }
                    } else if (op == 82) {
                        std::error_code ec;
                        for (const auto& e : fs::directory_iterator(drives[clipDrive].root / "CLIPBRD", ec)) {
                            std::string n = e.path().filename().string();
                            for (auto& c : n) c = char(std::toupper(static_cast<unsigned char>(c)));
                            if (n.rfind("SCRAP.", 0) == 0) { std::error_code e2; fs::remove(e.path(), e2); }
                        }
                    }
                    w16(intOut, 1);
                    m.jump(kCartBase + kCartRte);
                    return;
                }
            }
        }
        m.jump(oldTrap2);
    }

    void nativeGemdos() {
        hookAes();
        const std::uint32_t sp = m.getSP();
        const std::uint16_t sr = p16(sp);
        const std::uint32_t args = (sr & 0x2000) ? sp + 6 : m.getUSP();
        std::int32_t ret = 0;
        const Dispatch dsp = call(args, ret);
        static const bool trace = std::getenv("WST_GEMDOS_TRACE") != nullptr;
        if (trace) std::fprintf(stderr, "GEMDOS %02X %s %d\n", p16(args), dsp == Dispatch::Pass ? "pass" : dsp == Dispatch::Pexec ? "pexec" : "done", int(ret));
        switch (dsp) {
        case Dispatch::Pass: m.jump(oldTrap1); break;
        case Dispatch::Done: m.setD(0, std::uint32_t(ret)); m.jump(kCartBase + kCartRte); break;
        case Dispatch::Pexec: pexecArgs = args; m.jump(kCartBase + kCartPexec); break;
        }
    }

    void nativePexecLoad() {
        const std::int32_t bp = std::int32_t(m.getD(0));
        if (bp < 0) { m.jump(kCartBase + kCartRte); return; }       // Pexec 5 failed: d0 = its error
        const std::int32_t err = loadProgram(std::uint32_t(bp));
        if (err) { m.setD(0, std::uint32_t(err)); m.setA(0, std::uint32_t(bp)); m.jump(kCartBase + kCartPexecFail); return; }
        if (pexecMode == 3) { m.jump(kCartBase + kCartRte); return; }    // load only: d0 = basepage
        // Mode 0: the caller's own call becomes Pexec(6, -, basepage, -) and goes on to TOS.
        w16(pexecArgs + 2, 6); w32(pexecArgs + 4, 0); w32(pexecArgs + 8, std::uint32_t(bp)); w32(pexecArgs + 12, 0);
        m.jump(oldTrap1);
    }

    bool hook(StMachine& mm) {
        const std::uint32_t pc = mm.getPC() & 0xFFFFFF;
        switch (pc) {
        case kCartBase + kCartInit: nativeInstall(); mm.jump(pc + 2); return true;
        case kCartBase + kCartTrap1: nativeGemdos(); return true;
        case kCartBase + kCartTrap2: nativeAes(); return true;
        case kCartBase + kCartPexecLoad: nativePexecLoad(); return true;
        default: return false;
        }
    }
};

GemdosBridge::GemdosBridge(StMachine& machine) : impl_(new Impl(machine)) {}
GemdosBridge::~GemdosBridge() {
    impl_->closeAll();
    if (!impl_->virtualInf.empty()) { std::error_code ec; fs::remove(impl_->virtualInf, ec); }
    delete impl_;
}

std::string GemdosBridge::configure(const std::vector<GemdosDrive>& list) {
    impl_->drives = {};
    impl_->bootDrive = -1;
    for (const auto& d : list) {
        const int i = std::toupper(static_cast<unsigned char>(d.letter)) - 'A';
        if (i < 2 || i > 15) return std::string("invalid drive letter ") + d.letter + " (use C..P)";
        std::error_code ec;
        if (!fs::is_directory(d.root, ec)) return std::string("drive ") + d.letter + ": folder not found: " + d.root.string();
        if (impl_->drives[i].mapped) return std::string("drive ") + d.letter + ": defined twice";
        impl_->drives[i].mapped = true;
        impl_->drives[i].readOnly = d.readOnly;
        impl_->drives[i].upper = d.upper.empty() ? fs::path() : fs::absolute(d.upper).lexically_normal();
        if (!impl_->drives[i].upper.empty()) { fs::create_directories(impl_->drives[i].upper, ec); Impl::loadWhiteouts(impl_->drives[i]); }
        impl_->drives[i].root = fs::absolute(d.root).lexically_normal();
        if (impl_->bootDrive < 0) impl_->bootDrive = i;
    }
    return {};
}

bool GemdosBridge::toStPath(const fs::path& host, std::string& out) const {
    std::error_code ec;
    const fs::path abs = fs::weakly_canonical(host, ec);
    for (int i = 0; i < 16; ++i) {
        const Drive& d = impl_->drives[i];
        if (!d.mapped) continue;
        const fs::path root = fs::weakly_canonical(d.root, ec);
        const fs::path rel = abs.lexically_relative(root);
        if (rel.empty() || *rel.begin() == "..") continue;
        std::string s = std::string(1, char('A' + i)) + ":";
        for (const auto& part : rel) s += "\\" + nameTo83(part.string());
        out = s;
        return true;
    }
    return false;
}

std::string GemdosBridge::desktopInf(const std::string& stPath, bool tos) {
    return "#a000000\r\n#b000000\r\n#c7770007000600070055200505552220770557075055507703111303\r\n"
           "#d\r\n#E 1B 00\r\n#Z " + std::string(tos ? "02" : "01") + " " + stPath + "@\r\n";
}

std::string GemdosBridge::setAutorun(const fs::path& program) {
    std::string st;
    if (!toStPath(program, st)) return "program is not inside a configured drive: " + program.string();
    std::string ext = program.extension().string();
    for (auto& c : ext) c = char(std::tolower(static_cast<unsigned char>(c)));
    impl_->autorunInf = desktopInf(st, ext == ".tos" || ext == ".ttp");
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = 0;
#endif
    impl_->virtualInf = fs::temp_directory_path() / ("wst_emudesk_" + std::to_string(pid) + ".inf");
    std::ofstream o(impl_->virtualInf, std::ios::binary | std::ios::trunc);
    o << impl_->autorunInf;
    return o ? std::string() : "cannot write " + impl_->virtualInf.string();
}

std::string GemdosBridge::enableClipboard(const fs::path& dir) {
    int i = 15;
    while (i >= 2 && impl_->drives[i].mapped) --i;
    if (i < 2) return "no free drive letter for the clipboard";
    std::error_code ec;
    fs::create_directories(dir / "CLIPBRD", ec);
    if (ec) return "cannot create " + (dir / "CLIPBRD").string() + ": " + ec.message();
    impl_->drives[i].mapped = true;
    impl_->drives[i].root = fs::absolute(dir).lexically_normal();
    impl_->clipDrive = i;
    return {};
}

void GemdosBridge::attach() {
    impl_->m.setCartridge(buildCartridge());
    Impl* p = impl_;
    impl_->m.setPcHook(kCartBase, kCartSize, [p](StMachine& mm) { return p->hook(mm); });
}

}  // namespace wst
