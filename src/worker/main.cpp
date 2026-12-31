// WST worker: one SDL host window driving one emulated Atari ST/STE machine.
#include <SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "config.h"
#include "fuji_logo.h"
#include "instance.h"
#include "ipc.h"
#include "pointer_sync.h"
#include "gemdos_bridge.h"
#include "host_floppy.h"
#include "zip_archive.h"
#include "image_games.h"
#include "st_machine.h"
#include "png_writer.h"
#include "paste_keys.h"
#include "clip_text.h"
#include "gem_img.h"
#include "win_clip_image.h"
#include "win_gem_player.h"
#include "win_midi.h"
#include "mt32_synth.h"

namespace {

// The Windows clipboard seen by the guest through the CLIPBRD native feature (FreeMiNT aranym.xfs: u:\host\clipbrd\scrap.txt).
struct SdlClipboard : wst::ClipboardHost {
    std::function<void(const std::string&)> onSet;
    bool getText(std::string& t) override {
        if (!SDL_HasClipboardText()) return false;
        char* s = SDL_GetClipboardText();
        t = s ? s : ""; if (s) SDL_free(s);
        return !t.empty();
    }
    void setText(const std::string& t) override {
        SDL_SetClipboardText(t.c_str());
        if (onSet) onSet(t);
    }
};

// SDL (USB HID) scancode -> Atari ST keyboard scancode (0 = unmapped).
std::uint8_t toStScancode(SDL_Scancode sc) {
    switch (sc) {
    case SDL_SCANCODE_ESCAPE: return 0x01;
    case SDL_SCANCODE_1: return 0x02; case SDL_SCANCODE_2: return 0x03; case SDL_SCANCODE_3: return 0x04;
    case SDL_SCANCODE_4: return 0x05; case SDL_SCANCODE_5: return 0x06; case SDL_SCANCODE_6: return 0x07;
    case SDL_SCANCODE_7: return 0x08; case SDL_SCANCODE_8: return 0x09; case SDL_SCANCODE_9: return 0x0A;
    case SDL_SCANCODE_0: return 0x0B; case SDL_SCANCODE_MINUS: return 0x0C; case SDL_SCANCODE_EQUALS: return 0x0D;
    case SDL_SCANCODE_BACKSPACE: return 0x0E; case SDL_SCANCODE_TAB: return 0x0F;
    case SDL_SCANCODE_Q: return 0x10; case SDL_SCANCODE_W: return 0x11; case SDL_SCANCODE_E: return 0x12;
    case SDL_SCANCODE_R: return 0x13; case SDL_SCANCODE_T: return 0x14; case SDL_SCANCODE_Y: return 0x15;
    case SDL_SCANCODE_U: return 0x16; case SDL_SCANCODE_I: return 0x17; case SDL_SCANCODE_O: return 0x18;
    case SDL_SCANCODE_P: return 0x19; case SDL_SCANCODE_LEFTBRACKET: return 0x1A;
    case SDL_SCANCODE_RIGHTBRACKET: return 0x1B; case SDL_SCANCODE_RETURN: return 0x1C;
    case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: return 0x1D;
    case SDL_SCANCODE_A: return 0x1E; case SDL_SCANCODE_S: return 0x1F; case SDL_SCANCODE_D: return 0x20;
    case SDL_SCANCODE_F: return 0x21; case SDL_SCANCODE_G: return 0x22; case SDL_SCANCODE_H: return 0x23;
    case SDL_SCANCODE_J: return 0x24; case SDL_SCANCODE_K: return 0x25; case SDL_SCANCODE_L: return 0x26;
    case SDL_SCANCODE_SEMICOLON: return 0x27; case SDL_SCANCODE_APOSTROPHE: return 0x28;
    case SDL_SCANCODE_GRAVE: return 0x29; case SDL_SCANCODE_LSHIFT: return 0x2A;
    case SDL_SCANCODE_BACKSLASH: return 0x60;   // US/ANSI backslash key above Enter -> the ST backslash key (the \ / | of the UK map); the ISO # key (NONUSHASH) is the ST $2B
    case SDL_SCANCODE_NONUSHASH: return 0x2B;
    case SDL_SCANCODE_Z: return 0x2C; case SDL_SCANCODE_X: return 0x2D; case SDL_SCANCODE_C: return 0x2E;
    case SDL_SCANCODE_V: return 0x2F; case SDL_SCANCODE_B: return 0x30; case SDL_SCANCODE_N: return 0x31;
    case SDL_SCANCODE_M: return 0x32; case SDL_SCANCODE_COMMA: return 0x33; case SDL_SCANCODE_PERIOD: return 0x34;
    case SDL_SCANCODE_SLASH: return 0x35; case SDL_SCANCODE_RSHIFT: return 0x36;
    case SDL_SCANCODE_LALT: case SDL_SCANCODE_RALT: return 0x38; case SDL_SCANCODE_SPACE: return 0x39;
    case SDL_SCANCODE_CAPSLOCK: return 0x3A;
    case SDL_SCANCODE_F1: return 0x3B; case SDL_SCANCODE_F2: return 0x3C; case SDL_SCANCODE_F3: return 0x3D;
    case SDL_SCANCODE_F4: return 0x3E; case SDL_SCANCODE_F5: return 0x3F; case SDL_SCANCODE_F6: return 0x40;
    case SDL_SCANCODE_F7: return 0x41; case SDL_SCANCODE_F8: return 0x42; case SDL_SCANCODE_F9: return 0x43;
    case SDL_SCANCODE_F10: return 0x44;
    case SDL_SCANCODE_HOME: return 0x47; case SDL_SCANCODE_UP: return 0x48; case SDL_SCANCODE_LEFT: return 0x4B;
    case SDL_SCANCODE_RIGHT: return 0x4D; case SDL_SCANCODE_DOWN: return 0x50;
    case SDL_SCANCODE_INSERT: return 0x52; case SDL_SCANCODE_DELETE: return 0x53;
    case SDL_SCANCODE_NONUSBACKSLASH: return 0x60;
    case SDL_SCANCODE_KP_0: return 0x70; case SDL_SCANCODE_KP_1: return 0x6D; case SDL_SCANCODE_KP_2: return 0x6E;
    case SDL_SCANCODE_KP_3: return 0x6F; case SDL_SCANCODE_KP_4: return 0x6A; case SDL_SCANCODE_KP_5: return 0x6B;
    case SDL_SCANCODE_KP_6: return 0x6C; case SDL_SCANCODE_KP_7: return 0x67; case SDL_SCANCODE_KP_8: return 0x68;
    case SDL_SCANCODE_KP_9: return 0x69; case SDL_SCANCODE_KP_PERIOD: return 0x71;
    case SDL_SCANCODE_KP_ENTER: return 0x72; case SDL_SCANCODE_KP_MINUS: return 0x4A;
    case SDL_SCANCODE_KP_PLUS: return 0x4E; case SDL_SCANCODE_KP_DIVIDE: return 0x65;
    case SDL_SCANCODE_KP_MULTIPLY: return 0x66;
    default: return 0;
    }
}

std::string findDefaultRom(const char* argv0, bool ste) {
    namespace fs = std::filesystem;
    // Search upward from the executable (stexec starts us in the program's folder), the config dir, then the cwd.
    std::vector<fs::path> starts;
    std::error_code ec;
    if (argv0) starts.push_back(fs::absolute(argv0, ec).parent_path());
    starts.push_back(wst::configDir());
    starts.push_back(fs::current_path());
    for (fs::path dir : starts) {
        for (;; dir = dir.parent_path()) {
            const fs::path candidate = ste ? dir / "roms" / "emutos-256k-1.4" / "etos256uk.img" : dir / "roms" / "emutos-192k-1.4" / "etos192uk.img";
            if (fs::exists(candidate)) return candidate.string();
            if (dir == dir.parent_path()) break;
        }
    }
    return {};
}

void usage() {
    std::fprintf(stderr,
        "Usage: worker [options] [program.prg|.tos]\n"
        "  --model st|ste  machine model (default ROM: EmuTOS 192K for ST, 256K for STE: blitter, DMA sound, Microwire)\n"
        "  --config-dir D  --profile f.json  layered profiles (see docs/config.md)\n"
        "  --profile-name N  load <config>/profiles/N/profile.json (relative paths inside it are relative to that folder)\n"
        "  game.st / game.msa  boot a floppy image (writes: overlay by default)\n"
        "  --rom file.img   EmuTOS ROM (default: roms/emutos-192k-1.4)\n"
        "  --disk file.st   floppy image in drive A (written back on exit)\n"
        "  --no-autorun     boot the desktop first; the floppy image is inserted once it is up\n"
        "  --dir folder     (legacy) pack a folder into a 720K floppy in A:\n"
        "  A program's folder (or the profile's storage.drives) is exposed as GEMDOS drive C:..\n"
        "  --acsi0..7 img   hard-disk image on the ACSI bus; --ide0/--ide1 img on the IDE port ($F00000). Writes go to an overlay side file\n"
        "                   (default); --hd-ro: read-only; --hd-direct: write the image itself (profile: storage.hardDisks[].mode)\n"
        "  --cpu 68000|68010|68020|68030|68030mmu|68040  --mhz N  (CPU model and clock; the video/IO clock stays 8 MHz)\n"
        "  --ram KB  --scale N  --frames N (exit after N frames, for tests)\n"
        "  F11 fullscreen, F12 release/capture mouse. --frames N exits after N frames (testing).\n");
}

#ifdef _WIN32
#include <windows.h>
// Fatal-error log: an unhandled exception, std::terminate or a CRT abort writes one line to <config>\worker-crash.log
// (module + offset of the faulting instruction) instead of the process vanishing without a trace.
namespace {
std::string g_crashLog;
void crashNote(const char* what, unsigned long code, void* pc) {
    HMODULE m = nullptr; char name[MAX_PATH] = "?";
    if (pc) { GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(pc), &m); if (m) GetModuleFileNameA(m, name, sizeof name); }
    std::fprintf(stderr, "FATAL %s code=%08lx at %s +%llx\n", what, code, name, static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(pc) - reinterpret_cast<ULONG_PTR>(m)));
    if (FILE* f = std::fopen(g_crashLog.c_str(), "a")) {
        std::fprintf(f, "FATAL %s code=%08lx at %s +%llx\n", what, code, name, static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(pc) - reinterpret_cast<ULONG_PTR>(m)));
        std::fclose(f);
    }
}
LONG WINAPI crashFilter(EXCEPTION_POINTERS* e) {
    crashNote("unhandled exception", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_CONTINUE_SEARCH;
}
void crashTerminate() { crashNote("std::terminate", 0, nullptr); std::abort(); }
void installCrashLog(const std::filesystem::path& dir) {
    g_crashLog = (dir / "worker-crash.log").string();
    SetUnhandledExceptionFilter(crashFilter);
    std::set_terminate(crashTerminate);
}
}
#else
namespace { void installCrashLog(const std::filesystem::path&) {} }
#endif

} // namespace

