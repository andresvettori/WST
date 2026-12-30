#include "hostfs.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <system_error>

#include "clip_text.h"

#ifndef _WIN32
#error "hostfs.cpp uses the Windows C runtime"
#endif
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <sys/utime.h>

namespace fs = std::filesystem;

namespace wst {

namespace {

constexpr std::int32_t kOk = 0, kEinvfn = -32, kEfilnf = -33, kEpthnf = -34, kEaccdn = -36, kEnsmem = -39, kEdrive = -46, kEnmfil = -49,
                       kErofs = -13, kErange = -64, kEintrn = -65, kEexist = -85, kEnametoolong = -86, kEio = -90, kEnospc = -91, kEmount = -200;
constexpr std::uint32_t kFsExt3 = 0x800;                    // filesys flag: timestamps are UTC longs, not DOS words

// DEV_IOCTL / FSCNTL codes (FreeMiNT ioctl.h, dcntl.h)
constexpr std::uint16_t kFstat = 0x4600, kFionread = 0x4601, kFionwrite = 0x4602, kFutime = 0x4603, kFtruncate = 0x4604, kFioexcept = 0x4605,
                        kFstat64 = 0x4606, kFutimeUtc = 0x4607, kXfsName = 0x6D05, kFsInfo = 0xF100, kFsUsage = 0xF101, kFGetlk = 5, kFSetlk = 6, kFSetlkw = 7;

enum Sub : unsigned {
    GET_VERSION = 0, GET_DRIVE_BITS, XFS_INIT, XFS_ROOT, XFS_LOOKUP, XFS_CREATE, XFS_GETDEV, XFS_GETXATTR, XFS_CHATTR, XFS_CHOWN, XFS_CHMOD,
    XFS_MKDIR, XFS_RMDIR, XFS_REMOVE, XFS_GETNAME, XFS_RENAME, XFS_OPENDIR, XFS_READDIR, XFS_REWINDDIR, XFS_CLOSEDIR, XFS_PATHCONF,
    XFS_DFREE, XFS_WRITELABEL, XFS_READLABEL, XFS_SYMLINK, XFS_READLINK, XFS_HARDLINK, XFS_FSCNTL, XFS_DSKCHNG, XFS_RELEASE,
    XFS_DUPCOOKIE, XFS_SYNC, XFS_MKNOD, XFS_UNMOUNT, DEV_OPEN, DEV_WRITE, DEV_READ, DEV_LSEEK, DEV_IOCTL, DEV_DATIME, DEV_CLOSE,
    DEV_SELECT, DEV_UNSELECT, XFS_STAT64
};

std::uint32_t u32(std::int32_t v) { return static_cast<std::uint32_t>(v); }

fs::path toPath(const std::string& utf8) { return fs::path(std::u8string(utf8.begin(), utf8.end())); }
std::string toUtf8(const fs::path& p) { const std::u8string u = p.generic_u8string(); return std::string(u.begin(), u.end()); }

std::string lowerStr(std::string s) { for (char& c : s) c = char(std::tolower((unsigned char)c)); return s; }
std::string upperStr(std::string s) { for (char& c : s) c = char(std::toupper((unsigned char)c)); return s; }

std::string join(const std::string& dir, const std::string& name) {
    if (dir.empty()) return name;
    return dir.back() == '/' ? dir + name : dir + "/" + name;
}

std::int32_t tosError(const std::error_code& ec, std::int32_t dflt) {
    if (!ec) return kOk;
    const std::error_condition c = ec.default_error_condition();
    if (c.category() == std::generic_category()) {
        switch (static_cast<std::errc>(c.value())) {
        case std::errc::no_such_file_or_directory: return dflt;
        case std::errc::not_a_directory: return kEpthnf;
        case std::errc::permission_denied: case std::errc::operation_not_permitted: case std::errc::read_only_file_system:
        case std::errc::is_a_directory: case std::errc::directory_not_empty: case std::errc::device_or_resource_busy:
        case std::errc::text_file_busy: return kEaccdn;
        case std::errc::file_exists: return kEexist;
        case std::errc::no_space_on_device: return kEnospc;
        case std::errc::filename_too_long: return kEnametoolong;
        case std::errc::invalid_argument: return kEinvfn;
        default: break;
        }
    }
    return dflt;
}
std::int32_t tosErrno(int e, std::int32_t dflt) { return tosError(std::error_code(e, std::generic_category()), dflt); }

// Time zone: seconds east of UTC at time t (daylight saving included).
long gmtoff(std::time_t t) {
    std::tm lt{};
    if (localtime_s(&lt, &t)) return 0;
    lt.tm_isdst = 0;
    return long(_mkgmtime(&lt) - t);
}
// The MiNT kernel applies the offset of "now" to every UTC timestamp, so older/newer ones are corrected here.
long fakeGmtoff(std::time_t t) { return gmtoff(t) - gmtoff(std::time(nullptr)); }

std::uint32_t dosTime(std::time_t t) {
    std::tm x{}; localtime_s(&x, &t);
    return std::uint32_t(((x.tm_sec & 0x3F) >> 1) | ((x.tm_min & 0x3F) << 5) | ((x.tm_hour & 0x1F) << 11));
}
std::uint32_t dosDate(std::time_t t) {
    std::tm x{}; localtime_s(&x, &t);
    return std::uint32_t(x.tm_mday | ((x.tm_mon + 1) << 5) | (std::max(x.tm_year - 80, 0) << 9));
}
std::time_t fromDosDateTime(std::uint32_t dtm) {          // (time << 16) | date, local time
    std::tm t{};
    t.tm_mday = int(dtm & 0x1F); t.tm_mon = int((dtm >> 5) & 0x0F) - 1; t.tm_year = int((dtm >> 9) & 0x7F) + 80;
    t.tm_sec = int((dtm >> 16) & 0x1F) << 1; t.tm_min = int((dtm >> 21) & 0x3F); t.tm_hour = int((dtm >> 27) & 0x1F);
    t.tm_isdst = -1;
    return std::mktime(&t);
}

std::string parentPath(const std::string& p, const std::string& root) {
    const std::size_t cut = p.find_last_of('/');
    return cut == std::string::npos || cut < root.size() ? root : p.substr(0, cut);
}

std::uint32_t fnv(const std::string& s) {
    std::uint32_t h = 2166136261u;
    for (unsigned char c : s) { h ^= c; h *= 16777619u; }
    return h ? h : 1;
}

bool hasWrongChars(const std::string& n) {
    if (n.empty()) return true;
    for (char c : n) if (c == '/' || c == '\\' || c == ':' || c == '\0' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return true;
    if (n.back() == '.' || n.back() == ' ') return true;
    std::string base = upperStr(n.substr(0, n.find('.')));
    while (!base.empty() && base.back() == ' ') base.pop_back();
    static const char* const dev[] = {"CON", "PRN", "AUX", "NUL"};
    for (const char* d : dev) if (base == d) return true;
    if (base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) && base[3] >= '1' && base[3] <= '9') return true;
    return false;
}

// Long name -> 8+3 (ARAnyM HostFs::transformFileName): the names the guest sees in TOS-domain directories.
std::string transformFileName(const std::string& source) {
    if (source == "." || source == "..") return source;
    const std::size_t dotPos = source.rfind('.');
    const bool hasDot = dotPos != std::string::npos && dotPos != 0;
    const std::ptrdiff_t len = std::ptrdiff_t(source.size());
    std::ptrdiff_t nameLen = hasDot ? std::ptrdiff_t(dotPos) : len;
    std::ptrdiff_t extLen = nameLen == len ? 0 : len - nameLen - 1;
    std::string dest = source.substr(0, 12);
    const char* dot = hasDot ? source.c_str() + dotPos : nullptr;
    std::string hashStrStore;
    if (nameLen > 8 || extLen > 3 || (nameLen <= 8 && extLen == 0 && hasDot)) {
        std::uint32_t hashValue = 0;
        for (unsigned char c : source) hashValue += (hashValue << 3) + c;
        char hs[10];
        std::snprintf(hs, sizeof hs, "%08x", hashValue);
        hs[5] = '~';
        hashStrStore = hs + 5;                                 // "~XXX"
        const char* hashStr = hashStrStore.c_str();
        dest.assign(std::max<std::size_t>(dest.size(), 16), '\0');
        std::memcpy(&dest[0], source.c_str(), std::min<std::size_t>(source.size(), 12));
        if (extLen == 0) {
            if (nameLen >= 12) { nameLen = 8; extLen = 3; dot = hashStr; }
            else {
                if (!hasDot) { nameLen = 8; dot = source.c_str() + nameLen; }
                else { nameLen = std::min<std::ptrdiff_t>(8, nameLen); dot = hashStr; }
                extLen = 3;
            }
        } else {
            nameLen = std::min<std::ptrdiff_t>(5, nameLen);
            std::memcpy(&dest[nameLen], hashStr, 4);          // "~XXX" and the NUL
            nameLen += 3;
            ++dot;
        }
        if (extLen > 0) {
            extLen = std::min<std::ptrdiff_t>(3, extLen);
            dest[nameLen] = '.';
            std::memcpy(&dest[nameLen + 1], dot, std::size_t(extLen));
        }
        dest[nameLen + extLen + 1] = '\0';
        dest.resize(std::strlen(dest.c_str()));
    }
    for (char& c : dest) if (c == ' ' || c == '.') c = '_';
    if (dot != nullptr && std::size_t(nameLen) < dest.size()) dest[nameLen] = '.';
    return upperStr(dest);
}

struct Stat { bool ok = false; bool dir = false; bool readOnly = false; std::uint64_t size = 0; std::time_t mtime = 0, atime = 0, ctime = 0; unsigned nlink = 1; };

Stat statPath(const std::string& path) {
    Stat s;
    struct _stat64 st;
    const fs::path p = toPath(path);
    if (_wstat64(p.c_str(), &st) != 0) return s;
    s.ok = true;
    s.dir = (st.st_mode & _S_IFDIR) != 0;
    s.readOnly = !(st.st_mode & _S_IWRITE);
    s.size = std::uint64_t(st.st_size);
    s.mtime = st.st_mtime; s.atime = st.st_atime ? st.st_atime : st.st_mtime; s.ctime = st.st_ctime ? st.st_ctime : st.st_mtime;
    s.nlink = st.st_nlink ? unsigned(st.st_nlink) : 1u;
    return s;
}

bool isProgramExt(const std::string& name) {
    const std::size_t d = name.rfind('.');
    if (d == std::string::npos) return false;
    const std::string e = lowerStr(name.substr(d + 1));
    return e == "prg" || e == "app" || e == "tos" || e == "ttp" || e == "gtp" || e == "acc" || e == "sh";
}

int mintToCrtFlags(std::uint16_t f) {
    int res = _O_RDONLY;
    if (f & 0x1) res = _O_WRONLY;
    if (f & 0x2) res = _O_RDWR;
    if ((f & 0x3) == 0x3) res = _O_RDONLY;                    // FreeMiNT O_EXEC
    if (f & 0x200) res |= _O_CREAT;
    if (f & 0x400) res |= _O_TRUNC;
    if (f & 0x800) res |= _O_EXCL;
    if (f & 0x008) res |= _O_APPEND;
    return res | _O_BINARY;
}

}  // namespace

struct HostFs::Info { Stat st; std::string name; std::string path; std::uint16_t dev = 0; };

HostFs::HostFs(NfMemory mem, std::vector<HostMount> mounts) : mem_(std::move(mem)), config_(std::move(mounts)) {
    for (auto& m : config_) m.letter = char(std::toupper((unsigned char)m.letter));
}
HostFs::~HostFs() = default;

std::uint32_t HostFs::driveBits() const {
    std::uint32_t bits = 0;
    for (const auto& m : config_) if (m.letter >= 'A' && m.letter <= 'Z') bits |= 1u << (m.letter - 'A');
    return bits;
}

std::string HostFs::readName(std::uint32_t addr) const {
    std::string s;
    for (unsigned i = 0; i < 1024; ++i) { const char c = char(mem_.rd8(addr + i)); if (!c) break; s.push_back(c); }
    return atariToUtf8(s);
}

void HostFs::putText(std::uint32_t addr, const std::string& utf8, std::uint32_t maxlen) const {
    const std::string a = utf8ToAtari(utf8, false);
    if (!maxlen) return;
    const std::size_t n = std::min<std::size_t>(a.size(), maxlen - 1);
    for (std::size_t i = 0; i < n; ++i) mem_.wr8(addr + std::uint32_t(i), std::uint8_t(a[i]));
    mem_.wr8(addr + std::uint32_t(n), 0);
}

HostFs::Cookie HostFs::fetch(std::uint32_t a) const {
    Cookie c;
    c.fs = rd32(a); c.dev = rd16(a + 4); c.aux = rd16(a + 6); c.index = rd32(a + 8);
    return c;
}
void HostFs::flush(std::uint32_t a, const Cookie& c) const {
    wr32(a, c.fs); wr16(a + 4, c.dev); wr16(a + 6, c.aux); wr32(a + 8, c.index);
}

std::uint32_t HostFs::newNode(const std::string& path) {
    const std::uint32_t id = nextNode_++;
    if (!nextNode_) nextNode_ = 1;
    Node n; n.path = path;
    nodes_[id] = std::move(n);
    return id;
}
HostFs::Node* HostFs::node(std::uint32_t id) {
    auto it = nodes_.find(id);
    return it == nodes_.end() ? nullptr : &it->second;
}
const HostFs::Mount* HostFs::mountOf(std::uint16_t dev) const {
    auto it = mounts_.find(dev);
    return it == mounts_.end() ? nullptr : &it->second;
}

bool HostFs::nodePath(const Cookie& c, std::string& out, const Mount*& m, std::int32_t& err) {
    m = mountOf(c.dev);
    Node* n = node(c.index);
    if (!m) { err = kEdrive; return false; }
    if (!n) { err = kEintrn; return false; }
    out = n->path;
    return true;
}

// The host name of `name` (a TOS-domain 8+3 name or a long name, any case) inside directory `dir`.
std::string HostFs::resolveChild(const Mount& m, const std::string& dir, const std::string& name) const {
    (void)m;
    const std::string cand = join(dir, name);
    std::error_code ec;
    if (fs::exists(toPath(cand), ec)) return cand;
    for (const auto& e : fs::directory_iterator(toPath(dir), fs::directory_options::skip_permission_denied, ec)) {
        const std::string en = toUtf8(e.path().filename());
        if (lowerStr(en) == lowerStr(name) || transformFileName(en) == name) return join(dir, en);
    }
    // not there yet (being created): an all-capitals TOS name becomes lower case on the host
    const bool upper = std::none_of(name.begin(), name.end(), [](unsigned char c) { return std::islower(c); });
    return join(dir, upper ? lowerStr(name) : name);
}

// ---------------------------------------------------------------------------------------------------------------------------------

std::uint32_t HostFs::call(unsigned sub, std::uint32_t sp) {
    static const bool trace = std::getenv("WST_HOSTFS_TRACE") != nullptr;
    std::int32_t r = kEinvfn;
    switch (sub) {
    case GET_VERSION: r = std::int32_t(kApiVersion); break;
    case GET_DRIVE_BITS: r = std::int32_t(driveBits()); break;
    case XFS_INIT: r = xfsInit(sp); break;
    case XFS_ROOT: r = xfsRoot(sp); break;
    case XFS_LOOKUP: r = xfsLookup(sp); break;
    case XFS_CREATE: r = xfsCreate(sp); break;
    case XFS_GETDEV: {
        const Cookie c = fetch(arg(sp, 0));
        wr32(arg(sp, 1), 0);
        const Mount* m = mountOf(c.dev);
        r = m ? std::int32_t(m->fsDevDrv) : kEdrive;
        break;
    }
    case XFS_GETXATTR: r = xfsGetxattr(arg(sp, 0), arg(sp, 1), false); break;
    case XFS_STAT64: r = xfsGetxattr(arg(sp, 0), arg(sp, 1), true); break;
    case XFS_CHATTR: r = xfsChmod(sp, true); break;
    case XFS_CHOWN: r = kOk; break;
    case XFS_CHMOD: r = xfsChmod(sp, false); break;
    case XFS_MKDIR: r = xfsMkdir(sp); break;
    case XFS_RMDIR: r = xfsRemove(sp, true); break;
    case XFS_REMOVE: r = xfsRemove(sp, false); break;
    case XFS_GETNAME: r = xfsGetname(sp); break;
    case XFS_RENAME: r = xfsRename(sp); break;
    case XFS_OPENDIR: r = xfsOpendir(sp); break;
    case XFS_READDIR: r = xfsReaddir(sp); break;
    case XFS_REWINDDIR: {
        const std::uint32_t d = arg(sp, 0);
        auto it = dirs_.find(rd32(d + 18));
        if (it != dirs_.end()) it->second.pos = 0;
        wr16(d + 12, 0);
        r = kOk;
        break;
    }
    case XFS_CLOSEDIR: {
        const std::uint32_t d = arg(sp, 0);
        dirs_.erase(rd32(d + 18));
        r = kOk;
        break;
    }
    case XFS_PATHCONF: r = xfsPathconf(sp); break;
    case XFS_DFREE: r = xfsDfree(sp); break;
    case XFS_READLABEL: r = xfsReadlabel(sp); break;
    case XFS_FSCNTL: r = xfsFscntl(sp); break;
    case XFS_DSKCHNG: r = kOk; break;
    case XFS_RELEASE: r = xfsRelease(sp); break;
    case XFS_DUPCOOKIE: r = xfsDup(sp); break;
    case DEV_OPEN: r = devOpen(sp); break;
    case DEV_WRITE: r = devWrite(sp); break;
    case DEV_READ: r = devRead(sp); break;
    case DEV_LSEEK: r = devLseek(sp); break;
    case DEV_IOCTL: r = devIoctl(sp); break;
    case DEV_DATIME: r = devDatime(sp); break;
    case DEV_CLOSE: r = devClose(sp); break;
    case DEV_SELECT: r = 1; break;
    case DEV_UNSELECT: r = kOk; break;
    default: r = kEinvfn; break;                         // WRITELABEL, SYMLINK, READLINK, HARDLINK, SYNC, MKNOD, UNMOUNT
    }
    if (trace) std::fprintf(stderr, "HOSTFS sub %u -> %d\n", sub, r);
    return u32(r);
}

// XFS_INIT(devnum, mountpoint, hostroot, halfsensitive, filesys, filesys_devdrv): the driver announces a drive; the host folder
// comes from the profile (never from the guest).
std::int32_t HostFs::xfsInit(std::uint32_t sp) {
    const std::uint16_t devnum = std::uint16_t(arg(sp, 0));
    const std::string mp = readName(arg(sp, 1));
    char letter = 0;
    if (mp.size() == 2 && mp[1] == ':') letter = mp[0];
    else if (mp.size() >= 4 && lowerStr(mp.substr(0, 3)) == "u:\\") letter = mp[3];
    else if (mp.size() >= 4 && lowerStr(mp.substr(0, 3)) == "u:/") letter = mp[3];
    letter = char(std::toupper((unsigned char)letter));
    const HostMount* cfg = nullptr;
    for (const auto& c : config_) if (c.letter == letter) cfg = &c;
    if (!cfg) return kEpthnf;
    std::error_code ec;
    fs::path root = fs::weakly_canonical(toPath(cfg->path), ec);
    if (ec || !fs::is_directory(root, ec)) return kEpthnf;
    Mount m;
    m.fsDrv = arg(sp, 4);
    m.fsDevDrv = arg(sp, 5);
    m.fsFlags = rd32(m.fsDrv + 4);
    m.root = toUtf8(root);
    while (m.root.size() > 3 && m.root.back() == '/') m.root.pop_back();
    m.readOnly = cfg->readOnly;
    m.letter = letter;
    wr32(m.fsDrv + 136, std::uint32_t(-gmtoff(std::time(nullptr))));      // time zone for the kernel (seconds west of UTC)
    mounts_[devnum] = m;
    if (letter >= 'A' && letter <= 'Z') mounts_.emplace(std::uint16_t(letter - 'A'), m);
    return kOk;
}

std::int32_t HostFs::xfsRoot(std::uint32_t sp) {
    const std::uint16_t dev = std::uint16_t(arg(sp, 0));
    const Mount* m = mountOf(dev);
    if (!m) return kEdrive;
    Cookie c; c.fs = m->fsDrv; c.dev = dev; c.aux = 0; c.index = newNode(m->root);
    flush(arg(sp, 1), c);
    return kOk;
}

std::int32_t HostFs::xfsLookup(std::uint32_t sp) {
    const std::uint32_t dirAddr = arg(sp, 0);
    const Cookie dir = fetch(dirAddr);
    const Mount* m = mountOf(dir.dev);
    Node* dn = node(dir.index);
    if (!m) return kEdrive;
    if (!dn) return kEintrn;
    const std::string name = readName(arg(sp, 1));
    Cookie res = dir;
    if (name.empty() || name == ".") {
        ++dn->refs;
        res.index = dir.index;
    } else if (name == "..") {
        if (dn->path == m->root) return kEmount;                // the kernel continues in the parent of the mount point
        res.index = newNode(parentPath(dn->path, m->root));
    } else {
        if (hasWrongChars(name)) return kEfilnf;
        const std::string path = resolveChild(*m, dn->path, name);
        if (!statPath(path).ok) return kEfilnf;
        res.index = newNode(path);
    }
    flush(dirAddr, dir);
    flush(arg(sp, 2), res);
    return kOk;
}

std::int32_t HostFs::xfsCreate(std::uint32_t sp) {
    const std::uint32_t dirAddr = arg(sp, 0);
    const Cookie dir = fetch(dirAddr);
    const Mount* m = mountOf(dir.dev);
    Node* dn = node(dir.index);
    if (!m) return kEdrive;
    if (!dn) return kEintrn;
    if (m->readOnly) return kErofs;
    const std::string name = readName(arg(sp, 1));
    if (hasWrongChars(name)) return kEfilnf;
    const std::string path = resolveChild(*m, dn->path, name);
    const fs::path p = toPath(path);
    const int fd = _wopen(p.c_str(), _O_CREAT | _O_EXCL | _O_WRONLY | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (fd < 0) return tosErrno(errno, kEfilnf);
    _close(fd);
    Cookie res = dir;
    res.index = newNode(path);
    flush(dirAddr, dir);
    flush(arg(sp, 4), res);
    return kOk;
}

void HostFs::fillXattr(const Mount& m, const Info& i, std::uint32_t b) const {
    const Stat& s = i.st;
    const std::uint32_t ino = fnv(i.path);
    std::uint32_t mode = s.dir ? 040755u : (s.readOnly ? 0100444u : 0100644u);
    if (!s.dir && isProgramExt(i.name)) mode |= 0111;
    if (s.dir && s.readOnly) mode &= ~0222u;
    wr16(b, mode);
    wr32(b + 2, ino);
    wr16(b + 6, i.dev);
    wr16(b + 8, 0);
    wr16(b + 10, s.nlink);
    wr16(b + 12, 0); wr16(b + 14, 0);
    wr32(b + 16, s.size >= 0x100000000ull ? 0xFFFFFFFFu : std::uint32_t(s.size));
    wr32(b + 20, 512);
    const std::uint64_t blocks = (s.size + 511) / 512;
    wr32(b + 24, blocks >= 0x100000000ull ? 0xFFFFFFFFu : std::uint32_t(blocks));
    if (m.fsFlags & kFsExt3) {
        wr32(b + 28, std::uint32_t(s.mtime + fakeGmtoff(s.mtime)));
        wr32(b + 32, std::uint32_t(s.atime + fakeGmtoff(s.atime)));
        wr32(b + 36, std::uint32_t(s.ctime + fakeGmtoff(s.ctime)));
    } else {
        wr16(b + 28, dosTime(s.mtime)); wr16(b + 30, dosDate(s.mtime));
        wr16(b + 32, dosTime(s.atime)); wr16(b + 34, dosDate(s.atime));
        wr16(b + 36, dosTime(s.ctime)); wr16(b + 38, dosDate(s.ctime));
    }
    wr16(b + 40, (s.dir ? 0x10 : 0) | (s.readOnly ? 0x01 : 0));
    wr16(b + 42, 0); wr32(b + 44, 0); wr32(b + 48, 0);
}

void HostFs::fillStat64(const Mount& m, const Info& i, std::uint32_t b) const {
    (void)m;
    const Stat& s = i.st;
    std::uint32_t mode = s.dir ? 040755u : (s.readOnly ? 0100444u : 0100644u);
    if (!s.dir && isProgramExt(i.name)) mode |= 0111;
    wr64(b + 0, i.dev);
    wr32(b + 8, fnv(i.path));
    wr32(b + 12, mode);
    wr32(b + 16, s.nlink);
    wr32(b + 20, 0); wr32(b + 24, 0);
    wr64(b + 28, 0);                                            // rdev
    wr64(b + 36, std::uint64_t(s.atime)); wr32(b + 44, 0);
    wr64(b + 48, std::uint64_t(s.mtime)); wr32(b + 56, 0);
    wr64(b + 60, std::uint64_t(s.ctime)); wr32(b + 68, 0);
    wr64(b + 72, s.size);
    wr64(b + 80, (s.size + 511) / 512);
    wr32(b + 88, 512);
    for (std::uint32_t o = 92; o < 128; o += 4) wr32(b + o, 0);
}

std::int32_t HostFs::xfsGetxattr(std::uint32_t cookieAddr, std::uint32_t buf, bool stat64) {
    const Cookie c = fetch(cookieAddr);
    Info i; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, i.path, m, err)) return err;
    i.st = statPath(i.path);
    if (!i.st.ok) return kEfilnf;
    i.dev = c.dev;
    const std::size_t cut = i.path.find_last_of('/');
    i.name = cut == std::string::npos ? i.path : i.path.substr(cut + 1);
    if (stat64) fillStat64(*m, i, buf); else fillXattr(*m, i, buf);
    return kOk;
}

