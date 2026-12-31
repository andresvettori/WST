#include <cctype>
#include "config.h"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp>
#include <sstream>

namespace wst {
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
template <class T> void over(std::optional<T>& dst, const std::optional<T>& src) { if (src) dst = src; }

std::string modeName(DiskMode m) { return m == DiskMode::Direct ? "direct" : m == DiskMode::ReadOnly ? "readonly" : "overlay"; }
DiskMode modeFrom(const std::string& s) { return s == "direct" ? DiskMode::Direct : s == "readonly" ? DiskMode::ReadOnly : DiskMode::Overlay; }

json floppyJson(const FloppySlot& f) { return {{"path", f.path}, {"mode", modeName(f.mode)}}; }
FloppySlot floppyFrom(const json& j) {
    FloppySlot f;
    if (j.is_string()) { f.path = j.get<std::string>(); return f; }
    f.path = j.value("path", "");
    f.mode = modeFrom(j.value("mode", "overlay"));
    return f;
}
std::string lower(std::string s) { std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); }); return s; }
}

Profile merge(const Profile& b, const Profile& o) {
    Profile r = b;
    over(r.model, o.model); over(r.rom, o.rom); over(r.ramKb, o.ramKb); over(r.cpu, o.cpu); over(r.cpuMhz, o.cpuMhz); over(r.ttRamKb, o.ttRamKb); over(r.cpuCaches, o.cpuCaches); over(r.fpu, o.fpu);
    over(r.floppyA, o.floppyA); over(r.floppyB, o.floppyB); over(r.drives, o.drives); over(r.hostfs, o.hostfs); over(r.hardDisks, o.hardDisks); over(r.gemdos, o.gemdos); over(r.onFolderChange, o.onFolderChange);
    over(r.scale, o.scale); over(r.monitor, o.monitor); over(r.fullscreen, o.fullscreen); over(r.volume, o.volume); over(r.captureMouse, o.captureMouse); over(r.joystick, o.joystick); over(r.doubleClickAssist, o.doubleClickAssist); over(r.networkMode, o.networkMode); over(r.networkBackend, o.networkBackend); over(r.networkHostAccess, o.networkHostAccess); over(r.clipboardSync, o.clipboardSync); over(r.clipboardNf, o.clipboardNf); over(r.clipboardFolder, o.clipboardFolder); over(r.midiOut, o.midiOut); over(r.midiMt32Roms, o.midiMt32Roms); over(r.midiIn, o.midiIn); over(r.autorunFloppies, o.autorunFloppies);
    return r;
}

