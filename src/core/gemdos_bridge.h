#pragma once
// GEMDOS bridge: host folders appear as GEMDOS drives C:..P:. Ported from esp32ste's gemdos.c (MIT).
//
// A small cartridge at $FA0000 (run by TOS before the disk boot) installs a GEMDOS trap hook. Each
// trap #1 then lands on a hooked address inside the cartridge where the host answers calls that
// target our drives or our file handles; everything else continues to TOS. Programs on our drives
// are started with TOS's help (Pexec 5 builds the basepage, the host loads and relocates the
// program into it, then the caller's call goes on as Pexec 6).
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "st_machine.h"

namespace wst {

struct GemdosDrive {
    char letter = 'C';             // 'C'..'P'
    std::filesystem::path root;
    bool readOnly = false;
    std::filesystem::path upper;   // overlay: writes/deletes land here, root is never modified (empty: direct)
};

class GemdosBridge {
public:
    explicit GemdosBridge(StMachine& machine);
    ~GemdosBridge();
    GemdosBridge(const GemdosBridge&) = delete;
    GemdosBridge& operator=(const GemdosBridge&) = delete;

    // Configure before machine.reset(). Returns an error message (empty = ok).
    std::string configure(const std::vector<GemdosDrive>& drives);
    // Make the desktop start `program` (a host file on one of the drives) once GEM is up.
    // Returns an error if it is not under a configured drive.
    std::string setAutorun(const std::filesystem::path& program);
    // The GEM clipboard (scrp_read/scrp_write/scrp_clear): the guest is told its scrap folder is <hidden drive>:\CLIPBRD\, which is
    // `dir`\CLIPBRD on the host (the worker syncs SCRAP.TXT with the Windows clipboard). Call after configure(), before attach().
    std::string enableClipboard(const std::filesystem::path& dir);
    // Install the cartridge and PC hook into the machine.
    void attach();

    // Host path -> ST path ("C:\GAMES\FOO.PRG") if the file lives under a configured drive.
    bool toStPath(const std::filesystem::path& host, std::string& out) const;
    // The text of the desktop's EMUDESK.INF that starts an autorun program ("#Z 01 C:\X.PRG@").
    static std::string desktopInf(const std::string& stPath, bool tos);

private:
    struct Impl;
    Impl* impl_;
};

}