// CHATTR (TOS attributes: bit 0 read-only) and CHMOD (Unix mode): the host only keeps the read-only flag.
std::int32_t HostFs::xfsChmod(std::uint32_t sp, bool attr) {
    const Cookie c = fetch(arg(sp, 0));
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, path, m, err)) return err;
    if (m->readOnly) return kErofs;
    const std::uint32_t v = arg(sp, 1) & 0xFFFF;
    const bool ro = attr ? (v & 1) != 0 : (v & 0222) == 0;
    std::error_code ec;
    fs::permissions(toPath(path), fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, ro ? fs::perm_options::remove : fs::perm_options::add, ec);
    return ec ? tosError(ec, kEaccdn) : kOk;
}

std::int32_t HostFs::xfsMkdir(std::uint32_t sp) {
    const Cookie dir = fetch(arg(sp, 0));
    std::string base; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(dir, base, m, err)) return err;
    if (m->readOnly) return kErofs;
    const std::string name = readName(arg(sp, 1));
    if (hasWrongChars(name)) return kEfilnf;
    const std::string path = resolveChild(*m, base, name);
    std::error_code ec;
    if (fs::exists(toPath(path), ec)) return kEexist;
    fs::create_directory(toPath(path), ec);
    return ec ? tosError(ec, kEfilnf) : kOk;
}