Profile profileFromJson(const std::string& text, std::string& error) {
    Profile p;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) { error = "invalid JSON"; return p; }
    try {
        if (auto m = j.find("machine"); m != j.end() && m->is_object()) {
            if (m->contains("model")) p.model = lower((*m)["model"].get<std::string>());
            if (m->contains("rom")) p.rom = (*m)["rom"].get<std::string>();
            if (m->contains("ramKb")) p.ramKb = (*m)["ramKb"].get<std::uint32_t>();
            if (m->contains("cpu")) { const std::string c = lower((*m)["cpu"].is_string() ? (*m)["cpu"].get<std::string>() : std::to_string((*m)["cpu"].get<int>())); if (c == "68000" || c == "68010" || c == "68020" || c == "68030" || c == "68030mmu" || c == "68040") p.cpu = c; else error = "machine.cpu must be 68000, 68010, 68020, 68030, 68030mmu or 68040"; }
            if (m->contains("ttRamKb")) p.ttRamKb = std::min<std::uint32_t>((*m)["ttRamKb"].get<std::uint32_t>(), 1048576u);
            if (m->contains("cpuCaches") && (*m)["cpuCaches"].is_boolean()) p.cpuCaches = (*m)["cpuCaches"].get<bool>();
            if (m->contains("fpu")) {   // a name, or a boolean (true = 68882, false = none)
                const auto& fv = (*m)["fpu"];
                if (fv.is_boolean()) p.fpu = fv.get<bool>() ? "68882" : "none";
                else if (fv.is_string()) { const std::string f = fv.get<std::string>(); if (f == "none" || f == "68881" || f == "68882") p.fpu = f; else if (f == "68020" || f == "") {} }
            }
            if (m->contains("cpuMHz")) { const double v = (*m)["cpuMHz"].get<double>(); p.cpuMhz = static_cast<std::uint32_t>(v < 8 ? 8 : (v > 128 ? 128 : v)); }
        }
        if (auto s = j.find("storage"); s != j.end() && s->is_object()) {
            if (s->contains("gemdos")) p.gemdos = (*s)["gemdos"].get<bool>();
            if (s->contains("onFolderChange")) { auto v = (*s)["onFolderChange"].get<std::string>(); if (v == "update" || v == "ask" || v == "ignore") p.onFolderChange = v; }
            if (s->contains("autorunFloppies")) p.autorunFloppies = (*s)["autorunFloppies"].get<bool>();
            if (s->contains("floppyA")) { auto f = floppyFrom((*s)["floppyA"]); if (!f.path.empty()) p.floppyA = f; }
            if (s->contains("floppyB")) { auto f = floppyFrom((*s)["floppyB"]); if (!f.path.empty()) p.floppyB = f; }
            if (s->contains("hardDisks")) {
                std::vector<HardDisk> v;
                for (const auto& d : (*s)["hardDisks"]) {
                    HardDisk h;
                    h.bus = lower(d.value("bus", "acsi"));
                    if (h.bus != "acsi" && h.bus != "ide") continue;
                    h.unit = std::min<unsigned>(d.value("unit", 0u), h.bus == "ide" ? 1u : 7u);
                    h.path = d.value("path", "");
                    h.mode = modeFrom(lower(d.value("mode", "overlay")));
                    if (!h.path.empty()) v.push_back(h);
                }
                p.hardDisks = std::move(v);
            }
            if (s->contains("hostfs") && (*s)["hostfs"].is_array()) {
                std::vector<DriveMap> v;
                for (const auto& d : (*s)["hostfs"]) {
                    DriveMap m;
                    const std::string l = d.value("letter", "H");
                    m.letter = l.empty() ? 'H' : static_cast<char>(std::toupper(static_cast<unsigned char>(l[0])));
                    if (m.letter < 'A' || m.letter > 'Z') continue;
                    m.path = d.value("path", "");
                    m.mode = modeFrom(lower(d.value("mode", "direct")));
                    m.readOnly = m.mode != DiskMode::Direct;      // overlay is not available for HOSTFS: treated as read only
                    if (!m.path.empty()) v.push_back(m);
                }
                p.hostfs = std::move(v);
            }
            if (s->contains("drives")) {
                std::vector<DriveMap> v;
                for (const auto& d : (*s)["drives"]) {
                    DriveMap m;
                    const std::string l = d.value("letter", "C");
                    m.letter = l.empty() ? 'C' : static_cast<char>(std::toupper(static_cast<unsigned char>(l[0])));
                    m.path = d.value("path", "");
                    m.mode = d.contains("mode") ? modeFrom(d.value("mode", "direct")) : (d.value("readOnly", false) ? DiskMode::ReadOnly : DiskMode::Direct);
                    m.readOnly = m.mode == DiskMode::ReadOnly;
                    v.push_back(m);
                }
                p.drives = std::move(v);
            }
        }
        if (auto v = j.find("video"); v != j.end() && v->is_object()) {
            if (v->contains("monitor")) { const std::string mo = lower((*v)["monitor"].get<std::string>()); if (mo == "color" || mo == "colour" || mo == "mono") p.monitor = mo == "colour" ? "color" : mo; else error = "video.monitor must be color or mono"; }
            if (v->contains("scale")) p.scale = std::clamp((*v)["scale"].get<int>(), 1, 8);
            if (v->contains("fullscreen")) p.fullscreen = (*v)["fullscreen"].get<bool>();
        }
        if (auto a = j.find("audio"); a != j.end() && a->is_object() && a->contains("volume"))
            p.volume = std::clamp((*a)["volume"].get<int>(), 0, 100);
        if (auto i = j.find("input"); i != j.end() && i->is_object() && i->contains("joystick")) p.joystick = (*i)["joystick"].get<bool>();
        if (auto i = j.find("input"); i != j.end() && i->is_object() && i->contains("doubleClickAssist") && (*i)["doubleClickAssist"].is_boolean()) p.doubleClickAssist = (*i)["doubleClickAssist"].get<bool>();
        if (auto i = j.find("input"); i != j.end() && i->is_object() && i->contains("captureMouse"))
            p.captureMouse = (*i)["captureMouse"].get<bool>();
        if (auto n = j.find("clipboard"); n != j.end() && n->is_object()) {
            if (n->contains("sync") && (*n)["sync"].is_boolean()) p.clipboardSync = (*n)["sync"].get<bool>();
            if (n->contains("nf") && (*n)["nf"].is_boolean()) p.clipboardNf = (*n)["nf"].get<bool>();
            if (n->contains("folder") && (*n)["folder"].is_string()) { const std::string f = (*n)["folder"].get<std::string>(); if (f.size() == 1 && std::isalpha(static_cast<unsigned char>(f[0]))) p.clipboardFolder = std::string(1, char(std::toupper(static_cast<unsigned char>(f[0])))); }
        }
        if (auto n = j.find("midi"); n != j.end() && n->is_object()) {
            if (n->contains("out") && (*n)["out"].is_string()) p.midiOut = (*n)["out"].get<std::string>();
            if (n->contains("in") && (*n)["in"].is_string()) p.midiIn = (*n)["in"].get<std::string>();
            if (n->contains("mt32Roms") && (*n)["mt32Roms"].is_string()) p.midiMt32Roms = (*n)["mt32Roms"].get<std::string>();
        }
        if (auto n = j.find("network"); n != j.end() && n->is_object()) {
            if (n->contains("mode") && (*n)["mode"].is_string()) p.networkMode = (*n)["mode"].get<std::string>();
            if (n->contains("backend") && (*n)["backend"].is_string()) p.networkBackend = (*n)["backend"].get<std::string>();
            if (n->contains("hostAccess") && (*n)["hostAccess"].is_boolean()) p.networkHostAccess = (*n)["hostAccess"].get<bool>();
        }
    } catch (const std::exception& e) { error = e.what(); }
    return p;
}