int main(int argc, char** argv) {
    std::size_t ramKb = 1024;
    int scale = 3;
    std::uint64_t exitAfterFrames = 0;
    std::string dirPath, programPath, wavPath, shotPath;
    bool turbo = false;                       // run unthrottled (benchmarks)
    bool noAutorun = false;                   // --no-autorun: floppy image inserted after the desktop is up (stexec passes it when Shift is held)
    std::string romPath, diskPath;
    wst::Profile cli;                      // command line = topmost layer
    std::filesystem::path cfgDir = wst::configDir();
    installCrashLog(cfgDir);
    std::string extraProfile, profileName;   // --profile-name N: <config>/profiles/N/profile.json (relative paths resolve inside that folder)
    std::filesystem::path profileFolder;
    std::vector<wst::HardDisk> cliDisks; wst::DiskMode cliDiskMode = wst::DiskMode::Overlay;   // --acsiN / --ide0/1 images: overlay (writes kept aside) unless --hd-ro / --hd-direct
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto lowerExt = [&] { std::string e = std::filesystem::path(a).extension().string(); for (auto& c : e) c = char(std::tolower((unsigned char)c)); return e; };
        if (a == "--rom" && i + 1 < argc) cli.rom = argv[++i];
        else if (a == "--model" && i + 1 < argc) { cli.model = argv[++i]; for (auto& c : *cli.model) c = char(std::tolower((unsigned char)c)); }
        else if (a == "--cpu" && i + 1 < argc) cli.cpu = argv[++i];
        else if (a == "--mhz" && i + 1 < argc) cli.cpuMhz = std::uint32_t(std::max(8, std::atoi(argv[++i])));
        else if (a == "--ram" && i + 1 < argc) cli.ramKb = std::uint32_t(std::strtoull(argv[++i], nullptr, 10));
        else if (a == "--scale" && i + 1 < argc) cli.scale = std::max(1, std::atoi(argv[++i]));
        else if (a == "--disk" && i + 1 < argc) cli.floppyA = wst::FloppySlot{argv[++i], wst::DiskMode::Direct};
        else if ((a == "--ide0" || a == "--ide1") && i + 1 < argc) { wst::HardDisk h; h.bus = "ide"; h.unit = a[5] - 0x30; h.path = argv[++i]; cliDisks.push_back(h); }
        else if (a == "--ide-ro" || a == "--hd-ro") cliDiskMode = wst::DiskMode::ReadOnly;
        else if (a == "--hd-direct") cliDiskMode = wst::DiskMode::Direct;
        else if (a.rfind("--acsi", 0) == 0 && a.size() == 7 && a[6] >= 0x30 && a[6] <= 0x37 && i + 1 < argc) { wst::HardDisk h; h.bus = "acsi"; h.unit = a[6] - 0x30; h.path = argv[++i]; cliDisks.push_back(h); }
        else if (a == "--dir" && i + 1 < argc) dirPath = argv[++i];
        else if (a == "--config-dir" && i + 1 < argc) cfgDir = argv[++i];
        else if (a == "--profile" && i + 1 < argc) extraProfile = argv[++i];
        else if (a == "--profile-name" && i + 1 < argc) profileName = argv[++i];
        else if (a == "--frames" && i + 1 < argc) exitAfterFrames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--wav" && i + 1 < argc) wavPath = argv[++i];
        else if (a == "--shot" && i + 1 < argc) shotPath = argv[++i];   // PNG of the last frame on exit (with --frames)
        else if (a == "--turbo") turbo = true;
        else if (a == "--no-autorun") noAutorun = true;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else if (lowerExt() == ".img") cli.rom = a;
        else if (lowerExt() == ".st" || lowerExt() == ".msa" || lowerExt() == ".stx" || lowerExt() == ".zip") programPath = a;   // floppy image to boot
        else programPath = a;
    }
    // "image.img|part:/dir|STARTER" (a game of the library that lives inside a hard-disk image): only that game's folder is copied
    // out of the image, once, into <config>/imgcache and the starter runs from there like any program folder. The image is not touched.
    {
        std::string img, idir, starter; unsigned part = 0;
        if (!programPath.empty() && wst::imageSplitSpec(programPath, img, part, idir, starter)) {
            namespace fs = std::filesystem;
            std::error_code ec;
            if (!fs::is_regular_file(img, ec)) { std::fprintf(stderr, "IMAGE: %s not found\n", img.c_str()); return 1; }
            const auto sz = fs::file_size(img, ec); const auto mt = fs::last_write_time(img, ec).time_since_epoch().count();
            std::uint64_t h = 1469598103934665603ull;
            for (unsigned char ch : idir) { h ^= static_cast<unsigned char>(std::toupper(ch)); h *= 1099511628211ull; }
            char hx[20]; std::snprintf(hx, sizeof hx, "%08x", static_cast<unsigned>(h ^ (h >> 32)));
            const std::string key = wst::programKey(fs::absolute(img, ec)) + "-" + std::to_string(sz) + "-" + std::to_string(std::uint64_t(mt) & 0xFFFFFFFFu) + "-" + std::to_string(part) + "-" + hx;
            const fs::path root = cfgDir / "imgcache", dir = root / key;
            if (!fs::exists(dir / ".wst-done", ec)) {
                fs::remove_all(dir, ec);
                std::string err;
                if (!wst::imageExtractFolder(img, part, idir, dir, 256ull << 20, err)) { std::fprintf(stderr, "IMAGE: cannot copy %s out of %s: %s\n", idir.c_str(), img.c_str(), err.c_str()); fs::remove_all(dir, ec); return 1; }
                std::ofstream(dir / ".wst-done") << img << "|" << part << ":" << idir << "\n";
                std::vector<std::pair<fs::file_time_type, fs::path>> all;                      // keep the 40 most recently prepared games
                for (const auto& d : fs::directory_iterator(root, ec)) if (d.is_directory(ec) && fs::exists(d.path() / ".wst-done", ec)) all.push_back({fs::last_write_time(d.path() / ".wst-done", ec), d.path()});
                std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
                for (std::size_t i = 40; i < all.size(); ++i) if (all[i].second != dir) fs::remove_all(all[i].second, ec);
            }
            const fs::path prog = dir / fs::path(starter);
            if (!fs::is_regular_file(prog, ec)) { std::fprintf(stderr, "IMAGE: %s is not in the copied folder\n", starter.c_str()); return 1; }
            programPath = prog.string();
            std::fprintf(stderr, "IMAGE: running %s from %s\n", starter.c_str(), dir.string().c_str());
        }
    }
    // A ZIP with no floppy image (or "archive.zip|dir/PROG.PRG" naming a program) is unpacked once into <config>/zipcache and its
    // program runs from there like any program folder (changes go to the usual overlays; the archive and the cache are not modified).
    {
        std::string za, ze;
        if (!programPath.empty() && wst::splitZipPath(programPath, za, ze)) {
            namespace fs = std::filesystem;
            const std::vector<std::string> progs = wst::zipProgramNames(za);
            std::string pick;
            if (!ze.empty()) { for (const auto& p : progs) if (p == ze) pick = p; }
            else if (wst::zipDiskNames(za).empty() && !progs.empty()) pick = progs[0];
            if (!pick.empty()) {
                std::error_code ec;
                const auto sz = fs::file_size(za, ec); const auto mt = fs::last_write_time(za, ec).time_since_epoch().count();
                const std::string key = wst::programKey(fs::absolute(za, ec)) + "-" + std::to_string(sz) + "-" + std::to_string(std::uint64_t(mt) & 0xFFFFFFFFu);
                const fs::path root = cfgDir / "zipcache", dir = root / key;
                if (!fs::exists(dir / ".wst-done", ec)) {
                    for (const auto& old : fs::directory_iterator(root, ec))                // an older version of the same archive
                        if (old.is_directory(ec) && old.path().filename().string().rfind(wst::programKey(fs::absolute(za, ec)) + "-", 0) == 0) fs::remove_all(old.path(), ec);
                    std::string err;
                    if (!wst::zipExtractAll(za, dir.string(), err)) { std::fprintf(stderr, "ZIP: %s\n", err.c_str()); fs::remove_all(dir, ec); return 1; }
                    std::ofstream(dir / ".wst-done") << za << "\n";
                }
                programPath = (dir / fs::path(pick)).string();
                std::fprintf(stderr, "ZIP: running %s from %s\n", pick.c_str(), dir.string().c_str());
            } else if (!ze.empty() && wst::zipDiskNames(za).empty()) { std::fprintf(stderr, "ZIP: '%s' not found in %s\n", ze.c_str(), za.c_str()); return 1; }
            else if (wst::zipDiskNames(za).empty()) { std::fprintf(stderr, "ZIP: no floppy image or program (.prg .app .tos .ttp) in %s\n", za.c_str()); return 1; }
        }
    }
    // Layers: global < kind < program < --profile file < command line.
    wst::Profile prof = wst::resolveProfile(cfgDir, programPath);
    if (!extraProfile.empty()) {
        wst::Profile p; std::string err;
        if (!wst::loadProfileFile(extraProfile, p, err)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        prof = wst::merge(prof, p);
    }
    if (!profileName.empty()) {
        wst::Profile p; std::string err;
        if (!wst::loadNamedProfile(cfgDir, profileName, p, err, &profileFolder)) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
        if (!p.drives) p.drives = std::vector<wst::DriveMap>{};   // a named profile is self-contained: the global config's drive folders must not replace its disks
        prof = wst::merge(prof, p);
    }
    const bool imageProgram = !programPath.empty() && (wst::programKind(programPath) == "game");
    if (imageProgram) cli.floppyA = wst::FloppySlot{programPath, prof.floppyA ? prof.floppyA->mode : wst::DiskMode::Overlay};
    if (!cliDisks.empty()) { for (auto& h : cliDisks) h.mode = cliDiskMode; cli.hardDisks = cliDisks; }   // --acsiN/--ideN replace the profile's list
    prof = wst::merge(prof, cli);
    if (prof.ramKb) ramKb = *prof.ramKb;
    if (prof.scale) scale = *prof.scale;
    if (prof.rom) romPath = *prof.rom;
    if (prof.floppyA) diskPath = prof.floppyA->path;
    // One instance per program/image, and one per named profile started without a program (two machines on the same
    // disk images would corrupt them). A bare session with no profile is not locked.
    wst::InstanceLock instanceLock;
    const bool bareProfile = programPath.empty() && !profileName.empty();
    const std::string lockTitle = !programPath.empty() ? std::filesystem::path(programPath).filename().string() : (bareProfile ? profileName : std::string());
    {
        std::string lockKey;
        if (!programPath.empty()) lockKey = wst::programKey(programPath);
        else if (bareProfile) { lockKey = "profile:" + profileName; for (auto& ch : lockKey) ch = char(std::tolower(static_cast<unsigned char>(ch))); }
        if (!lockKey.empty() && !instanceLock.acquire(lockKey)) {
            std::fprintf(stderr, "Already running: %s (focused)\n", lockTitle.c_str());
            return 0;
        }
    }
    if (imageProgram) programPath.clear();
    const bool wantSte = prof.model && *prof.model == "ste";
    if (romPath.empty()) romPath = findDefaultRom(argv[0], wantSte);

    try {
        wst::StMachine machine;
        if (romPath.empty() || !machine.loadRom(romPath)) {
            std::fprintf(stderr, "Cannot load ROM '%s'\n", romPath.c_str());
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "WST", ("Cannot load TOS/EmuTOS ROM. Set machine.rom in config.json or place roms/ next to the program.\n" + romPath).c_str(), nullptr);
            usage();
            return 1;
        }
        machine.setRamSize(ramKb * 1024);
        {   // CPU model and clock (profile machine.cpu / machine.cpuMHz, or --cpu / --mhz)
            const std::string c = prof.cpu ? *prof.cpu : (machine.isTt() ? "68030mmu" : "68000");   // TOS 3 (TT) needs the full 68030
            machine.setCpu(c == "68010" ? moira::CPUModel::M68010 : c == "68020" ? moira::CPUModel::M68020 : c == "68030mmu" ? moira::CPUModel::M68030 : c == "68030" ? moira::CPUModel::M68EC030 : c == "68040" ? moira::CPUModel::M68EC040 : moira::CPUModel::M68000);
            {   // floating-point coprocessor: a TT ROM has its 68882; others get one only when the profile asks (68020/68030 only)
                const std::string f = prof.fpu ? *prof.fpu : (machine.isTt() ? "68882" : "none");
                if (f != "none" && (c == "68000" || c == "68010" || c == "68040")) {
                    machine.setCPModel(moira::CPModel::NONE);
                    std::fprintf(stderr, "machine.fpu ignored: a %s has no coprocessor interface (use 68020 or 68030)\n", c.c_str());
                } else {
                    machine.setCPModel(f == "68881" ? moira::CPModel::M68881 : f == "68882" ? moira::CPModel::M68882 : moira::CPModel::NONE);
                    if (f != "none") std::fprintf(stderr, "FPU: MC%s coprocessor\n", f.c_str());
                }
            }
            if (prof.ttRamKb && *prof.ttRamKb) {
            if (c == "68000" || c == "68010") std::fprintf(stderr, "machine.ttRamKb ignored: TT-RAM needs machine.cpu 68020 or later\n");
            else { machine.setTtRam(std::size_t(*prof.ttRamKb) * 1024); std::fprintf(stderr, "TT-RAM: %u KB at $01000000\n", *prof.ttRamKb); }
        }
        machine.setCpuSpeed(prof.cpuMhz ? double(*prof.cpuMhz) / 8.0 : (machine.isTt() ? 4.0 : 1.0));   // the TT runs at 32 MHz
        if (prof.networkMode && *prof.networkMode == "nfeth") {   // NatFeats Ethernet for the FreeMiNT nfeth.xif driver
            const std::string be = prof.networkBackend ? *prof.networkBackend : "loopback";
            if (be == "loopback") { machine.enableNatFeats(wst::makeLoopbackBackend()); std::fprintf(stderr, "Network: NatFeats ETHERNET, loopback test backend\n"); }
            else if (be == "slirp") {
                const bool hostAccess = prof.networkHostAccess && *prof.networkHostAccess;
                if (auto nb = wst::makeSlirpBackend(hostAccess)) { machine.enableNatFeats(std::move(nb)); std::fprintf(stderr, "Network: NatFeats ETHERNET, libslirp NAT (guest 10.0.2.15, gateway 10.0.2.2, DNS 10.0.2.3), host services %s\n", hostAccess ? "reachable at 10.0.2.2" : "blocked"); }
                else std::fprintf(stderr, "Network: libslirp is not available in this build, NatFeats stay off\n");
            }
            else std::fprintf(stderr, "Network: backend '%s' is not available, NatFeats stay off\n", be.c_str());
        }
            if (c != "68000" || (prof.cpuMhz && *prof.cpuMhz != 8)) std::fprintf(stderr, "CPU: %s at %u MHz\n", c.c_str(), prof.cpuMhz ? *prof.cpuMhz : 8u);
        }
        std::filesystem::path clipDir;                         // clipboard folder (SCRAP.TXT / SCRAP.IMG), synced with the Windows clipboard: a hidden GEMDOS drive or a HOSTFS drive
        struct RemoveDir { std::filesystem::path& p; ~RemoveDir() { if (!p.empty()) { std::error_code ec; std::filesystem::remove_all(p, ec); } } } removeClipDir{clipDir};
        SdlClipboard* sdlClip = nullptr;
        if (prof.clipboardNf && *prof.clipboardNf) {      // NatFeats CLIPBRD: the host clipboard for the FreeMiNT aranym.xfs driver
            if (!machine.natFeats()) machine.enableNatFeats(nullptr);
            auto c = std::make_unique<SdlClipboard>();
            sdlClip = c.get();
            machine.natFeats()->setClipboard(std::move(c));
            std::fprintf(stderr, "Clipboard: NatFeats CLIPBRD (load aranym.xfs in FreeMiNT, XaAES clipboard = u:\\host\\clipbrd\\)\n");
        }
        if ((prof.hostfs && !prof.hostfs->empty()) || prof.clipboardFolder) {      // NatFeats HOSTFS: host folders as FreeMiNT drives (hostfs.xfs in the guest)
            if (!machine.natFeats()) machine.enableNatFeats(nullptr);
            std::vector<wst::HostMount> hm;
            if (prof.hostfs) for (const auto& d : *prof.hostfs) {
                hm.push_back({d.letter, d.path, d.readOnly});
                std::fprintf(stderr, "HOSTFS: %c: = %s (%s)\n", d.letter, d.path.c_str(), d.readOnly ? "read only" : "read and write");
            }
            if (prof.clipboardFolder) {                   // the clipboard folder as a drive (XaAES clipboard = u:/<letter>/clipbrd/)
                const char l = (*prof.clipboardFolder)[0];
                const bool taken = std::any_of(hm.begin(), hm.end(), [&](const wst::HostMount& m) { return std::toupper(static_cast<unsigned char>(m.letter)) == l; });
                std::error_code ec;
                const std::filesystem::path d = std::filesystem::temp_directory_path() / ("wst-clip-" + std::to_string(GetCurrentProcessId()));
                std::filesystem::create_directories(d / "CLIPBRD", ec);
                if (taken) std::fprintf(stderr, "Clipboard: drive %c is already a host folder, clipboard.folder ignored\n", l);
                else if (ec) std::fprintf(stderr, "Clipboard: cannot create %s: %s\n", d.string().c_str(), ec.message().c_str());
                else {
                    clipDir = d;
                    hm.push_back({l, d.string(), false});
                    std::fprintf(stderr, "Clipboard: folder drive %c: (XaAES clipboard = u:\\%c\\clipbrd\\), text and pictures shared with Windows\n", l, char(std::tolower(l)));
                }
            }
            machine.natFeats()->setHostFs(std::move(hm));
        }
        if (prof.cpuCaches && !*prof.cpuCaches) { machine.iCache.setEmulated(false); machine.dCache.setEmulated(false); std::fprintf(stderr, "CPU caches: off\n"); }
        wst::Mt32Synth mt32;   // midi.out = "mt32": Munt renders the guest's MIDI into the audio stream instead of a Windows device
        wst::WinMidi midi;     // the ACIA MIDI port <-> Windows MIDI devices (the output opens when the guest first sends a byte)
        {
            const std::string midiOutSpec = prof.midiOut ? *prof.midiOut : "default";
            if (midiOutSpec == "mt32") {
                std::fprintf(stderr, "%s\n", mt32.open(prof.midiMt32Roms ? *prof.midiMt32Roms : std::string(), wst::AtariYm2149::kSampleRate).c_str());
                machine.acia().setMidiTx([&mt32](std::uint8_t b) { mt32.sendByte(b); });
                if (std::getenv("WST_MT32_TEST")) for (std::uint8_t b : {0xC1, 0x00, 0x91, 0x3C, 0x7F, 0x91, 0x40, 0x7F, 0x91, 0x43, 0x7F}) mt32.sendByte(b);   // developer check: a C major chord on MIDI channel 2 (MT-32 part 1) at start-up
            } else {
            std::fprintf(stderr, "%s\n", midi.configureOut(midiOutSpec).c_str());
            machine.acia().setMidiTx([&midi](std::uint8_t b) { midi.sendByte(b); });
            }
            if (prof.midiIn) {
                wst::AtariAcia* ac = &machine.acia();
                std::fprintf(stderr, "%s\n", midi.configureIn(*prof.midiIn, [ac](std::uint8_t b) { ac->midiReceive(b); }).c_str());
            }
        }
        machine.setMonochrome(prof.monitor && *prof.monitor == "mono");
        machine.reset();
        if (prof.hardDisks) for (const auto& h : *prof.hardDisks) {
            std::string ovl;
            if (h.mode == wst::DiskMode::Overlay) {          // copy-on-write side file per image and slot, under <config>/overlays
                const std::filesystem::path ovlRoot = profileFolder.empty() ? cfgDir / "overlays" : profileFolder / "overlays";   // a named profile keeps its overlays inside its own folder
                std::error_code ec; std::filesystem::create_directories(ovlRoot, ec);
                ovl = (ovlRoot / (wst::programKey(h.path) + "-" + h.bus + std::to_string(h.unit) + ".hdo")).string();
            }
            const bool ro = h.mode == wst::DiskMode::ReadOnly;
            const bool ok = h.bus == "ide" ? machine.ide().attach(h.unit, h.path, ro, ovl) : machine.fdc().acsi().attach(h.unit, h.path, ro, ovl);
            if (!ok) { std::fprintf(stderr, "Cannot open %s image '%s'\n", h.bus.c_str(), h.path.c_str()); return 1; }
            std::fprintf(stderr, "Hard disk: %s %u = %s (%s)\n", h.bus.c_str(), h.unit, h.path.c_str(), (h.mode == wst::DiskMode::ReadOnly ? "read-only" : h.mode == wst::DiskMode::Direct ? "direct" : "overlay"));
        }

        // Drive A: explicit image, host folder, or a folder built around the requested program.
        // Autorun of floppy images: on by default; storage.autorunFloppies=false or --no-autorun (Shift held in
        // Explorer) starts the desktop first and inserts the image once it is up (open A: to browse or run it).
        const bool skipAutorun = imageProgram && (noAutorun || (prof.autorunFloppies && !*prof.autorunFloppies));
        bool diskPending = false;
        auto loadA = [&]() -> bool {
            wst::DiskMode dm = prof.floppyA ? prof.floppyA->mode : wst::DiskMode::Direct;
            { std::string za, ze; if (dm == wst::DiskMode::Direct && wst::splitZipPath(diskPath, za, ze)) dm = wst::DiskMode::Overlay; }   // an image from a ZIP is never written back: changes go to an overlay
            const std::string side = dm == wst::DiskMode::Overlay ? (cfgDir / "overlays" / (wst::programKey(diskPath) + ".st")).string() : "";
            if (dm == wst::DiskMode::Overlay) std::filesystem::create_directories(cfgDir / "overlays");
            if (!machine.fdc().loadDisk(0, diskPath, dm == wst::DiskMode::ReadOnly, side)) { std::fprintf(stderr, "Cannot load disk '%s'\n", diskPath.c_str()); return false; }
            return true;
        };
        if (!diskPath.empty() && skipAutorun) diskPending = true;
        else if (!diskPath.empty()) {
            if (!loadA()) return 1;
        } else if (!dirPath.empty()) {
            // Legacy: pack a folder into a 720K FAT12 floppy in A: (use drive mappings instead).
            namespace fs = std::filesystem;
            std::vector<std::uint8_t> image;
            std::string err;
            if (!wst::buildHostFloppy(fs::absolute(dirPath), {}, image, err)) { std::fprintf(stderr, "Cannot build disk: %s\n", err.c_str()); return 1; }
            machine.fdc().insertDisk(0, std::move(image));
        }

        // GEMDOS bridge: configured drive folders, plus the program's own folder when it is not under one.
        std::unique_ptr<wst::GemdosBridge> bridge;
        {
            namespace fs = std::filesystem;
            // Simple mode (default): the program's folder is packed into a 720K floppy in A:, changes kept aside.
            // GEMDOS mode (storage.gemdos=true, or explicit drives): host folders as drives C:..P:.
            // A floppy image (game) boots on a clean machine: no bridge unless storage.gemdos asks for it.
            bool useBridge = prof.gemdos ? *prof.gemdos : (!imageProgram && prof.drives && !prof.drives->empty());
            if (!programPath.empty() && !useBridge && diskPath.empty() && dirPath.empty()) {
                const fs::path prog = fs::absolute(programPath);
                wst::HostFloppyOptions fo;
                fo.autorun = prog;
                {
                    auto e = prog.extension().string();
                    std::transform(e.begin(), e.end(), e.begin(), ::tolower);
                    fo.autoFolder = (e == ".tos" || e == ".ttp");
                }
                std::vector<std::uint8_t> image;
                std::string err;
                if (wst::buildHostFloppy(prog.parent_path(), fo, image, err)) {
                    fs::create_directories(cfgDir / "overlays");
                    const std::string key = wst::programKey(prog.parent_path());
                    const fs::path base = cfgDir / "overlays" / (key + "-pack.base.st"), save = cfgDir / "overlays" / (key + "-pack.st");
                    { std::ofstream o(base, std::ios::binary); o.write(reinterpret_cast<const char*>(image.data()), std::streamsize(image.size())); }
                    // The cached changes belong to a snapshot of the folder; handle a folder that changed since.
                    {
                        const fs::path meta = cfgDir / "overlays" / (key + "-pack.meta");
                        const std::string fp = wst::folderFingerprint(prog.parent_path());
                        std::string old;
                        { std::ifstream m(meta); std::getline(m, old); }
                        bool dropSave = false;
                        if (fs::exists(save) && !old.empty() && old != fp) {
                            const std::string policy = prof.onFolderChange ? *prof.onFolderChange : "update";
                            if (policy == "update") dropSave = true;
                            else if (policy == "ask") {
                                const SDL_MessageBoxButtonData btns[] = {{SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Keep my changes"}, {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Update from folder"}};
                                const std::string text = "The folder of this program changed since the disk image was created:\n" + prog.parent_path().string() +
                                                         "\n\nUpdate from the folder (saved game data in the image is discarded) or keep the saved changes?";
                                const SDL_MessageBoxData box = {SDL_MESSAGEBOX_WARNING, nullptr, "WST", text.c_str(), 2, btns, nullptr};
                                int pressed = 1;
                                if (SDL_ShowMessageBox(&box, &pressed) != 0) pressed = 1;
                                dropSave = pressed == 0;
                            }
                        }
                        if (dropSave) { std::error_code ec; fs::remove(save, ec); }
                        if (old != fp) { std::ofstream m(meta, std::ios::trunc); m << fp << "\n"; }
                    }
                    if (!machine.fdc().loadDisk(0, base.string(), false, save.string())) { std::fprintf(stderr, "Cannot load packed floppy\n"); return 1; }
                    programPath.clear();         // booted from A:, no bridge
                } else {
                    std::fprintf(stderr, "Simple floppy mode not possible (%s); using the GEMDOS bridge\n", err.c_str());
                    useBridge = true;
                }
            }
            std::vector<wst::GemdosDrive> drives;
            if (useBridge && prof.drives) for (const auto& d : *prof.drives) {
                const fs::path root = fs::u8path(d.path);
                const bool ov = d.mode == wst::DiskMode::Overlay;
                drives.push_back({d.letter, root, d.mode == wst::DiskMode::ReadOnly,
                                  ov ? wst::overlayDir(cfgDir, root, d.letter) : fs::path()});
            }
            const fs::path prog = programPath.empty() ? fs::path() : fs::absolute(programPath);
            if (useBridge && !prog.empty()) {
                std::error_code ec;
                bool covered = false;
                for (const auto& d : drives) {
                    const fs::path rel = fs::weakly_canonical(prog, ec).lexically_relative(fs::weakly_canonical(d.root, ec));
                    if (!rel.empty() && *rel.begin() != "..") covered = true;
                }
                if (!covered) {
                    char letter = 'C';
                    for (const auto& d : drives) if (std::toupper((unsigned char)d.letter) == letter) ++letter;
                    const char dl = letter > 'P' ? 'P' : letter;
                    drives.insert(drives.begin(), {dl, prog.parent_path(), false, wst::overlayDir(cfgDir, prog.parent_path(), dl)});   // the implicit drive never modifies the original folder
                }
            }
            if (!drives.empty()) {
                bridge = std::make_unique<wst::GemdosBridge>(machine);
                std::string err = bridge->configure(drives);
                if (err.empty() && !prog.empty()) err = bridge->setAutorun(prog);
                if (!err.empty()) {
                    std::fprintf(stderr, "%s\n", err.c_str());
                    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "WST", err.c_str(), nullptr);
                    return 1;
                }
            }
            if (prof.clipboardSync && *prof.clipboardSync && !imageProgram && clipDir.empty()) {
                clipDir = fs::temp_directory_path() / ("wst-clip-" + std::to_string(GetCurrentProcessId()));
                if (!bridge) { bridge = std::make_unique<wst::GemdosBridge>(machine); bridge->configure({}); }
                const std::string err = bridge->enableClipboard(clipDir);
                if (!err.empty()) { std::fprintf(stderr, "Clipboard: %s\n", err.c_str()); clipDir.clear(); }
            }
            if (bridge) bridge->attach();
        }

        SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");   // native pixels: no Windows bitmap scaling (blurry at 200%)
        if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
            std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
            return 1;
        }
        float dpiK = 1.0f; { float ddpi = 96.f, hd = 96.f, vd = 96.f; if (SDL_GetDisplayDPI(0, &ddpi, &hd, &vd) == 0 && hd > 96.f) dpiK = hd / 96.f; }   // keep the usual window size in logical units
        const std::string baseTitle = lockTitle.empty() ? "WST" : "WST - " + lockTitle;
        SDL_Window* window = SDL_CreateWindow(baseTitle.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                              int(320 * scale * dpiK), int(240 * scale * dpiK), SDL_WINDOW_RESIZABLE);
        if (window) {   // Atari Fuji as the window / taskbar icon
            static std::vector<std::uint8_t> icon = wst::fujiRgba(64);
            if (SDL_Surface* s = SDL_CreateRGBSurfaceWithFormatFrom(icon.data(), 64, 64, 32, 64 * 4, SDL_PIXELFORMAT_RGBA32)) { SDL_SetWindowIcon(window, s); SDL_FreeSurface(s); }
        }
        SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11");     // GPU path of the modern API; falls back to SDL's default
        SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | (turbo ? 0 : SDL_RENDERER_PRESENTVSYNC)) : nullptr;
        if (!renderer && window) { SDL_SetHint(SDL_HINT_RENDER_DRIVER, ""); renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | (turbo ? 0 : SDL_RENDERER_PRESENTVSYNC)); }
        if (!renderer && window) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
        if (!renderer) {
            std::fprintf(stderr, "SDL window/renderer failed: %s\n", SDL_GetError());
            return 1;
        }
        { SDL_RendererInfo ri{}; if (SDL_GetRendererInfo(renderer, &ri) == 0) std::fprintf(stderr, "Video: SDL renderer '%s' (%s)\n", ri.name, (ri.flags & SDL_RENDERER_ACCELERATED) ? "GPU accelerated" : "software"); }
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
        SDL_Texture* texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                                 1280, 960);   // big enough for TT high
        if (!texture) { std::fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError()); return 1; }

        SDL_AudioSpec want{}, have{};
        want.freq = wst::AtariYm2149::kSampleRate; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
        SDL_AudioDeviceID audio = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
        if (audio) std::fprintf(stderr, "Audio: SDL driver '%s', %d Hz, %d ch, buffer %d samples\n", SDL_GetCurrentAudioDriver(), have.freq, have.channels, have.samples);
        if (audio) SDL_PauseAudioDevice(audio, 0);
        else std::fprintf(stderr, "Audio disabled: %s\n", SDL_GetError());
        std::vector<std::int16_t> audioBuf(8192);
        std::FILE* wav = nullptr;                          // --wav: dump the mixed 48 kHz stereo output (diagnostics)
        std::uint64_t wavFrames = 0;
        if (!wavPath.empty()) { wav = std::fopen(wavPath.c_str(), "wb"); if (wav) { unsigned char hdr[44] = {0}; std::fwrite(hdr, 1, 44, wav); } }

        bool captured = false, kbJoy = prof.joystick ? *prof.joystick : imageProgram;   // floppy games: joystick by default
        std::uint8_t joyState = 0;                       // keyboard joystick (port 1): bit0 up,1 down,2 left,3 right,7 fire
        std::uint8_t padBits = 0;                        // physical gamepad, ORed with the keyboard joystick
        SDL_GameController* pad = nullptr;
        auto pushJoy = [&] { machine.ikbd().joystick(1, std::uint8_t(joyState | padBits)); };
        SDL_GameController* pad2 = nullptr;              // second gamepad: STE pad B
        std::uint32_t kpad = 0;                          // Jagpad keypad keys held on the keyboard (STE, while the keyboard joystick is on)
        auto openPad = [&] {
            for (int i = 0; i < SDL_NumJoysticks(); ++i) {
                if (!SDL_IsGameController(i) || (pad && pad2)) continue;
                SDL_GameController* c = SDL_GameControllerOpen(i);
                if (!c || c == pad || c == pad2) continue;
                (pad ? pad2 : pad) = c;
                std::fprintf(stderr, "Gamepad %s: %s\n", pad2 == c ? "2 (pad B)" : "1", SDL_GameControllerName(c));
            }
        };
        openPad();
        wst::PointerSync pointer;
        struct { unsigned width = 320, height = 200; } lastFb;
        double vpX = 0, vpY = 0, vpW = 1, vpH = 1;      // the ST picture within the window (0..1), set when drawing
        std::string notice;                     // short message shown in the title for a few seconds (drag and drop results)
        Uint64 noticeUntil = 0;
        auto refreshTitle = [&]() {
            SDL_SetWindowTitle(window, (baseTitle + (captured ? "  [mouse captured - F12 releases]" : "  [F12 captures mouse]") + (kbJoy ? "  [joystick: arrows + Ctrl/Space - F8 off]" : "  [F8 = joystick]") + (notice.empty() ? "" : "  [" + notice + "]")).c_str());
        };
        auto setNotice = [&](const std::string& t) { notice = t; noticeUntil = SDL_GetTicks64() + 6000; refreshTitle(); };
        if (sdlClip) sdlClip->onSet = [&](const std::string& t) { setNotice("Copied " + std::to_string(t.size()) + " characters from the guest"); };
        auto capture = [&](bool on) {
            captured = on;
            SDL_SetRelativeMouseMode(on ? SDL_TRUE : SDL_FALSE);
            SDL_ShowCursor(on ? SDL_ENABLE : SDL_DISABLE);   // integrated: the ST draws its own pointer
            pointer.lost();
            refreshTitle();
        };

        // Drag and drop onto the window: a .st/.msa image replaces the floppy in A:; anything else (files, folders) is packed
        // into a 720K transfer floppy in A:. The drive reads "empty" (write protect set) for a while first, which is how TOS
        // notices that the disk was changed (the WP signal is what it watches; see Hatari's floppy transition).
        struct SwapJob { bool active = false; std::vector<std::uint8_t> image; std::string path, side; bool wp = false; std::uint64_t atVbl = 0; bool boot = false; } swapJob;
        std::vector<std::string> dropList;
        // Paste: the host clipboard text is typed into the guest as key events (two per VBL, ~25 characters a second).
        std::uint64_t clipLastVbl = 0; std::size_t clipHostHash = 0; std::int64_t clipScrapStamp = 0, clipScrapSize = -1, clipImgStamp = 0, clipImgSize = -1, clipGemStamp = 0, clipGemSize = -1; unsigned long clipSeq = wst::clipboardSequence();
        std::vector<wst::KeyEv> pasteQueue; std::size_t pastePos = 0;
        int pasteHeldVbls = 0; int pasteWait = 0; const int pasteGap = std::getenv("WST_PASTE_GAP") ? std::max(1, std::atoi(std::getenv("WST_PASTE_GAP"))) : 2;   // VBLs between key events (FreeMiNT drops keys sent faster)
        auto startPaste = [&]() {
            char* t = SDL_GetClipboardText();
            std::string text = t ? t : ""; if (t) SDL_free(t);
            if (text.empty()) { setNotice("Clipboard has no text"); return; }
            if (text.size() > 20000) { text.resize(20000); }
            pasteQueue.clear(); pastePos = 0;
            pasteHeldVbls = 0;
            for (std::uint8_t m : {std::uint8_t(0x1D), std::uint8_t(0x2A), std::uint8_t(0x36), std::uint8_t(0x38)}) pasteQueue.push_back({m, false});   // let go of Ctrl/Shift/Alt held for the shortcut
            static wst::KeyLayout layout; static bool layoutTried = false;
            if (!layoutTried) { layoutTried = true; wst::findKeyLayout(machine.romImage().data(), machine.romImage().size(), layout); }   // the ROM's own keyboard tables
            const unsigned skipped = wst::textToKeys(text, pasteQueue, layout.valid ? &layout : nullptr);
            if (std::getenv("WST_PASTE_TRACE")) { std::fprintf(stderr, "PASTE text %zu chars, layout %d, rom %zu bytes, skipped %u, queue %zu; unshift 1E=%02X 30=%02X 2E=%02X 39=%02X; text:", text.size(), int(layout.valid), machine.romImage().size(), skipped, pasteQueue.size(), layout.unshift[0x1E], layout.unshift[0x30], layout.unshift[0x2E], layout.unshift[0x39]); for (std::size_t i = 0; i < text.size() && i < 24; ++i) std::fprintf(stderr, " %02X", unsigned(static_cast<unsigned char>(text[i]))); std::fprintf(stderr, "\n"); }
            setNotice("Pasting " + std::to_string(text.size()) + " characters" + (skipped ? " (" + std::to_string(skipped) + " without a key skipped)" : ""));
        };
        // A "boot disk" starts a game or demo by itself: an executable boot sector (words add up to 0x1234) or an AUTO folder in
        // the root (TOS always puts the FAT right after the single boot sector, whatever the BPB says about reserved sectors).
        auto isBootDisk = [](const std::string& p) {
            wst::AtariDmaFdc probe;
            if (!probe.loadDisk(0, p, true)) return false;
            const std::vector<std::uint8_t>& d = probe.disk(0).data;
            if (d.size() < 512) return false;
            unsigned sum = 0;
            for (unsigned i = 0; i < 512; i += 2) sum += unsigned(d[i]) << 8 | d[i + 1];
            if ((sum & 0xFFFF) == 0x1234) return true;
            const unsigned bps = d[0x0B] | d[0x0C] << 8, nfats = d[0x10], rootEnt = d[0x11] | d[0x12] << 8, spf = d[0x16] | d[0x17] << 8;
            if (bps != 512 || nfats < 1 || nfats > 2 || spf == 0 || rootEnt == 0 || rootEnt > 512) return false;
            const std::size_t root = std::size_t(1 + nfats * spf) * 512;
            for (unsigned i = 0; i < rootEnt && root + (i + 1) * 32 <= d.size(); ++i) {
                const std::uint8_t* e = &d[root + i * 32];
                if (e[0] == 0) break;
                if (std::memcmp(e, "AUTO       ", 11) == 0 && (e[11] & 0x10)) return true;
            }
            return false;
        };
        auto handleDrop = [&](const std::vector<std::string>& items) {
            namespace fs = std::filesystem;
            if (items.empty()) return;
            auto lowerExt = [](const std::string& p) { std::string x = fs::path(p).extension().string(); for (auto& ch : x) ch = char(std::tolower(static_cast<unsigned char>(ch))); return x; };
            if (items.size() == 1 && lowerExt(items[0]) == ".zip" && wst::zipDiskNames(items[0]).empty()) { setNotice(wst::zipProgramNames(items[0]).empty() ? "No floppy image or program in that ZIP" : "A ZIP with a program is opened from Explorer or the command line, not dropped"); return; }
            std::vector<std::uint8_t> image; std::string path, side, what; bool wp = false;
            if (items.size() == 1 && (lowerExt(items[0]) == ".st" || lowerExt(items[0]) == ".msa" || lowerExt(items[0]) == ".stx" || (lowerExt(items[0]) == ".zip" && !wst::zipDiskNames(items[0]).empty()))) {
                wst::DiskMode dm = prof.floppyA ? prof.floppyA->mode : wst::DiskMode::Overlay;   // safe unless the profile says otherwise
                path = items[0]; { std::string za, ze; if (dm == wst::DiskMode::Direct && wst::splitZipPath(path, za, ze)) dm = wst::DiskMode::Overlay; } wp = dm == wst::DiskMode::ReadOnly;
                if (dm == wst::DiskMode::Overlay) { side = (cfgDir / "overlays" / (wst::programKey(path) + ".st")).string(); std::error_code ec; fs::create_directories(cfgDir / "overlays", ec); }
                what = fs::path(path).filename().string();
            } else {
                std::error_code ec;
                std::uintmax_t total = 0;
                for (const auto& it : items) {
                    if (fs::is_directory(it, ec)) { for (const auto& f : fs::recursive_directory_iterator(it, ec)) if (f.is_regular_file(ec)) total += f.file_size(ec); }
                    else total += fs::file_size(it, ec);
                }
                if (total > 700u * 1024) { setNotice("Too big for a 720K floppy (" + std::to_string(total / 1024) + " KB)"); return; }
                const fs::path tmp = fs::temp_directory_path(ec) / ("wst-drop-" + std::to_string(GetCurrentProcessId()));
                fs::remove_all(tmp, ec); fs::create_directories(tmp, ec);
                for (const auto& it : items) fs::copy(fs::path(it), tmp / fs::path(it).filename(), fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
                std::string err;
                const bool built = wst::buildHostFloppy(tmp, {}, image, err);
                fs::remove_all(tmp, ec);
                if (!built) { setNotice("Cannot build the floppy: " + err); return; }
                what = items.size() == 1 ? fs::path(items[0]).filename().string() : std::to_string(items.size()) + " items";
            }
            bool boot = (SDL_GetModState() & KMOD_CTRL) != 0;      // Ctrl: boot from the dropped disk without asking
            if (!path.empty() && !boot && isBootDisk(path)) {
                // A game or demo disk boots by itself but may not be readable as a data disk from a running desktop,
                // so ask what to do (other images are simply inserted) (this blocks the window until answered).
                std::string shown = what.size() > 70 ? what.substr(0, 67) + "..." : what;   // the box would grow as wide as the long catalogue names
                const std::string msg = shown + "\n\nThis is a boot disk (game or demo).\n\n"
                                        "Yes: restart the machine and boot from it\n"
                                        "No: only insert it in drive A: (the running session stays as it is)\n"
                                        "Cancel: do nothing";
                auto wide = [](const std::string& s) { const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0); std::wstring w(n > 0 ? n : 1, L'\0'); MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n); return w; };
                SDL_SysWMinfo wmi; SDL_VERSION(&wmi.version);
                HWND owner = SDL_GetWindowWMInfo(window, &wmi) ? wmi.info.win.window : nullptr;
                const int r = MessageBoxW(owner, wide(msg).c_str(), L"Floppy image dropped", MB_YESNOCANCEL | MB_ICONQUESTION | MB_SETFOREGROUND);
                const int choice = r == IDYES ? 0 : r == IDNO ? 1 : 2;
                if (choice == 2) { setNotice("Drop cancelled"); return; }
                boot = choice == 0;
            }
            machine.fdc().ejectDisk(0);                                    // flushes the previous disk; the drive now reads write protected
            swapJob.active = true; swapJob.image = std::move(image); swapJob.path = path; swapJob.side = side; swapJob.wp = wp;
            swapJob.boot = boot;
            swapJob.atVbl = boot ? 0 : machine.vblCount() + 40;
            setNotice(boot ? "Booting from " + what : "A: changing disk (" + what + ")");
        };
        // Ctrl+PageDown / Ctrl+PageUp: next / previous floppy image of the ZIP that A: came from (multi-disk games).
        auto cycleZipDisk = [&](int dir) {
            namespace fs = std::filesystem;
            std::string za, ze;
            if (!wst::splitZipPath(machine.fdc().disk(0).path, za, ze)) { setNotice("The disk in A: does not come from a ZIP"); return; }
            const std::vector<std::string> names = wst::zipDiskNames(za);
            if (names.size() < 2) { setNotice("The ZIP has a single disk image"); return; }
            std::size_t idx = 0;
            for (std::size_t i = 0; i < names.size(); ++i) if (names[i] == ze) idx = i;
            const std::size_t next = (idx + names.size() + (dir > 0 ? 1 : names.size() - 1)) % names.size();
            const wst::DiskMode dm = prof.floppyA ? prof.floppyA->mode : wst::DiskMode::Overlay;
            const std::string path = za + "|" + names[next];
            std::string side;
            if (dm != wst::DiskMode::ReadOnly) { side = (cfgDir / "overlays" / (wst::programKey(path) + ".st")).string(); std::error_code ec; fs::create_directories(cfgDir / "overlays", ec); }
            machine.fdc().ejectDisk(0);
            swapJob.active = true; swapJob.image.clear(); swapJob.path = path; swapJob.side = side; swapJob.wp = dm == wst::DiskMode::ReadOnly; swapJob.boot = false;
            swapJob.atVbl = machine.vblCount() + 40;
            setNotice("A: changing to " + names[next] + " (" + std::to_string(next + 1) + "/" + std::to_string(names.size()) + ")");
        };
        instanceLock.tag(window);
        capture(prof.captureMouse && *prof.captureMouse);
        if (prof.fullscreen && *prof.fullscreen) SDL_SetWindowFullscreen(window, SDL_WINDOW_FULLSCREEN_DESKTOP);
        const int volume = prof.volume ? *prof.volume : 100;

        // Control channel for the tray (pause/resume/reset/close/info).
        static std::atomic<bool> paused{false}, resetReq{false}, closeReq{false};   // static: read by the pipe thread until exit
        static std::atomic<std::uintptr_t> hwndValue{0};
        {
            const std::string progName = lockTitle;
            wst::ipc::serve([&, progName](const std::string& cmd) -> std::string {
                if (cmd == "pause") { paused = true; return "ok\n"; }
                if (cmd == "resume") { paused = false; return "ok\n"; }
                if (cmd == "reset") { resetReq = true; return "ok\n"; }
                if (cmd == "close") { closeReq = true; return "ok\n"; }
                if (cmd == "info")
                    return "pid=" + std::to_string(GetCurrentProcessId()) + "\nname=" + (progName.empty() ? "EmuTOS desktop" : progName) +
                           "\npaused=" + (paused ? "1" : "0") + "\nhwnd=" + std::to_string(hwndValue.load()) + "\n";
                return "error=unknown command\n";
            });
        }
        bool running = true, left = false, right = false;
        // Double-click assist: TOS accepts a double click only within ~200 ms press to press (its default speed), tighter than a host's. When SDL reports clicks==2 and the first press is older than that, a fast press+release is injected before the real press, so TOS sees press, release, press.
        const bool dcAssist = !prof.doubleClickAssist || *prof.doubleClickAssist;
        struct BtnEv { int frames; bool down; };
        std::vector<BtnEv> btnQueue; Uint32 lastLeftDown = 0; bool leftWanted = false;
        std::uint64_t lastFrame = machine.framebuffer().frameNumber;
        std::uint64_t shown = 0;
        const double frameMs = 1000.0 / 50.0;
        double nextFrameAt = static_cast<double>(SDL_GetTicks64());
        {
            SDL_SysWMinfo wm; SDL_VERSION(&wm.version);
            if (SDL_GetWindowWMInfo(window, &wm)) hwndValue = reinterpret_cast<std::uintptr_t>(wm.info.win.window);
        }
        while (running) {
            if (closeReq) running = false;
            if (resetReq.exchange(false)) { machine.reset(); }
            SDL_Event e;
            int mdx = 0, mdy = 0;
            while (SDL_PollEvent(&e)) {
                switch (e.type) {
                case SDL_QUIT: running = false; break;
                case SDL_DROPBEGIN: dropList.clear(); break;
                case SDL_DROPFILE: if (e.drop.file) { dropList.emplace_back(e.drop.file); SDL_free(e.drop.file); } break;
                case SDL_DROPCOMPLETE: handleDrop(dropList); dropList.clear(); break;
                case SDL_CONTROLLERDEVICEADDED: openPad(); break;
                case SDL_CONTROLLERDEVICEREMOVED:
                    if (pad2 && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad2))) { SDL_GameControllerClose(pad2); pad2 = nullptr; }
                    else if (pad && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) { SDL_GameControllerClose(pad); pad = pad2; pad2 = nullptr; padBits = 0; pushJoy(); }
                    break;
                case SDL_KEYDOWN: case SDL_KEYUP: {
                    const bool down = e.type == SDL_KEYDOWN;
                    if (pastePos < pasteQueue.size()) {   // typing the clipboard: host keys (the user letting go of Ctrl/Shift) must not mix with the pasted ones; Esc aborts
                        if (down && e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) { pasteQueue.clear(); pastePos = 0; for (std::uint8_t m : {std::uint8_t(0x1D), std::uint8_t(0x2A), std::uint8_t(0x36), std::uint8_t(0x38)}) machine.ikbd().keyEvent(m, false); setNotice("Paste cancelled"); }
                        break;
                    }
                    if (down && !e.key.repeat && (SDL_GetModState() & KMOD_CTRL) && (e.key.keysym.scancode == SDL_SCANCODE_PAGEDOWN || e.key.keysym.scancode == SDL_SCANCODE_PAGEUP)) { cycleZipDisk(e.key.keysym.scancode == SDL_SCANCODE_PAGEDOWN ? 1 : -1); break; }
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F12) { capture(!captured); break; }
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F11 && !e.key.repeat) {
                        const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
                        SDL_SetWindowFullscreen(window, fs ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                        break;
                    }
                    if (down && e.key.keysym.scancode == SDL_SCANCODE_F8 && !e.key.repeat) {
                        kbJoy = !kbJoy; joyState = 0; kpad = 0; pushJoy(); capture(captured);
                        break;
                    }
                    if (e.key.keysym.scancode == SDL_SCANCODE_F9) { if (down && !e.key.repeat) startPaste(); break; }   // F9: type the Windows clipboard into the guest (a system key, like F8: nothing reaches the guest, so no Ctrl/Shift state to untangle)
                    if (kbJoy) {
                        std::uint8_t bit = 0;
                        switch (e.key.keysym.scancode) {
                        case SDL_SCANCODE_UP: bit = 0x01; break; case SDL_SCANCODE_DOWN: bit = 0x02; break;
                        case SDL_SCANCODE_LEFT: bit = 0x04; break; case SDL_SCANCODE_RIGHT: bit = 0x08; break;
                        case SDL_SCANCODE_LCTRL: case SDL_SCANCODE_RCTRL: case SDL_SCANCODE_SPACE: bit = 0x80; break; default: break;
                        }
                        if (bit) { joyState = down ? (joyState | bit) : (joyState & ~bit); pushJoy(); break; }
                    }
                    if (kbJoy && wantSte) {   // Jagpad keypad on the keyboard: digit row (and numpad), - = *, = = #
                        std::uint32_t k = 0;
                        using P = wst::AtariStePads;
                        switch (e.key.keysym.scancode) {
                        case SDL_SCANCODE_1: case SDL_SCANCODE_KP_1: k = P::Key1; break; case SDL_SCANCODE_2: case SDL_SCANCODE_KP_2: k = P::Key2; break;
                        case SDL_SCANCODE_3: case SDL_SCANCODE_KP_3: k = P::Key3; break; case SDL_SCANCODE_4: case SDL_SCANCODE_KP_4: k = P::Key4; break;
                        case SDL_SCANCODE_5: case SDL_SCANCODE_KP_5: k = P::Key5; break; case SDL_SCANCODE_6: case SDL_SCANCODE_KP_6: k = P::Key6; break;
                        case SDL_SCANCODE_7: case SDL_SCANCODE_KP_7: k = P::Key7; break; case SDL_SCANCODE_8: case SDL_SCANCODE_KP_8: k = P::Key8; break;
                        case SDL_SCANCODE_9: case SDL_SCANCODE_KP_9: k = P::Key9; break; case SDL_SCANCODE_0: case SDL_SCANCODE_KP_0: k = P::Key0; break;
                        case SDL_SCANCODE_MINUS: case SDL_SCANCODE_KP_MULTIPLY: k = P::KeyStar; break;
                        case SDL_SCANCODE_EQUALS: case SDL_SCANCODE_KP_DIVIDE: k = P::KeyHash; break;
                        default: break;
                        }
                        if (k) { kpad = down ? (kpad | k) : (kpad & ~k); break; }
                    }
                    if (e.key.repeat) break;
                    if (const std::uint8_t st = toStScancode(e.key.keysym.scancode)) machine.ikbd().keyEvent(st, down);
                    break;
                }
                case SDL_MOUSEMOTION:
                    if (captured) { mdx += e.motion.xrel; mdy += e.motion.yrel; break; }
                    {
                        int winW = 1, winH = 1;
                        SDL_GetWindowSize(window, &winW, &winH);
                        const double nx = (double(e.motion.x) / winW - vpX) / vpW, ny = (double(e.motion.y) / winH - vpY) / vpH;
                        pointer.setScreen(int(lastFb.width), int(lastFb.height));
                        if (machine.ikbd().mouseMode() == wst::AtariIkbd::MouseMode::Absolute) machine.ikbd().mouseAbsoluteNormalized(nx, ny);
                        else for (const auto& mv : pointer.target(nx, ny)) machine.ikbd().mouseMove(mv.first, mv.second);
                    }
                    break;
                case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: {
                    const bool down = e.type == SDL_MOUSEBUTTONDOWN;

                    if (e.button.button == SDL_BUTTON_LEFT && dcAssist) {
                        if (down) {
                            const Uint32 nowT = SDL_GetTicks();
                            if (e.button.clicks == 2 && nowT - lastLeftDown > 150 && btnQueue.empty()) { btnQueue.push_back({0, true}); btnQueue.push_back({2, false}); }
                            lastLeftDown = nowT;
                        }
                        leftWanted = down;
                        if (!btnQueue.empty()) { btnQueue.push_back({2, down}); break; }
                    }
                    if (e.button.button == SDL_BUTTON_LEFT) left = down;
                    if (e.button.button == SDL_BUTTON_RIGHT) right = down;
                    { static std::FILE* ml = std::getenv("WST_MOUSELOG") ? std::fopen((std::string(std::getenv("TEMP") ? std::getenv("TEMP") : ".") + "\\wst_mouse.log").c_str(), "w") : nullptr; if (ml) { std::fprintf(ml, "t=%u vbl=%llu %s button=%d clicks=%d x=%d y=%d\n", SDL_GetTicks(), (unsigned long long)machine.vblCount(), down ? "DOWN" : "UP", e.button.button, e.button.clicks, e.button.x, e.button.y); std::fflush(ml); } }
                    machine.ikbd().mouseButtons(left, right);
                    break;
                }
                case SDL_WINDOWEVENT:
                    if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) { pointer.lost(); left = right = false; machine.ikbd().mouseButtons(false, false); }
                    else if (e.window.event == SDL_WINDOWEVENT_ENTER) pointer.lost();
                    break;
                default: break;
                }
            }
            if (pad) {
                auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(pad, b) != 0; };
                const int ax = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTX), ay = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
                std::uint8_t b = 0;
                if (btn(SDL_CONTROLLER_BUTTON_DPAD_UP) || ay < -12000) b |= 0x01;
                if (btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN) || ay > 12000) b |= 0x02;
                if (btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT) || ax < -12000) b |= 0x04;
                if (btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || ax > 12000) b |= 0x08;
                if (btn(SDL_CONTROLLER_BUTTON_A) || btn(SDL_CONTROLLER_BUTTON_B) || btn(SDL_CONTROLLER_BUTTON_X) || btn(SDL_CONTROLLER_BUTTON_Y) ||
                    btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) || btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) b |= 0x80;
                if (b != padBits) { padBits = b; pushJoy(); }
            }
            {   // STE pad A (joypad / Jagpad ports, STE model only): the gamepad plus the keyboard joystick
                std::uint32_t pb = ((joyState & 0x80) ? wst::AtariStePads::A : 0) | kpad;
                if (pad) {
                    auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(pad, b) != 0; };
                    if (btn(SDL_CONTROLLER_BUTTON_A)) pb |= wst::AtariStePads::A;
                    if (btn(SDL_CONTROLLER_BUTTON_B)) pb |= wst::AtariStePads::B;
                    if (btn(SDL_CONTROLLER_BUTTON_X)) pb |= wst::AtariStePads::C;
                    if (btn(SDL_CONTROLLER_BUTTON_Y) || btn(SDL_CONTROLLER_BUTTON_BACK)) pb |= wst::AtariStePads::Option;
                    if (btn(SDL_CONTROLLER_BUTTON_START)) pb |= wst::AtariStePads::Pause;
                    if (btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) pb |= wst::AtariStePads::KeyStar;
                    if (btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) pb |= wst::AtariStePads::KeyHash;
                }
                machine.stePads().set(0, std::uint8_t((joyState | padBits) & 0x0F), pb);
                if (pad2) {   // second gamepad: STE pad B (same layout as pad A)
                    auto btn = [&](SDL_GameControllerButton b) { return SDL_GameControllerGetButton(pad2, b) != 0; };
                    const int ax = SDL_GameControllerGetAxis(pad2, SDL_CONTROLLER_AXIS_LEFTX), ay = SDL_GameControllerGetAxis(pad2, SDL_CONTROLLER_AXIS_LEFTY);
                    std::uint8_t d = 0; std::uint32_t qb = 0;
                    if (btn(SDL_CONTROLLER_BUTTON_DPAD_UP) || ay < -12000) d |= 1;
                    if (btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN) || ay > 12000) d |= 2;
                    if (btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT) || ax < -12000) d |= 4;
                    if (btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) || ax > 12000) d |= 8;
                    if (btn(SDL_CONTROLLER_BUTTON_A)) qb |= wst::AtariStePads::A;
                    if (btn(SDL_CONTROLLER_BUTTON_B)) qb |= wst::AtariStePads::B;
                    if (btn(SDL_CONTROLLER_BUTTON_X)) qb |= wst::AtariStePads::C;
                    if (btn(SDL_CONTROLLER_BUTTON_Y) || btn(SDL_CONTROLLER_BUTTON_BACK)) qb |= wst::AtariStePads::Option;
                    if (btn(SDL_CONTROLLER_BUTTON_START)) qb |= wst::AtariStePads::Pause;
                    if (btn(SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) qb |= wst::AtariStePads::KeyStar;
                    if (btn(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) qb |= wst::AtariStePads::KeyHash;
                    machine.stePads().set(1, d, qb);
                }
            }
            if (mdx || mdy) machine.ikbd().mouseMove(mdx, mdy);
            if (!btnQueue.empty()) {   // paced button events of the double-click assist (one step per frame)
                if (btnQueue.front().frames > 0) --btnQueue.front().frames;
                while (!btnQueue.empty() && btnQueue.front().frames == 0) { left = btnQueue.front().down; machine.ikbd().mouseButtons(left, right); btnQueue.erase(btnQueue.begin()); if (!btnQueue.empty() && btnQueue.front().frames > 0) break; }
            }

            // Emulate one PAL frame (until the next VBL), paced at 50 Hz.
            const double now = static_cast<double>(SDL_GetTicks64());
            if (paused) nextFrameAt = now;
            else if (turbo || now >= nextFrameAt) {
                const std::uint64_t vbl = machine.vblCount(), cyc0 = machine.totalCycles();
                while (machine.vblCount() == vbl) machine.executeInstructions(500);
                // Pace by the emulated duration of this frame (50 Hz PAL, 60 Hz TT / NTSC, 71 Hz mono): a fixed 50 Hz made 60 Hz frames run 17 % slow,
                // so the DMA made fewer samples than the device ate (the queue ran dry: "beep beep") and the guest ran slow.
                double fms = double(machine.totalCycles() - cyc0) * 1000.0 / 8021247.0;
                if (fms < 5.0 || fms > 40.0) fms = frameMs;
                nextFrameAt = std::max(nextFrameAt + fms, now - 4 * fms);
                if (diskPending && machine.vblCount() >= 500) { diskPending = false; loadA(); }   // desktop is up: insert the image
                if (!clipDir.empty() && (machine.vblCount() % 25) == 0 && machine.vblCount() != clipLastVbl) {
                    clipLastVbl = machine.vblCount();
                    namespace fs = std::filesystem;
                    std::error_code ec;
                    const fs::path dir = clipDir / "CLIPBRD", scrap = dir / "SCRAP.TXT", scrapImg = dir / "SCRAP.IMG", scrapGem = dir / "SCRAP.GEM";
                    auto sig = [&](const fs::path& p, std::int64_t& stamp, std::int64_t& size) {
                        std::error_code e; const bool ex = fs::exists(p, e);
                        stamp = ex ? fs::last_write_time(p, e).time_since_epoch().count() : 0; size = ex ? std::int64_t(fs::file_size(p, e)) : -1;
                    };
                    auto readAll = [](const fs::path& p) { std::ifstream in(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()); };
                    // Older SCRAP.* go first (a stale format must not win over the new one); the new file is written aside and renamed so the guest never reads it half written.
                    auto dropScrap = [&]() {
                        for (const auto& e : fs::directory_iterator(dir, ec)) {
                            std::string n = e.path().filename().string(); for (auto& ch : n) ch = char(std::toupper(static_cast<unsigned char>(ch)));
                            if (n.rfind("SCRAP.", 0) == 0 && n != "SCRAP.TMP") { std::error_code e2; fs::remove(e.path(), e2); }
                        }
                    };
                    // Windows -> Atari: text (SCRAP.TXT) or, when there is no text, a picture (SCRAP.IMG, colour XIMG)
                    bool wroteScrap = false;
                    if (SDL_HasClipboardText()) {
                        char* t = SDL_GetClipboardText();
                        const std::string host = t ? t : ""; if (t) SDL_free(t);
                        const std::size_t h = std::hash<std::string>{}(host);
                        if (!host.empty() && h != clipHostHash) {
                            clipHostHash = h; clipSeq = wst::clipboardSequence();
                            const fs::path tmp = dir / "SCRAP.TMP";
                            { std::ofstream o(tmp, std::ios::binary | std::ios::trunc); const std::string a = wst::utf8ToAtari(host); o.write(a.data(), std::streamsize(a.size())); }
                            dropScrap();
                            fs::rename(tmp, scrap, ec);
                            wroteScrap = true;
                        }
                    } else if (wst::clipboardSequence() != clipSeq) {
                        clipSeq = wst::clipboardSequence();
                        wst::RgbImage im;
                        if (wst::clipboardHasImage() && wst::getClipboardImage(im)) {
                            const auto img = wst::encodeGemImg(im);
                            if (!img.empty()) {
                                const fs::path tmp = dir / "SCRAP.TMP";
                                { std::ofstream o(tmp, std::ios::binary | std::ios::trunc); o.write(reinterpret_cast<const char*>(img.data()), std::streamsize(img.size())); }
                                dropScrap();
                                fs::rename(tmp, scrapImg, ec);
                                clipHostHash = 0; wroteScrap = true;
                                setNotice("Picture " + std::to_string(im.w) + "x" + std::to_string(im.h) + " sent to the guest (SCRAP.IMG)");
                            }
                        }
                    }
                    if (wroteScrap) { sig(scrap, clipScrapStamp, clipScrapSize); sig(scrapImg, clipImgStamp, clipImgSize); sig(scrapGem, clipGemStamp, clipGemSize); }
                    // Atari -> Windows: a program wrote SCRAP.TXT, SCRAP.IMG and/or SCRAP.GEM. A metafile that draws (not just the wrapper GEM Paint writes
                    // around its IMG) goes to Windows as a vector enhanced metafile plus its raster; otherwise the IMG, otherwise the text.
                    std::int64_t ts, tz, is, iz, gs, gz; sig(scrap, ts, tz); sig(scrapImg, is, iz); sig(scrapGem, gs, gz);
                    if (ts != clipScrapStamp || tz != clipScrapSize || is != clipImgStamp || iz != clipImgSize || gs != clipGemStamp || gz != clipGemSize) {
                        const bool imgChanged = is != clipImgStamp || iz != clipImgSize, gemChanged = gs != clipGemStamp || gz != clipGemSize;
                        clipScrapStamp = ts; clipScrapSize = tz; clipImgStamp = is; clipImgSize = iz; clipGemStamp = gs; clipGemSize = gz;
                        const std::string text = tz > 0 ? wst::atariToUtf8(readAll(scrap)) : std::string();
                        bool done = false;
                        if (gz > 0 && gemChanged && !(imgChanged && is > gs)) {
                            const std::string raw = readAll(scrapGem);
                            wst::GemMeta meta; wst::RgbImage ras; void* emf = nullptr;
                            if (wst::parseGemMeta(reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size(), meta) && wst::gemMetaHasDrawing(meta) && wst::renderGemMeta(meta, ras, &emf)) {
                                clipHostHash = text.empty() ? 0 : std::hash<std::string>{}(text);
                                if (wst::setClipboardContent(text, &ras, emf)) { clipSeq = wst::clipboardSequence(); setNotice("Copied a drawing (" + std::to_string(meta.recs.size()) + " GEM records) from the guest"); done = true; }
                            }
                        }
                        wst::RgbImage im; bool haveImg = false;
                        if (!done && iz > 0) { const std::string raw = readAll(scrapImg); haveImg = wst::decodeGemImg(reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size(), im); }
                        if (done) {
                        } else if (haveImg && (imgChanged || text.empty())) {
                            clipHostHash = text.empty() ? 0 : std::hash<std::string>{}(text);
                            if (wst::setClipboardContent(text, &im)) { clipSeq = wst::clipboardSequence(); setNotice("Copied a " + std::to_string(im.w) + "x" + std::to_string(im.h) + " picture from the guest"); }
                        } else if (!text.empty()) {
                            clipHostHash = std::hash<std::string>{}(text); SDL_SetClipboardText(text.c_str()); clipSeq = wst::clipboardSequence();
                            setNotice("Copied " + std::to_string(text.size()) + " characters from the guest");
                        }
                    }
                }
                const bool pasteHeld = pastePos == 0 && (SDL_GetModState() & (KMOD_CTRL | KMOD_SHIFT | KMOD_ALT | KMOD_GUI)) && ++pasteHeldVbls < 150;   // wait (3 s at most) until the user lets go of the shortcut keys
                if (pastePos < pasteQueue.size() && !pasteHeld && ++pasteWait >= pasteGap) { pasteWait = 0; { static const bool ptr = std::getenv("WST_PASTE_TRACE") != nullptr; if (ptr) std::fprintf(stderr, "PASTE send %02X %s\n", pasteQueue[pastePos].sc, pasteQueue[pastePos].down ? "down" : "up"); } machine.ikbd().keyEvent(pasteQueue[pastePos].sc, pasteQueue[pastePos].down); ++pastePos; }   // one key event every pasteGap VBLs: a key stays down for a whole gap, as a real keypress does
                if (pastePos >= pasteQueue.size() && !pasteQueue.empty()) { pasteQueue.clear(); pastePos = 0; }
                if (swapJob.active && machine.vblCount() >= swapJob.atVbl) {                       // drag and drop: the new disk goes in
                    swapJob.active = false;
                    const bool ok = swapJob.path.empty() ? machine.fdc().insertDisk(0, std::move(swapJob.image)) : machine.fdc().loadDisk(0, swapJob.path, swapJob.wp, swapJob.side);
                    if (ok && swapJob.boot) machine.reset();
                    setNotice(ok ? (swapJob.boot ? "Rebooted from the new disk" : "A: new disk inserted") : "Cannot load that disk image");
                }
                if (!notice.empty() && SDL_GetTicks64() > noticeUntil) { notice.clear(); refreshTitle(); }
            }
            {
                // Keep ~100 ms queued: drop surplus if the host falls behind, never starve the device.
                const std::size_t queued = audio ? SDL_GetQueuedAudioSize(audio) / 4 : 0;
                // The emulator makes audio at exactly the rate the device eats it, so a queue that ever reaches 0 never recovers and any scheduling hiccup (the
                // Windows timer is ~15 ms) is heard as a drop-out. Whenever the queue is empty, prime a cushion of silence (80 ms) so jitter is absorbed.
                if (audio && queued == 0 && !paused) { static const std::vector<std::int16_t> cushion(2 * 3840, 0); SDL_QueueAudio(audio, cushion.data(), static_cast<Uint32>(cushion.size() * sizeof(std::int16_t))); }
                std::size_t n;
                while ((n = machine.drainAudio(audioBuf.data(), audioBuf.size() / 2)) > 0) {
                    mt32.mixInto(audioBuf.data(), n);
                    if (volume < 100) for (std::size_t k = 0; k < n * 2; ++k) audioBuf[k] = std::int16_t(audioBuf[k] * volume / 100);
                    if (wav) { std::fwrite(audioBuf.data(), 4, n, wav); wavFrames += n; }
                    if (audio && queued < wst::AtariYm2149::kSampleRate / 5) SDL_QueueAudio(audio, audioBuf.data(), static_cast<Uint32>(n * 4));
                }
            }
            {   // WST_PERF=1: once a second, emulated frames per host second and the audio queue (underruns = chopped sound)
                static const bool perf = std::getenv("WST_PERF") != nullptr;
                static Uint64 t0 = SDL_GetTicks64(); static std::uint64_t v0 = machine.vblCount(); static std::size_t minQ = ~std::size_t(0), maxQ = 0; static unsigned dry = 0;
                if (perf) {
                    const std::size_t q = audio ? SDL_GetQueuedAudioSize(audio) / 4 : 0;
                    minQ = std::min(minQ, q); maxQ = std::max(maxQ, q); if (audio && q == 0) ++dry;
                    const Uint64 tn = SDL_GetTicks64();
                    if (tn - t0 >= 1000) {
                        std::fprintf(stderr, "PERF %.1f emu frames/s (50 = real time)  audio queue min=%zu max=%zu frames  empty-queue loops=%u\n", double(machine.vblCount() - v0) * 1000.0 / double(tn - t0), minQ, maxQ, dry);
                        t0 = tn; v0 = machine.vblCount(); minQ = ~std::size_t(0); maxQ = 0; dry = 0;
                    }
                }
            }
            const auto& fb = machine.framebuffer();
            if (fb.frameNumber != lastFrame) {
                lastFrame = fb.frameNumber;
                { const SDL_Rect up{0, 0, static_cast<int>(fb.width), static_cast<int>(fb.height)}; SDL_UpdateTexture(texture, &up, fb.pixels.data(), static_cast<int>(fb.stride) * 4); }
                if (exitAfterFrames && ++shown >= exitAfterFrames) {
                    running = false;
                    if (!shotPath.empty()) wst::writePng(shotPath.c_str(), fb.pixels.data(), fb.width, fb.height, fb.stride);
                }
            }
            if (fb.width >= 1280 && lastFb.width < 1280) { int cw = 0, ch = 0; SDL_GetWindowSize(window, &cw, &ch); if (cw < 1280 || ch < 960) {
                    SDL_Rect ub{}; int bt = 0, bl = 0, bb = 0, br = 0; const int di = SDL_GetWindowDisplayIndex(window);
                    if (di < 0 || SDL_GetDisplayUsableBounds(di, &ub) != 0) ub = {0, 0, 1280, 960};
                    SDL_GetWindowBordersSize(window, &bt, &bl, &bb, &br);
                    int w = 1280, h = 960; const int maxW = ub.w - bl - br, maxH = ub.h - bt - bb;   // never larger than the usable desktop (DPI-scaled laptops)
                    if (h > maxH) { h = maxH; w = h * 4 / 3; }
                    if (w > maxW) { w = maxW; h = w * 3 / 4; }
                    SDL_SetWindowSize(window, w, h); SDL_SetWindowPosition(window, ub.x + (ub.w - w - bl - br) / 2 + bl, ub.y + bt + (ub.h - h - bt - bb) / 2);
                } }   // TT high: open at 1:1 (crisp 8x16 font)
            SDL_RenderClear(renderer);
            int ww = 0, wh = 0;
            SDL_GetRendererOutputSize(renderer, &ww, &wh);
            SDL_Rect src{0, 0, static_cast<int>(fb.width), static_cast<int>(fb.height)};
            SDL_Rect dst{};
            // ST monitors are 4:3 in every mode; an opened bottom border (overscan) adds lines to the 200-line picture, keep the pixel shape.
            // Colour: 320 (640) x 200 is the 4:3 reference picture; opened borders add columns (416 / 832) and lines.
            const float aspect = (4.0f / 3.0f) * (fb.height > 200 && fb.height < 400 ? fb.height / 200.0f : 1.0f) * (fb.height < 400 ? fb.width / (fb.width >= 640 ? 640.0f : 320.0f) : 1.0f);
            if (static_cast<float>(ww) / wh > aspect) { dst.h = wh; dst.w = static_cast<int>(wh * aspect); }
            else { dst.w = ww; dst.h = static_cast<int>(ww / aspect); }
            dst.x = (ww - dst.w) / 2; dst.y = (wh - dst.h) / 2;
            vpX = double(dst.x) / ww; vpY = double(dst.y) / wh; vpW = double(dst.w) / ww; vpH = double(dst.h) / wh;
            lastFb = {fb.width, fb.height};
            // 1280x960 (TT high) is shown at a non-integer scale on most windows: nearest-neighbour turns the 1-pixel dither and the 8x16 font into mush, so filter it.
            SDL_SetTextureScaleMode(texture, fb.width >= 1280 ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
            SDL_RenderCopy(renderer, texture, &src, &dst);
            SDL_RenderPresent(renderer);
            SDL_Delay(1);
        }
        if (wav) {
            auto put32 = [&](long at, std::uint32_t v) { std::fseek(wav, at, SEEK_SET); std::fwrite(&v, 4, 1, wav); };
            std::fseek(wav, 0, SEEK_SET);
            const std::uint32_t dataBytes = std::uint32_t(wavFrames * 4), rate = wst::AtariYm2149::kSampleRate;
            const std::uint32_t riffLen = 36 + dataBytes; std::fwrite("RIFF", 1, 4, wav); std::fwrite(&riffLen, 4, 1, wav); std::fwrite("WAVEfmt ", 1, 8, wav);
            const std::uint32_t fmtLen = 16; std::fwrite(&fmtLen, 4, 1, wav);
            const std::uint16_t pcm = 1, ch = 2, align = 4, bits = 16; std::fwrite(&pcm, 2, 1, wav); std::fwrite(&ch, 2, 1, wav);
            std::fwrite(&rate, 4, 1, wav); const std::uint32_t bps = rate * 4; std::fwrite(&bps, 4, 1, wav);
            std::fwrite(&align, 2, 1, wav); std::fwrite(&bits, 2, 1, wav);
            std::fwrite("data", 1, 4, wav); put32(40, dataBytes); std::fclose(wav);
        }
        if (audio) SDL_CloseAudioDevice(audio);
        machine.fdc().flushDisk(0);
        for (unsigned n = 0; n < 8; ++n) if (machine.fdc().acsi().drive(n).present()) std::fprintf(stderr, "acsi%u: reads=%u writes=%u\n", n, machine.fdc().acsi().drive(n).reads, machine.fdc().acsi().drive(n).writes);
        for (unsigned n = 0; n < 2; ++n) if (machine.ide().drive(n).present()) std::fprintf(stderr, "ide%u: reads=%u writes=%u\n", n, machine.ide().drive(n).reads, machine.ide().drive(n).writes);
        SDL_DestroyTexture(texture);
        SDL_DestroyRenderer(renderer);
        SDL_DestroyWindow(window);
        SDL_Quit();
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "worker failed: %s\n", ex.what());
        return 1;
    }
    return 0;
}