std::int32_t HostFs::xfsRemove(std::uint32_t sp, bool dirOnly) {
    const Cookie dir = fetch(arg(sp, 0));
    std::string base; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(dir, base, m, err)) return err;
    if (m->readOnly) return kErofs;
    const std::string name = readName(arg(sp, 1));
    if (hasWrongChars(name)) return kEfilnf;
    const std::string path = resolveChild(*m, base, name);
    const Stat s = statPath(path);
    if (!s.ok) return kEfilnf;
    if (s.dir != dirOnly) return kEaccdn;                     // unlink of a directory / rmdir of a file
    std::error_code ec;
    const fs::path p = toPath(path);
    if (s.readOnly && !s.dir) fs::permissions(p, fs::perms::owner_write, fs::perm_options::add, ec);   // Windows refuses to delete read-only files
    ec.clear();
    if (!fs::remove(p, ec) && !ec) return kEfilnf;
    return ec ? tosError(ec, kEfilnf) : kOk;
}

std::int32_t HostFs::xfsRename(std::uint32_t sp) {
    const Cookie od = fetch(arg(sp, 0)), nd = fetch(arg(sp, 2));
    std::string ob, nb; const Mount *om = nullptr, *nm = nullptr; std::int32_t err = kOk;
    if (!nodePath(od, ob, om, err) || !nodePath(nd, nb, nm, err)) return err;
    if (om->readOnly || nm->readOnly) return kErofs;
    const std::string on = readName(arg(sp, 1)), nn = readName(arg(sp, 3));
    if (hasWrongChars(on) || hasWrongChars(nn)) return kEfilnf;
    const std::string from = resolveChild(*om, ob, on);
    const std::string to = resolveChild(*nm, nb, nn);
    std::error_code ec;
    fs::rename(toPath(from), toPath(to), ec);
    return ec ? tosError(ec, kEfilnf) : kOk;
}