std::string profileToJson(const Profile& p) {
    json j = json::object();
    json m = json::object(), s = json::object(), v = json::object(), a = json::object(), i = json::object();
    if (p.model) m["model"] = *p.model;
    if (p.rom) m["rom"] = *p.rom;
    if (p.ramKb) m["ramKb"] = *p.ramKb;
    if (p.cpu) m["cpu"] = *p.cpu;
    if (p.cpuMhz) m["cpuMHz"] = *p.cpuMhz;
    if (p.ttRamKb) m["ttRamKb"] = *p.ttRamKb;
    if (p.cpuCaches) m["cpuCaches"] = *p.cpuCaches;
    if (p.fpu) m["fpu"] = *p.fpu;
    if (p.floppyA) s["floppyA"] = floppyJson(*p.floppyA);
    if (p.floppyB) s["floppyB"] = floppyJson(*p.floppyB);
    if (p.gemdos) s["gemdos"] = *p.gemdos;
    if (p.onFolderChange) s["onFolderChange"] = *p.onFolderChange;
    if (p.autorunFloppies) s["autorunFloppies"] = *p.autorunFloppies;
    if (p.hardDisks) {
        json arr = json::array();
        for (const auto& h : *p.hardDisks) arr.push_back({{"bus", h.bus}, {"unit", h.unit}, {"path", h.path}, {"mode", modeName(h.mode)}});
        s["hardDisks"] = arr;
    }
    if (p.hostfs) {
        json arr = json::array();
        for (const auto& d : *p.hostfs) arr.push_back({{"letter", std::string(1, d.letter)}, {"path", d.path}, {"mode", modeName(d.mode)}});
        s["hostfs"] = arr;
    }
    if (p.drives) {
        json arr = json::array();
        for (const auto& d : *p.drives) arr.push_back({{"letter", std::string(1, d.letter)}, {"path", d.path}, {"mode", modeName(d.mode)}});
        s["drives"] = arr;
    }
    if (p.monitor) v["monitor"] = *p.monitor;
    if (p.scale) v["scale"] = *p.scale;
    if (p.fullscreen) v["fullscreen"] = *p.fullscreen;
    if (p.volume) a["volume"] = *p.volume;
    if (p.captureMouse) i["captureMouse"] = *p.captureMouse;
    if (p.joystick) i["joystick"] = *p.joystick;
    if (p.doubleClickAssist) i["doubleClickAssist"] = *p.doubleClickAssist;
    json nw = json::object();
    if (p.networkMode) nw["mode"] = *p.networkMode;
    if (p.networkBackend) nw["backend"] = *p.networkBackend;
    if (p.networkHostAccess) nw["hostAccess"] = *p.networkHostAccess;
    if (!m.empty()) j["machine"] = m;
    if (!s.empty()) j["storage"] = s;
    if (!v.empty()) j["video"] = v;
    if (!a.empty()) j["audio"] = a;
    if (!i.empty()) j["input"] = i;
    if (!nw.empty()) j["network"] = nw;
    if (p.clipboardSync || p.clipboardNf || p.clipboardFolder) {
        json cb = json::object();
        if (p.clipboardSync) cb["sync"] = *p.clipboardSync;
        if (p.clipboardNf) cb["nf"] = *p.clipboardNf;
        if (p.clipboardFolder) cb["folder"] = *p.clipboardFolder;
        j["clipboard"] = cb;
    }
    if (p.midiOut || p.midiIn || p.midiMt32Roms) {
        json m = json::object();
        if (p.midiOut) m["out"] = *p.midiOut;
        if (p.midiIn) m["in"] = *p.midiIn;
        if (p.midiMt32Roms) m["mt32Roms"] = *p.midiMt32Roms;
        j["midi"] = m;
    }
    return j.dump(2) + "\n";
}

