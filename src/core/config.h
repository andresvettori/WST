#pragma once
// WST configuration: layered profiles (defaults < global < kind < program < command line).
// Every field is optional so a layer only states what it overrides.
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace wst {

enum class DiskMode { Direct, Overlay, ReadOnly };   // how writes to a floppy image are treated

struct DriveMap {                  // host folder exposed as a GEMDOS drive (GEMDOS bridge: later phase)
    char letter = 'C';             // 'C'..'P'
    std::string path;
    bool readOnly = false;          // legacy; true when mode == ReadOnly
    DiskMode mode = DiskMode::Direct; // direct: write the folder; overlay: folder untouched, changes aside; readonly
};

struct HardDisk {                  // raw hard-disk image on the ACSI bus (unit 0-7) or the IDE port (unit 0-1)
    std::string bus = "acsi";     // "acsi" | "ide"
    unsigned unit = 0;
    std::string path;
    DiskMode mode = DiskMode::Overlay;   // overlay (default): the image is never written, changes go to a side file; readonly; direct
};

struct FloppySlot {
    std::string path;              // .st / .msa
    DiskMode mode = DiskMode::Overlay;
};

struct Profile {
    // machine
    std::optional<std::string> model;          // "st" | "ste": picks the default EmuTOS ROM (192K / 256K); an explicit rom decides by its size
    std::optional<std::string> rom;            // path to TOS image
    std::optional<std::uint32_t> ramKb;
    std::optional<std::string> cpu;            // "68000" (default) | "68010" | "68020" | "68030" | "68040": Moira CPU model; only 68000/68010 are cycle-exact
    std::optional<std::uint32_t> ttRamKb;      // TT-RAM (FastRAM) at $01000000, 0..1048576 KB; needs machine.cpu 68020 or later
    std::optional<std::string> fpu;            // "none" | "68881" | "68882": floating-point coprocessor of a 68020/68030 machine; default 68882 on a TT ROM, else none
    std::optional<bool> cpuCaches;             // emulate the 68020/68030 instruction and data caches (default on); off avoids stale-code crashes of ST software that is not cache-aware
    std::optional<std::uint32_t> cpuMhz;       // 8 (default) .. 128: CPU clock; the video/IO clock stays 8 MHz (see docs/config.md)
    // storage
    std::optional<FloppySlot> floppyA, floppyB;
    std::optional<std::vector<DriveMap>> drives;   // a layer replaces the whole list
    std::optional<std::vector<HardDisk>> hardDisks;   // a layer replaces the whole list
    std::optional<std::vector<DriveMap>> hostfs;     // NatFeats HOSTFS: host folders as FreeMiNT drives (u:\<letter>, letter A..Z); modes direct | readonly
    std::optional<bool> autorunFloppies;           // floppy images (.st/.msa) boot at once (default true); false: desktop first, the disk inserted after it is up
    std::optional<bool> gemdos;                    // true: GEMDOS bridge (host folders as drives); unset/false: simple floppy of the program folder
    std::optional<std::string> onFolderChange;     // simple floppy mode, folder changed since the cache was made: "update" (default) | "ask" | "ignore"
    // video / audio / input
    std::optional<std::string> monitor;       // "color" (default) | "mono": ST monitor type; the OS picks its resolution (mono = 640x400)
    std::optional<int> scale;
    std::optional<bool> fullscreen;
    std::optional<int> volume;                 // 0..100
    std::optional<bool> captureMouse;
    std::optional<bool> joystick;     // keyboard joystick (arrows + Ctrl/Space) active from the start
    std::optional<bool> doubleClickAssist;    // host double click -> a fast click pair for TOS (its default window is ~200 ms press to press); default on
    std::optional<std::string> networkMode;     // "none" (default) | "nfeth": NatFeats Ethernet (FreeMiNT nfeth.xif driver)
    std::optional<std::string> networkBackend;  // "loopback" (test: answers ARP / ping to 10.0.2.2) | "slirp" (user-mode NAT, libslirp)
    std::optional<bool> networkHostAccess;      // slirp: the guest may reach services on the host through 10.0.2.2 (default off)
    std::optional<bool> clipboardSync;          // GEM clipboard (scrp_*) shared with the Windows clipboard (default off for now)
    std::optional<bool> clipboardNf;            // NatFeats CLIPBRD for the FreeMiNT aranym.xfs driver (u:\host\clipbrd), default off
    std::optional<std::string> clipboardFolder; // FreeMiNT: the clipboard folder (SCRAP.TXT, SCRAP.IMG) offered as a HOSTFS drive with this letter, synced with Windows (text and pictures)
    std::optional<std::string> midiOut;         // MIDI OUT: "default" (Windows default synthesizer), "none", or part of a device name; default "default"
    std::optional<std::string> midiIn;          // MIDI IN: "none" (default) or part of a device name
    std::optional<std::string> midiMt32Roms;    // folder with the MT-32 control + PCM ROM files, for midi.out = "mt32" (Munt)
};

// Later layers win field by field.
Profile merge(const Profile& base, const Profile& over);

Profile profileFromJson(const std::string& text, std::string& error);
std::string profileToJson(const Profile& p);
bool loadProfileFile(const std::filesystem::path& file, Profile& out, std::string& error);   // missing file = empty profile, true
bool saveProfileFile(const std::filesystem::path& file, const Profile& p, std::string& error);

// Directory holding config.json, kinds/<kind>.json, programs/<name>-<hash>.json, overlays/.
std::filesystem::path configDir();                       // %APPDATA%\WST (or $WST_CONFIG_DIR)
std::string programKind(const std::filesystem::path& program);   // "game" (.st/.msa), "tos", "gem", "" 
std::string programKey(const std::filesystem::path& program);    // stable file name for the per-program profile
// Overlay layer of a host-folder drive: <cfgDir>/overlays/<programKey(root)>-<LETTER>. letter==0 lists every letter that exists.
std::filesystem::path overlayDir(const std::filesystem::path& cfgDir, const std::filesystem::path& root, char letter);
std::vector<std::filesystem::path> overlayDirs(const std::filesystem::path& cfgDir, const std::filesystem::path& root, char letter);

// Resolve the effective profile for a program (or image) by merging all stored layers.
Profile resolveProfile(const std::filesystem::path& dir, const std::filesystem::path& program);

}

namespace wst {
// Profile folders: <cfgDir>/profiles/<Name>/profile.json. Relative paths inside (rom, floppies, drives, hard disks)
// are resolved against the profile's own folder, so a folder can be copied or backed up as one unit.
std::filesystem::path profilesDir(const std::filesystem::path& cfgDir);
std::vector<std::string> listProfiles(const std::filesystem::path& cfgDir);          // folder names that contain a profile.json, sorted
bool loadNamedProfile(const std::filesystem::path& cfgDir, const std::string& name, Profile& out, std::string& error,
                      std::filesystem::path* folder = nullptr);                      // false if missing/invalid; `out` has absolute paths
}