// GETNAME(relto, dir, buf, size): the path of `dir` below `relto`, with backslashes.
std::int32_t HostFs::xfsGetname(std::uint32_t sp) {
    const Cookie rel = fetch(arg(sp, 0)), dir = fetch(arg(sp, 1));
    std::string base, p; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(rel, base, m, err) || !nodePath(dir, p, m, err)) return err;
    while (base.size() > 1 && base.back() == '/') base.pop_back();
    if (p.size() >= base.size() && p.compare(0, base.size(), base) == 0 && (p.size() == base.size() || p[base.size()] == '/' || base.back() == '/'))
        p = p.substr(base.size());
    std::replace(p.begin(), p.end(), '/', '\\');
    const std::uint32_t size = arg(sp, 3) & 0xFFFF;
    if (p.size() + 1 > size) return kErange;
    putText(arg(sp, 2), p, size);
    return kOk;
}

std::int32_t HostFs::xfsOpendir(std::uint32_t sp) {
    const std::uint32_t d = arg(sp, 0);
    const Cookie c = fetch(d);
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, path, m, err)) return err;
    std::error_code ec;
    DirState st;
    if (path != m->root) { st.names.push_back("."); st.names.push_back(".."); }
    fs::directory_iterator it(toPath(path), fs::directory_options::skip_permission_denied, ec);
    if (ec) return tosError(ec, kEpthnf);
    for (const fs::directory_iterator end; it != end; it.increment(ec)) {
        if (ec) break;
        st.names.push_back(toUtf8(it->path().filename()));
    }
    const std::uint32_t h = nextDir_++;
    if (!nextDir_) nextDir_ = 1;
    dirs_[h] = std::move(st);
    wr16(d + 12, 0);
    wr16(d + 14, arg(sp, 1));
    wr32(d + 18, h);
    return kOk;
}

