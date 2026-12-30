// NatFeats HOSTFS: host folders seen by FreeMiNT as file-system drives (u:\<letter>) through the hostfs.xfx driver.
// The driver forwards every file-system and device call of the kernel to the host (ARAnyM protocol, HOSTFS_NFAPI_VERSION 4);
// this class implements those calls on top of std::filesystem and the C runtime. Semantics follow ARAnyM's hostfs.cpp (GPL,
// read as a reference only): cookies are small host-side node ids instead of pointers.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "natfeats.h"

namespace wst {

class HostFs {
public:
    static constexpr std::uint32_t kApiVersion = 4;

    HostFs(NfMemory mem, std::vector<HostMount> mounts);
    ~HostFs();

    // `sub` is the HOSTFS sub-function (the NatFeat id minus the feature index); `sp` the guest stack pointer of the call
    // (arguments are the longs after the return address and the function code, as for every NatFeat).
    std::uint32_t call(unsigned sub, std::uint32_t sp);

    // Drive letters (bit 0 = A) the driver should mount.
    std::uint32_t driveBits() const;

private:
    struct Cookie { std::uint32_t fs = 0; std::uint16_t dev = 0, aux = 0; std::uint32_t index = 0; };
    struct Mount { std::uint32_t fsDrv = 0, fsDevDrv = 0, fsFlags = 0; std::string root; bool readOnly = false; char letter = 'H'; };
    struct Node { std::string path; bool created = false; std::uint32_t locks = 0; unsigned refs = 1; };
    struct DirState { std::vector<std::string> names; std::size_t pos = 0; };
    struct Info;

    // guest memory
    std::uint16_t rd16(std::uint32_t a) const { return std::uint16_t(mem_.rd8(a) << 8 | mem_.rd8(a + 1)); }
    std::uint32_t rd32(std::uint32_t a) const { return mem_.rd32(a); }
    void wr16(std::uint32_t a, std::uint32_t v) const { mem_.wr8(a, std::uint8_t(v >> 8)); mem_.wr8(a + 1, std::uint8_t(v)); }
    void wr32(std::uint32_t a, std::uint32_t v) const { wr16(a, v >> 16); wr16(a + 2, v); }
    void wr64(std::uint32_t a, std::uint64_t v) const { wr32(a, std::uint32_t(v >> 32)); wr32(a + 4, std::uint32_t(v)); }
    std::uint32_t arg(std::uint32_t sp, unsigned i) const { return rd32(sp + 8 + 4 * i); }
    std::string readName(std::uint32_t addr) const;                       // guest string -> UTF-8
    void putText(std::uint32_t addr, const std::string& utf8, std::uint32_t maxlen) const;   // UTF-8 -> guest string (NUL ended)
    Cookie fetch(std::uint32_t addr) const;
    void flush(std::uint32_t addr, const Cookie& c) const;

    // nodes and paths
    std::uint32_t newNode(const std::string& path);
    Node* node(std::uint32_t id);
    const Mount* mountOf(std::uint16_t dev) const;
    std::string resolveChild(const Mount& m, const std::string& dir, const std::string& name) const;
    bool nodePath(const Cookie& c, std::string& out, const Mount*& m, std::int32_t& err);

    // calls
    std::int32_t xfsInit(std::uint32_t sp);
    std::int32_t xfsRoot(std::uint32_t sp);
    std::int32_t xfsLookup(std::uint32_t sp);
    std::int32_t xfsCreate(std::uint32_t sp);
    std::int32_t xfsGetxattr(std::uint32_t cookieAddr, std::uint32_t buf, bool stat64);
    std::int32_t xfsChmod(std::uint32_t sp, bool attr);
    std::int32_t xfsMkdir(std::uint32_t sp);
    std::int32_t xfsRemove(std::uint32_t sp, bool dir);
    std::int32_t xfsGetname(std::uint32_t sp);
    std::int32_t xfsRename(std::uint32_t sp);
    std::int32_t xfsOpendir(std::uint32_t sp);
    std::int32_t xfsReaddir(std::uint32_t sp);
    std::int32_t xfsPathconf(std::uint32_t sp);
    std::int32_t xfsDfree(std::uint32_t sp);
    std::int32_t xfsReadlabel(std::uint32_t sp);
    std::int32_t xfsFscntl(std::uint32_t sp);
    std::int32_t xfsDup(std::uint32_t sp);
    std::int32_t xfsRelease(std::uint32_t sp);
    std::int32_t devOpen(std::uint32_t sp);
    std::int32_t devClose(std::uint32_t sp);
    std::int32_t devRead(std::uint32_t sp);
    std::int32_t devWrite(std::uint32_t sp);
    std::int32_t devLseek(std::uint32_t sp);
    std::int32_t devIoctl(std::uint32_t sp);
    std::int32_t devDatime(std::uint32_t sp);

    void fillXattr(const Mount& m, const Info& i, std::uint32_t buf) const;
    void fillStat64(const Mount& m, const Info& i, std::uint32_t buf) const;

    NfMemory mem_;
    std::vector<HostMount> config_;
    std::map<std::uint16_t, Mount> mounts_;
    std::unordered_map<std::uint32_t, Node> nodes_;
    std::unordered_map<std::uint32_t, DirState> dirs_;
    std::uint32_t nextNode_ = 1, nextDir_ = 1;
};

}  // namespace wst