bool loadProfileFile(const fs::path& file, Profile& out, std::string& error) {
    out = {};
    std::error_code ec;
    if (!fs::exists(file, ec)) return true;
    std::ifstream in(file, std::ios::binary);
    if (!in) { error = "cannot open " + file.string(); return false; }
    std::stringstream ss; ss << in.rdbuf();
    std::string e;
    out = profileFromJson(ss.str(), e);
    if (!e.empty()) { error = file.string() + ": " + e; return false; }
    return true;
}

bool saveProfileFile(const fs::path& file, const Profile& p, std::string& error) {
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    const fs::path tmp = file.string() + ".tmp";        // write-then-rename: the tray and workers may read concurrently
    { std::ofstream o(tmp, std::ios::binary | std::ios::trunc); if (!o) { error = "cannot write " + tmp.string(); return false; } o << profileToJson(p); }
    fs::rename(tmp, file, ec);
    if (ec) { error = ec.message(); return false; }
    return true;
}

fs::path configDir() {
    if (const char* e = std::getenv("WST_CONFIG_DIR"); e && *e) return e;
    if (const char* a = std::getenv("APPDATA"); a && *a) return fs::path(a) / "WST";
    return fs::path(".") / "wst-config";
}

std::string programKind(const fs::path& program) {
    const std::string e = lower(program.extension().string());
    if (e == ".st" || e == ".msa" || e == ".stx" || e == ".zip") return "game";
    if (e == ".tos" || e == ".ttp") return "tos";
    if (e == ".prg" || e == ".app") return "gem";
    return "";
}