std::int32_t HostFs::xfsReaddir(std::uint32_t sp) {
    const std::uint32_t d = arg(sp, 0);
    const Cookie dc = fetch(d);
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(dc, path, m, err)) return err;
    auto it = dirs_.find(rd32(d + 18));
    if (it == dirs_.end()) return kEintrn;
    DirState& st = it->second;
    if (st.pos >= st.names.size()) return kEnmfil;
    const std::string& name = st.names[st.pos];
    const std::uint32_t buf = arg(sp, 1);
    const std::uint32_t len = arg(sp, 2) & 0xFFFF;
    const std::uint16_t flags = rd16(d + 14);
    if (flags == 0) {                                          // not the TOS domain: inode + long name
        const std::string a = utf8ToAtari(name, false);
        if (len < a.size() + 4) return kErange;
        wr32(buf, fnv(join(path, name)));
        putText(buf + 4, name, len - 4);
    } else {
        const std::string t = transformFileName(name);
        if (len < t.size()) return kErange;
        putText(buf, t, len);
    }
    Cookie res; res.fs = m->fsDrv; res.dev = dc.dev; res.aux = 0;
    res.index = newNode(name == "." ? path : name == ".." ? parentPath(path, m->root) : join(path, name));
    flush(arg(sp, 3), res);
    ++st.pos;
    wr16(d + 12, std::uint16_t(st.pos));
    return kOk;
}

