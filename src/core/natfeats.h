#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace wst {

// Host side of an Ethernet interface: whole frames without FCS (what the NatFeats ETHERNET driver exchanges).
class NetBackend {
public:
    virtual ~NetBackend() = default;
    virtual void send(const std::uint8_t* frame, std::size_t len) = 0;
    // Returns true and fills `frame` when a received frame is waiting (non-blocking).
    virtual bool receive(std::vector<std::uint8_t>& frame) = 0;
    // Called regularly so the backend can service its host sockets even while the guest is not reading.
    virtual void poll() {}
    // Addresses reported to the guest driver (dotted quads) for the default configuration.
    virtual std::string hostIp() const { return "10.0.2.2"; }
    virtual std::string guestIp() const { return "10.0.2.15"; }
    virtual std::string netmask() const { return "255.255.255.0"; }
};

// Test backend: no network behind it. Answers ARP requests for 10.0.2.2 / 10.0.2.3 and ICMP echo requests to them,
// so a guest driver can be exercised end to end without any host networking.
std::unique_ptr<NetBackend> makeLoopbackBackend();

// NAT to the host network through libslirp; returns nullptr when WST was built without libslirp or it fails to start.
std::unique_ptr<NetBackend> makeSlirpBackend(bool hostAccess = false);

// Host side of the GEM clipboard (what the FreeMiNT aranym.xfs driver reaches through the CLIPBRD feature): the text on the host.
class ClipboardHost {
public:
    virtual ~ClipboardHost() = default;
    virtual bool getText(std::string& utf8) = 0;       // false: no text on the clipboard
    virtual void setText(const std::string& utf8) = 0; // the guest copied something
};

// A host folder offered to FreeMiNT as a drive of the HOSTFS feature (u:\<letter>).
struct HostMount { char letter = 'H'; std::string path; bool readOnly = false; };
class HostFs;

// Guest memory access used by the NatFeats calls (supervisor view, no side effects expected).
struct NfMemory {
    std::function<std::uint8_t(std::uint32_t)> rd8;
    std::function<void(std::uint32_t, std::uint8_t)> wr8;
    std::uint32_t rd32(std::uint32_t a) const {
        return (std::uint32_t(rd8(a)) << 24) | (std::uint32_t(rd8(a + 1)) << 16) | (std::uint32_t(rd8(a + 2)) << 8) | rd8(a + 3);
    }
};

// Atari NatFeats (Native Features): opcodes $7300 (get id) and $7301 (call), both illegal on a real machine.
// The guest reaches them through a stub `dc.w $730x ; rts` called with a normal subroutine call, so the return address
// is at the stack pointer and the arguments follow it as 32-bit longs. Ids are (index + 1) << 20 in registration order.
// Features: NF_NAME, NF_VERSION, NF_SHUTDOWN, NF_STDERR and, when given, ETHERNET
// CLIPBRD (the ARAnyM clipboard feature the FreeMiNT aranym.xfs driver uses: u:\host\clipbrd\scrap.txt) and HOSTFS (host folders for hostfs.xfx), in that order
// (the FreeMiNT nfeth.xif / ARAnyM protocol, API version 5, one unit, interrupt level 3).
class NatFeats {
public:
    static constexpr std::uint32_t kEthApiVersion = 5;
    static constexpr unsigned kIntLevel = 3;

    explicit NatFeats(NfMemory mem);
    ~NatFeats();
    void setNetwork(std::unique_ptr<NetBackend> net) { net_ = std::move(net); }
    bool hasNetwork() const { return net_ != nullptr; }
    void setClipboard(std::unique_ptr<ClipboardHost> c) { clip_ = std::move(c); }
    bool hasClipboard() const { return clip_ != nullptr; }
    void setHostFs(std::vector<HostMount> mounts);   // HOSTFS: host folders as FreeMiNT drives (needs hostfs.xfx in the guest)
    bool hasHostFs() const { return hostfs_ != nullptr; }

    std::uint32_t nfId(std::uint32_t sp);     // opcode $7300 -> D0
    std::uint32_t nfCall(std::uint32_t sp);   // opcode $7301 -> D0

    // Polls the network backend (call regularly); fills the receive slot when it is free.
    void tick();
    bool irqPending() const { return pending_ != 0; }
    const std::string& stderrText() const { return stderrLog_; }

private:
    enum EthFn { kGetVersion = 0, kIntLevelFn, kIrq, kStart, kStop, kReadLength, kReadBlock, kWriteBlock, kGetMac, kGetIpHost, kGetIpAtari, kGetNetmask };
    std::uint32_t ethCall(unsigned sub, std::uint32_t sp);
    std::uint32_t clipCall(unsigned sub, std::uint32_t sp);
    enum class Feature { None, Name, Version, Shutdown, Stderr, Ethernet, Clipbrd, Hostfs };
    Feature featureAt(unsigned index) const;                // index 1..: registration order
    std::string readString(std::uint32_t addr, std::size_t max = 255) const;
    std::uint32_t putString(std::uint32_t buf, std::uint32_t maxlen, const std::string& s);
    std::uint32_t arg(std::uint32_t sp, unsigned i) const { return mem_.rd32(sp + 8 + 4 * i); }

    NfMemory mem_;
    std::unique_ptr<NetBackend> net_;
    std::unique_ptr<ClipboardHost> clip_;
    std::unique_ptr<HostFs> hostfs_;
    std::string clipBuf_;                // CLIPBRD: the text being read by the guest (ST charset) or collected from it
    bool clipRead_ = true, clipDirty_ = false;
    std::vector<std::uint8_t> packet_;   // the received frame waiting to be read (one slot, as in ARAnyM)
    unsigned pending_ = 0;               // bit n: unit n has an interrupt pending
    std::string stderrLog_;
};

} // namespace wst