std::string programKey(const fs::path& program) {
    std::error_code ec;
    fs::path abs = fs::absolute(program, ec);
    std::string full = lower(abs.lexically_normal().generic_string());
    std::ostringstream os;
    os << lower(program.stem().string()) << '-' << std::hex << (std::hash<std::string>{}(full) & 0xFFFFFFFFu);
    return os.str();
}

fs::path overlayDir(const fs::path& cfgDir, const fs::path& root, char letter) {
    return cfgDir / "overlays" / (programKey(root) + "-" + static_cast<char>(std::toupper(static_cast<unsigned char>(letter))));
}

std::vector<fs::path> overlayDirs(const fs::path& cfgDir, const fs::path& root, char letter) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (letter) { fs::path d = overlayDir(cfgDir, root, letter); if (fs::is_directory(d, ec)) out.push_back(d); return out; }
    for (char c = 'C'; c <= 'P'; ++c) { fs::path d = overlayDir(cfgDir, root, c); if (fs::is_directory(d, ec)) out.push_back(d); }
    // Simple floppy mode: the packed-folder disk image (changes) and its rebuilt base image.
    for (const char* suffix : {"-pack.st", "-pack.base.st"}) { fs::path f = cfgDir / "overlays" / (programKey(root) + suffix); if (fs::is_regular_file(f, ec)) out.push_back(f); }
    return out;
}

Profile resolveProfile(const fs::path& dir, const fs::path& program) {
    Profile r, layer;
    std::string err;
    auto add = [&](const fs::path& f) { if (loadProfileFile(f, layer, err)) r = merge(r, layer); };
    add(dir / "config.json");
    if (!program.empty()) {
        const std::string kind = programKind(program);
        if (!kind.empty()) add(dir / "kinds" / (kind + ".json"));
        std::vector<fs::path> anc;
        for (fs::path p = fs::absolute(program).lexically_normal().parent_path(); !p.empty() && p != p.parent_path(); p = p.parent_path()) anc.push_back(p);
        for (auto it = anc.rbegin(); it != anc.rend(); ++it) add(dir / "folders" / (programKey(*it) + ".json"));
        add(dir / "programs" / (programKey(program) + ".json"));
    }
    return r;
}

}

namespace wst {
fs::path profilesDir(const fs::path& cfgDir) { return cfgDir / "profiles"; }

std::vector<std::string> listProfiles(const fs::path& cfgDir) {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(profilesDir(cfgDir), ec))
        if (e.is_directory(ec) && fs::exists(e.path() / "profile.json", ec)) names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end(), [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
    return names;
}

bool loadNamedProfile(const fs::path& cfgDir, const std::string& name, Profile& out, std::string& error, fs::path* folder) {
    // a name is a folder name only: no separators or parent references
    if (name.empty() || name.find_first_of("\\/:") != std::string::npos || name == "." || name == "..") { error = "invalid profile name"; return false; }
    const fs::path dir = profilesDir(cfgDir) / name;
    std::error_code ec;
    if (!fs::exists(dir / "profile.json", ec)) { error = "profile not found: " + name; return false; }
    Profile p;
    if (!loadProfileFile(dir / "profile.json", p, error)) return false;
    auto resolve = [&](std::string& s) { if (!s.empty() && !fs::path(s).is_absolute()) s = (dir / fs::u8path(s)).lexically_normal().string(); };
    if (p.rom) resolve(*p.rom);
    if (p.floppyA) resolve(p.floppyA->path);
    if (p.floppyB) resolve(p.floppyB->path);
    if (p.drives) for (auto& d : *p.drives) resolve(d.path);
    if (p.hardDisks) for (auto& h : *p.hardDisks) resolve(h.path);
    out = p;
    if (folder) *folder = dir;
    return true;
}
}