std::int32_t HostFs::xfsPathconf(std::uint32_t sp) {
    const Cookie c = fetch(arg(sp, 0));
    const std::int16_t which = std::int16_t(arg(sp, 1));
    switch (which) {
    case -1: return 9;
    case 0: return 0x7FFFFFFF;           // DP_IOPEN: unlimited
    case 1: return 1;                    // DP_MAXLINKS
    case 2: return 1024;                 // DP_PATHMAX
    case 3: return 255;                  // DP_NAMEMAX
    case 4: return 4096;                 // DP_ATOMIC
    case 5: return 0;                    // DP_TRUNC: names are not truncated
    case 6: return 2;                    // DP_CASE: Windows names are case insensitive
    case 7: return 0x0FFFFFDF;           // DP_MODEATTR
    case 8: return 0x00000FFB;           // DP_XATTRFIELDS
    case 9: return 0;                    // DP_VOLNAMEMAX
    default: (void)c; return kEinvfn;
    }
}

std::int32_t HostFs::xfsDfree(std::uint32_t sp) {
    const Cookie c = fetch(arg(sp, 0));
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, path, m, err)) return err;
    std::error_code ec;
    const fs::space_info si = fs::space(toPath(path), ec);
    if (ec) return tosError(ec, kEfilnf);
    constexpr std::uint64_t bs = 4096;
    auto clamp = [](std::uint64_t v) { return v > 0xFFFFFFFFull ? 0xFFFFFFFFu : std::uint32_t(v); };
    const std::uint32_t b = arg(sp, 1);
    wr32(b, clamp(si.available / bs));
    wr32(b + 4, clamp(si.capacity / bs));
    wr32(b + 8, bs);
    wr32(b + 12, 1);
    return kOk;
}

std::int32_t HostFs::xfsReadlabel(std::uint32_t sp) {
    const Cookie c = fetch(arg(sp, 0));
    const Mount* m = mountOf(c.dev);
    const std::int16_t len = std::int16_t(arg(sp, 2));
    std::string label = "HOSTFS";
    if (m) {
        std::string r = m->root;
        while (r.size() > 1 && (r.back() == '/' || r.back() == ':')) r.pop_back();
        const std::size_t cut = r.find_last_of('/');
        const std::string last = cut == std::string::npos ? r : r.substr(cut + 1);
        if (!last.empty()) label = last;
    }
    if (len <= 0 || std::size_t(len) < label.size() + 1) return kEnametoolong;
    putText(arg(sp, 1), label, std::uint32_t(len));
    return kOk;
}

