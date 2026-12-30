#include "natfeats.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <deque>
#include <cstdlib>

#include "clip_text.h"
#include "hostfs.h"

namespace wst {

namespace {
constexpr std::uint32_t kEnosys = 0xFFFFFFE0u;          // TOS_ENOSYS (-32)
constexpr std::size_t kMaxPacket = 9000;                  // ARAnyM MAX_PACKET_SIZE
const std::uint8_t kMac[6] = {0x00, 'A', 'E', 'T', 'H', '0'};   // the ARAnyM default for unit 0

bool iequals(const std::string& a, const char* b) {
    std::size_t i = 0;
    for (; i < a.size() && b[i]; ++i) if (std::toupper((unsigned char)a[i]) != std::toupper((unsigned char)b[i])) return false;
    return i == a.size() && b[i] == 0;
}
}  // namespace

std::string NatFeats::readString(std::uint32_t addr, std::size_t max) const {
    std::string s;
    for (std::size_t i = 0; i < max; ++i) { const char c = char(mem_.rd8(addr + std::uint32_t(i))); if (!c) break; s.push_back(c); }
    return s;
}

std::uint32_t NatFeats::putString(std::uint32_t buf, std::uint32_t maxlen, const std::string& s) {
    if (maxlen) {
        const std::size_t n = std::min<std::size_t>(s.size(), maxlen - 1);
        for (std::size_t i = 0; i < n; ++i) mem_.wr8(buf + std::uint32_t(i), std::uint8_t(s[i]));
        mem_.wr8(buf + std::uint32_t(n), 0);
    }
    return std::uint32_t(s.size());
}

NatFeats::NatFeats(NfMemory mem) : mem_(std::move(mem)) {}
NatFeats::~NatFeats() = default;

void NatFeats::setHostFs(std::vector<HostMount> mounts) { hostfs_ = std::make_unique<HostFs>(mem_, std::move(mounts)); }

NatFeats::Feature NatFeats::featureAt(unsigned index) const {
    // Registration order: the four base features, then ETHERNET if there is a network, then CLIPBRD if there is a clipboard.
    static const Feature base[] = {Feature::Name, Feature::Version, Feature::Shutdown, Feature::Stderr};
    if (index >= 1 && index <= 4) return base[index - 1];
    unsigned next = 5;
    if (net_) { if (index == next) return Feature::Ethernet; ++next; }
    if (clip_) { if (index == next) return Feature::Clipbrd; ++next; }
    if (hostfs_ && index == next) return Feature::Hostfs;
    return Feature::None;
}

std::uint32_t NatFeats::nfId(std::uint32_t sp) {
    static const bool trace = std::getenv("WST_NFTRACE") != nullptr;
    const std::string name = readString(mem_.rd32(sp + 4), 79);
    static const char* const names[] = {"", "NF_NAME", "NF_VERSION", "NF_SHUTDOWN", "NF_STDERR", "ETHERNET", "CLIPBRD", "HOSTFS"};
    std::uint32_t id = 0;
    for (unsigned i = 1; i <= 8 && !id; ++i) {
        const Feature f = featureAt(i);
        if (f != Feature::None && iequals(name, names[int(f)])) id = i << 20;
    }
    if (trace) std::fprintf(stderr, "NF id \"%s\" -> %08X\n", name.c_str(), id);
    return id;
}

std::uint32_t NatFeats::nfCall(std::uint32_t sp) {
    const std::uint32_t fn = mem_.rd32(sp + 4);
    static const bool trace = std::getenv("WST_NFTRACE") != nullptr;
    if (trace && (fn >> 20) != 5) std::fprintf(stderr, "NF call %08X\n", fn);
    const unsigned index = fn >> 20, sub = fn & 0xFFFFF;
    const Feature feat = featureAt(index);
    if (feat == Feature::None) return 0;
    switch (feat) {
    case Feature::Name: {   // NF_NAME: (buf, maxlen) -> length of the full text
        static const char* const over = std::getenv("WST_NFNAME");   // diagnostics: pretend to be another emulator (FreeMiNT picks machine folders by this name)
        const std::string t = over ? over : (sub == 0 ? "WST" : "WST - Atari ST/STE/TT emulator");
        return putString(arg(sp, 0), arg(sp, 1), t);
    }
    case Feature::Version: return 0x00010000;                    // NF_VERSION 1.0
    case Feature::Shutdown: return 0;                            // NF_SHUTDOWN: ignored
    case Feature::Stderr: {                                      // NF_STDERR: (string)
        const std::string t = readString(arg(sp, 0), 1024);
        stderrLog_ += t;
        std::fputs(t.c_str(), stderr);
        return std::uint32_t(t.size());
    }
    case Feature::Clipbrd: return clipCall(sub, sp);
    case Feature::Hostfs: return hostfs_->call(sub, sp);
    default: return ethCall(sub, sp);
    }
}

// CLIPBRD (ARAnyM nfclipbrd_nfapi.h, version 1): GET_VERSION, OPEN(id, mode), CLOSE(id), READ(id, buf, size, pos), WRITE(id, buf, len, pos).
// The guest driver opens with mode 1 to read the host text, with anything else to hand text to the host.
std::uint32_t NatFeats::clipCall(unsigned sub, std::uint32_t sp) {
    switch (sub) {
    case 0: return 1;
    case 1: {
        clipRead_ = arg(sp, 1) == 1;
        clipBuf_.clear(); clipDirty_ = false;
        if (clipRead_ && clip_) { std::string t; if (clip_->getText(t)) clipBuf_ = utf8ToAtari(t, false); }   // LF lines: the MiNT side
        return 0;
    }
    case 2:
        if (!clipRead_ && clipDirty_ && clip_) clip_->setText(atariToUtf8(clipBuf_));
        clipBuf_.clear(); clipDirty_ = false;
        return 0;
    case 3: {
        const std::uint32_t buf = arg(sp, 1), size = arg(sp, 2), pos = arg(sp, 3);
        if (pos >= clipBuf_.size()) return 0;
        const std::uint32_t n = std::uint32_t(std::min<std::size_t>(size, clipBuf_.size() - pos));
        for (std::uint32_t i = 0; i < n; ++i) mem_.wr8(buf + i, std::uint8_t(clipBuf_[pos + i]));
        return n;
    }
    case 4: {
        const std::uint32_t buf = arg(sp, 1), len = arg(sp, 2), pos = arg(sp, 3);
        if (std::uint64_t(pos) + len > (1u << 24)) return std::uint32_t(-1);          // 16 MB is plenty of clipboard
        if (clipBuf_.size() < std::size_t(pos) + len) clipBuf_.resize(std::size_t(pos) + len, '\0');
        for (std::uint32_t i = 0; i < len; ++i) clipBuf_[pos + i] = char(mem_.rd8(buf + i));
        clipBuf_.resize(std::size_t(pos) + len);                                        // a write ends the text at its own end, as in ARAnyM
        clipDirty_ = true;
        return len;
    }
    default: return std::uint32_t(-1);
    }
}

std::uint32_t NatFeats::ethCall(unsigned sub, std::uint32_t sp) {
    static const char* const tv = std::getenv("WST_NFTRACE");   // 1: one line per ETHERNET call (not IRQ polls), plus the ethertype of each frame; 2: everything, with the first bytes of each frame
    const bool trace = tv != nullptr, full = tv && tv[0] == '2';
    if (trace && (full || (sub != kIrq && sub != kReadLength))) std::fprintf(stderr, "NFETH sub=%u a0=%08X a1=%08X a2=%08X\n", sub, arg(sp, 0), arg(sp, 1), arg(sp, 2));
    switch (sub) {
    case kGetVersion: return kEthApiVersion;
    case kIntLevelFn: return kIntLevel;
    case kIrq: {
        const std::uint32_t mask = arg(sp, 0);
        if (mask == 0) return pending_;                           // which units have an interrupt pending
        pending_ &= ~mask;                                        // acknowledge: the slot is free for the next frame
        if (!pending_) packet_.clear();
        return 0;
    }
    case kStart: case kStop: return 0;
    case kReadLength: return arg(sp, 0) == 0 ? std::uint32_t(packet_.size()) : 0;
    case kReadBlock: {
        const std::uint32_t buf = arg(sp, 1), size = arg(sp, 2);
        const std::size_t n = std::min<std::size_t>({size, packet_.size(), kMaxPacket});
        for (std::size_t i = 0; i < n; ++i) mem_.wr8(buf + std::uint32_t(i), packet_[i]);
        return 0;
    }
    case kWriteBlock: {
        const std::uint32_t buf = arg(sp, 1), size = std::min<std::uint32_t>(arg(sp, 2), kMaxPacket);
        std::vector<std::uint8_t> f(size);
        for (std::uint32_t i = 0; i < size; ++i) f[i] = mem_.rd8(buf + i);
        if (trace && size >= 14) std::fprintf(stderr, "NFETH tx %u bytes ethertype %02X%02X\n", size, f[12], f[13]);
        if (full) { std::fprintf(stderr, "NFETH txdata"); for (unsigned i = 0; i < size && i < 48; ++i) std::fprintf(stderr, " %02X", f[i]); std::fprintf(stderr, "\n"); }
        if (net_ && size) net_->send(f.data(), f.size());
        return 0;
    }
    case kGetMac: {
        if (arg(sp, 0) != 0) return 0;                            // only unit 0 exists
        const std::uint32_t buf = arg(sp, 1), size = std::min<std::uint32_t>(arg(sp, 2), 6);
        for (std::uint32_t i = 0; i < size; ++i) mem_.wr8(buf + i, kMac[i]);
        return 1;
    }
    case kGetIpHost: case kGetIpAtari: case kGetNetmask: {
        if (arg(sp, 0) != 0 || !net_) return 0;
        const std::string s = sub == kGetIpHost ? net_->hostIp() : sub == kGetIpAtari ? net_->guestIp() : net_->netmask();
        return putString(arg(sp, 1), arg(sp, 2), s);
    }
    default: return kEnosys;
    }
}

void NatFeats::tick() {
    if (!net_) return;
    net_->poll();                                                 // service host sockets even when the guest is not reading
    if (pending_) return;                                         // one slot: the next frame waits for the acknowledge
    std::vector<std::uint8_t> f;
    if (net_->receive(f) && !f.empty()) { packet_ = std::move(f); pending_ = 1; }
}

// ---------------------------------------------------------------------------------------------------------------------
namespace {
class LoopbackBackend : public NetBackend {
public:
    void send(const std::uint8_t* f, std::size_t n) override {
        if (n < 14) return;
        const unsigned type = (f[12] << 8) | f[13];
        if (type == 0x0806 && n >= 42 && f[20] == 0 && f[21] == 1 && isGw(f + 38)) {          // ARP request for the gateway / DNS
            std::vector<std::uint8_t> r(42, 0);
            std::copy(f + 6, f + 12, r.begin());                    // dst = requester
            mac(r.data() + 6, f[41]);
            r[12] = 0x08; r[13] = 0x06; r[14] = 0; r[15] = 1; r[16] = 8; r[17] = 0; r[18] = 6; r[19] = 4; r[21] = 2;
            mac(r.data() + 22, f[41]);                              // sender hardware address
            std::copy(f + 38, f + 42, r.begin() + 28);              // sender protocol address = the IP asked for
            std::copy(f + 22, f + 28, r.begin() + 32);              // target hardware = requester
            std::copy(f + 28, f + 32, r.begin() + 38);              // target protocol = requester
            q_.push_back(std::move(r));
        } else if (type == 0x0800 && n >= 34 && f[23] == 1 && isGw(f + 30) && n >= 38 && f[34] == 8) {   // ICMP echo request
            std::vector<std::uint8_t> r(f, f + n);
            std::copy(f + 6, f + 12, r.begin());
            std::copy(f, f + 6, r.begin() + 6);
            std::copy(f + 26, f + 30, r.begin() + 30);              // dst ip = src ip
            std::copy(f + 30, f + 34, r.begin() + 26);              // src ip = dst ip
            r[34] = 0; r[36] = r[37] = 0;
            unsigned sum = 0;
            for (std::size_t i = 34; i + 1 < r.size(); i += 2) sum += (r[i] << 8) | r[i + 1];
            if ((r.size() - 34) & 1) sum += r.back() << 8;
            while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
            r[36] = std::uint8_t(~sum >> 8); r[37] = std::uint8_t(~sum);
            q_.push_back(std::move(r));
        }
    }
    bool receive(std::vector<std::uint8_t>& frame) override {
        if (q_.empty()) return false;
        frame = std::move(q_.front()); q_.pop_front(); return true;
    }
private:
    static bool isGw(const std::uint8_t* ip) { return ip[0] == 10 && ip[1] == 0 && ip[2] == 2 && (ip[3] == 2 || ip[3] == 3); }
    static void mac(std::uint8_t* d, std::uint8_t last) { const std::uint8_t m[6] = {0x52, 0x55, 0x0A, 0x00, 0x02, last}; std::copy(m, m + 6, d); }
    std::deque<std::vector<std::uint8_t>> q_;
};
}  // namespace

std::unique_ptr<NetBackend> makeLoopbackBackend() { return std::make_unique<LoopbackBackend>(); }

} // namespace wst