std::int32_t HostFs::xfsFscntl(std::uint32_t sp) {
    const Cookie c = fetch(arg(sp, 0));
    const std::uint16_t cmd = std::uint16_t(arg(sp, 2));
    const std::uint32_t nameAddr = arg(sp, 1), a = arg(sp, 3);
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, path, m, err)) return err;
    auto target = [&](std::string& out) -> std::int32_t {
        out = path;
        if (nameAddr) {
            const std::string n = readName(nameAddr);
            if (hasWrongChars(n)) return kEfilnf;
            out = resolveChild(*m, path, n);
        }
        return kOk;
    };
    switch (cmd) {
    case kXfsName: putText(a, "hostfs", 8); return kOk;
    case kFsInfo:
        if (a) {
            putText(a, "hostfs-xfs", 32);
            wr32(a + 32, (1u << 16) | kApiVersion);
            wr32(a + 36, 15u << 16);                          // MINT_FS_HOSTFS
            putText(a + 40, "host filesystem", 32);
        }
        return kOk;
    case kFsUsage: {
        std::error_code ec;
        const fs::space_info si = fs::space(toPath(path), ec);
        if (ec) return tosError(ec, kEfilnf);
        if (a) { wr32(a, 4096); wr64(a + 4, si.capacity / 4096); wr64(a + 12, si.available / 4096); wr64(a + 20, ~0ull); wr64(a + 28, ~0ull); }
        return kOk;
    }
    case kFutime: case kFutimeUtc: {
        if (m->readOnly) return kErofs;
        std::string t; if (const std::int32_t e = target(t)) return e;
        __utimbuf64 tb;
        if (a) {
            tb.actime = rd32(a); tb.modtime = rd32(a + 4);
            tb.actime -= fakeGmtoff(tb.actime); tb.modtime -= fakeGmtoff(tb.modtime);
        } else tb.actime = tb.modtime = std::time(nullptr);
        return _wutime64(toPath(t).c_str(), &tb) ? tosErrno(errno, kEfilnf) : kOk;
    }
    case kFtruncate: {
        if (m->readOnly) return kErofs;
        std::string t; if (const std::int32_t e = target(t)) return e;
        const int fd = _wopen(toPath(t).c_str(), _O_WRONLY | _O_BINARY, 0);
        if (fd < 0) return tosErrno(errno, kEfilnf);
        const errno_t r = _chsize_s(fd, std::int64_t(a));
        _close(fd);
        return r ? tosErrno(r, kEaccdn) : kOk;
    }
    case kFstat: case kFstat64: {
        std::string t; if (const std::int32_t e = target(t)) return e;
        Info i; i.path = t; i.st = statPath(t); i.dev = c.dev;
        if (!i.st.ok) return kEfilnf;
        const std::size_t cut = t.find_last_of('/');
        i.name = cut == std::string::npos ? t : t.substr(cut + 1);
        if (cmd == kFstat64) fillStat64(*m, i, a); else fillXattr(*m, i, a);
        return kOk;
    }
    default: return kEinvfn;
    }
}

std::int32_t HostFs::xfsDup(std::uint32_t sp) {
    const std::uint32_t newAddr = arg(sp, 0), oldAddr = arg(sp, 1);
    Cookie nc = fetch(newAddr);
    const Cookie oc = fetch(oldAddr);
    Node* on = node(oc.index);
    if (!on) return kEintrn;
    const std::string p = on->path;
    nc = oc;
    nc.index = newNode(p);
    flush(newAddr, nc);
    flush(oldAddr, oc);
    return kOk;
}

std::int32_t HostFs::xfsRelease(std::uint32_t sp) {
    const Cookie c = fetch(arg(sp, 0));
    auto it = nodes_.find(c.index);
    if (it == nodes_.end()) return kEintrn;
    if (it->second.refs == 0) return kEaccdn;
    if (--it->second.refs == 0) nodes_.erase(it);
    return kOk;
}

// ---- device (open file) calls: FILEPTR is links@0 flags@2 pos@4 (the host handle) devinfo@8 fc@12 ----

std::int32_t HostFs::devOpen(std::uint32_t sp) {
    const std::uint32_t fp = arg(sp, 0);
    const Cookie c = fetch(fp + 12);
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, path, m, err)) return err;
    Node* n = node(c.index);
    int flags = mintToCrtFlags(rd16(fp + 2));
    if (m->readOnly && (flags & (_O_WRONLY | _O_RDWR | _O_CREAT | _O_TRUNC | _O_APPEND))) return kErofs;
    if (!n->created && (flags & _O_CREAT)) { n->created = true; flags &= ~(_O_CREAT | _O_EXCL); }   // the file was just made by CREATE
    const int fd = _wopen(toPath(path).c_str(), flags, _S_IREAD | _S_IWRITE);
    if (fd < 0) return tosErrno(errno, kEfilnf);
    wr32(fp + 4, std::uint32_t(fd));
    return kOk;
}

std::int32_t HostFs::devClose(std::uint32_t sp) {
    const std::uint32_t fp = arg(sp, 0);
    if (std::int16_t(rd16(fp)) <= 0) {
        if (_close(int(rd32(fp + 4)))) return tosErrno(errno, kEio);
    }
    return kOk;
}

std::int32_t HostFs::devRead(std::uint32_t sp) {
    const std::uint32_t fp = arg(sp, 0), buf = arg(sp, 1), count = arg(sp, 2);
    const int fd = int(rd32(fp + 4));
    std::uint8_t tmp[8192];
    std::uint32_t done = 0;
    while (done < count) {
        const unsigned want = std::min<std::uint32_t>(sizeof tmp, count - done);
        const int n = _read(fd, tmp, want);
        if (n < 0) return done ? std::int32_t(done) : tosErrno(errno, kEintrn);
        if (n == 0) break;
        for (int i = 0; i < n; ++i) mem_.wr8(buf + done + std::uint32_t(i), tmp[i]);
        done += std::uint32_t(n);
        if (unsigned(n) < want) break;
    }
    return std::int32_t(done);
}

std::int32_t HostFs::devWrite(std::uint32_t sp) {
    const std::uint32_t fp = arg(sp, 0), buf = arg(sp, 1), count = arg(sp, 2);
    const int fd = int(rd32(fp + 4));
    std::uint8_t tmp[8192];
    std::uint32_t done = 0;
    while (done < count) {
        const unsigned want = std::min<std::uint32_t>(sizeof tmp, count - done);
        for (unsigned i = 0; i < want; ++i) tmp[i] = mem_.rd8(buf + done + i);
        const int n = _write(fd, tmp, want);
        if (n < 0) return done ? std::int32_t(done) : tosErrno(errno, kEintrn);
        if (n == 0) break;
        done += std::uint32_t(n);
        if (unsigned(n) < want) break;
    }
    return std::int32_t(done);
}

std::int32_t HostFs::devLseek(std::uint32_t sp) {
    const std::uint32_t fp = arg(sp, 0);
    const int fd = int(rd32(fp + 4));
    const std::int32_t off = std::int32_t(arg(sp, 1));
    const std::int16_t mode = std::int16_t(arg(sp, 2));
    int whence;
    switch (mode) { case 0: whence = SEEK_SET; break; case 1: whence = SEEK_CUR; break; case 2: whence = SEEK_END; break; default: return kEinvfn; }
    const std::int64_t r = _lseeki64(fd, off, whence);
    if (r < 0) return tosErrno(errno, kEio);
    return r > 0x7FFFFFFF ? kErange : std::int32_t(r);
}

std::int32_t HostFs::devIoctl(std::uint32_t sp) {
    const std::uint32_t fp = arg(sp, 0), buf = arg(sp, 2);
    const std::uint16_t mode = std::uint16_t(arg(sp, 1));
    const Cookie c = fetch(fp + 12);
    const int fd = int(rd32(fp + 4));
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, path, m, err)) return err;
    switch (mode) {
    case kFionwrite: wr32(buf, 1); return kOk;
    case kFionread: {
        const std::int64_t pos = _lseeki64(fd, 0, SEEK_CUR), end = _lseeki64(fd, 0, SEEK_END);
        if (pos < 0 || end < 0) return tosErrno(errno, kEio);
        _lseeki64(fd, pos, SEEK_SET);
        wr32(buf, std::uint32_t(end - pos));
        return kOk;
    }
    case kFioexcept: wr32(buf, 0); return kOk;
    case kFutime: case kFutimeUtc: {
        if (m->readOnly) return kErofs;
        __utimbuf64 tb;
        if (buf) {
            tb.actime = rd32(buf); tb.modtime = rd32(buf + 4);
            tb.actime -= fakeGmtoff(tb.actime); tb.modtime -= fakeGmtoff(tb.modtime);
        } else tb.actime = tb.modtime = std::time(nullptr);
        return _wutime64(toPath(path).c_str(), &tb) ? tosErrno(errno, kEaccdn) : kOk;
    }
    case kFGetlk: case kFSetlk: case kFSetlkw: {
        Node* n = node(c.index);
        if (!n) return kEintrn;
        if (mode == kFGetlk) wr32(buf, n->locks); else n->locks = rd32(buf);
        return kOk;
    }
    case kFtruncate: {
        if ((rd16(fp + 2) & 3) == 0) return kEaccdn;
        if (m->readOnly) return kErofs;
        const errno_t r = _chsize_s(fd, std::int64_t(rd32(buf)));
        return r ? tosErrno(r, kEaccdn) : kOk;
    }
    case kFstat: case kFstat64: {
        Info i; i.path = path; i.st = statPath(path); i.dev = c.dev;
        if (!i.st.ok) return kEfilnf;
        const std::size_t cut = path.find_last_of('/');
        i.name = cut == std::string::npos ? path : path.substr(cut + 1);
        if (buf) { if (mode == kFstat64) fillStat64(*m, i, buf); else fillXattr(*m, i, buf); }
        return kOk;
    }
    case kXfsName: if (buf) putText(buf, "hostfs", 8); return kOk;
    default: return kEinvfn;
    }
}

std::int32_t HostFs::devDatime(std::uint32_t sp) {
    const std::uint32_t fp = arg(sp, 0), dt = arg(sp, 1);
    const bool write = std::int16_t(arg(sp, 2)) != 0;
    const Cookie c = fetch(fp + 12);
    std::string path; const Mount* m = nullptr; std::int32_t err = kOk;
    if (!nodePath(c, path, m, err)) return err;
    const Stat s = statPath(path);
    if (!s.ok) return kEfilnf;
    const bool ext = (m->fsFlags & kFsExt3) != 0;
    if (write) {
        if (m->readOnly) return kErofs;
        const std::uint32_t v = rd32(dt);
        __utimbuf64 tb;
        if (ext) tb.actime = std::time_t(v) - fakeGmtoff(std::time_t(v));
        else tb.actime = fromDosDateTime(v);
        tb.modtime = tb.actime;
        return _wutime64(toPath(path).c_str(), &tb) ? tosErrno(errno, kEaccdn) : kOk;
    }
    wr32(dt, ext ? std::uint32_t(s.mtime + fakeGmtoff(s.mtime)) : ((dosTime(s.mtime) << 16) | dosDate(s.mtime)));
    return kOk;
}

}  // namespace wst
