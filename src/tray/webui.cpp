#include <httplib.h>
#include "webui.h"

#include <windows.h>
#include <bcrypt.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <mmsystem.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>
#include <sstream>

#include "config.h"
#include "fat_image.h"
#include "host_floppy.h"
#include "ipc.h"
#include "scraper_win.h"

namespace wst {
using json = nlohmann::json;
namespace fs = std::filesystem;

namespace {
std::string randomToken() {
    unsigned char b[16];
    BCryptGenRandom(nullptr, b, sizeof(b), BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    static const char* hex = "0123456789abcdef";
    std::string s;
    for (unsigned char c : b) { s += hex[c >> 4]; s += hex[c & 15]; }
    return s;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

// Native file/folder dialog (a browser cannot reveal real paths). Empty string = cancelled.
std::string pickPath(bool folder, const std::string& kind) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::string result;
    IFileOpenDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | (folder ? FOS_PICKFOLDERS : 0));
        if (!folder) {
            static const COMDLG_FILTERSPEC rom[] = {{L"TOS / EmuTOS ROM (*.img;*.rom;*.bin)", L"*.img;*.rom;*.bin"}, {L"All files", L"*.*"}};
            static const COMDLG_FILTERSPEC disk[] = {{L"Atari disk images (*.st;*.msa;*.stx;*.zip)", L"*.st;*.msa;*.stx;*.zip"}, {L"All files", L"*.*"}};
            static const COMDLG_FILTERSPEC hd[] = {{L"Hard-disk images (*.img;*.hd;*.hdf;*.vhd)", L"*.img;*.hd;*.hdf;*.vhd"}, {L"All files", L"*.*"}};
            static const COMDLG_FILTERSPEC anyimg[] = {{L"Disk images (*.st;*.img;*.hd;*.hdf;*.vhd;*.msa;*.stx)", L"*.st;*.img;*.hd;*.hdf;*.vhd;*.msa;*.stx"}, {L"All files", L"*.*"}};
            if (kind == "rom") dlg->SetFileTypes(2, rom); else if (kind == "disk") dlg->SetFileTypes(2, disk); else if (kind == "hd") dlg->SetFileTypes(2, hd); else if (kind == "image") dlg->SetFileTypes(2, anyimg);
        }
        if (SUCCEEDED(dlg->Show(GetForegroundWindow()))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { result = narrow(p); CoTaskMemFree(p); }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return result;
}

bool profilePath(const fs::path& dir, const std::string& scope, const std::string& path, fs::path& out) {
    if (scope == "global") { out = dir / "config.json"; return true; }
    if (scope == "game" || scope == "gem" || scope == "tos") { out = dir / "kinds" / (scope + ".json"); return true; }
    if (scope == "folder" && !path.empty()) { out = dir / "folders" / (programKey(fs::u8path(path)) + ".json"); return true; }
    if (scope == "program" && !path.empty()) { out = dir / "programs" / (programKey(fs::u8path(path)) + ".json"); return true; }
    return false;
}

void reply(httplib::Response& res, int status, const json& j) {
    res.status = status;
    res.set_content(j.dump(-1, ' ', false, json::error_handler_t::replace), "application/json");   // a bad byte in a file name must not throw
}

// ---- named profiles: <config>/profiles/<Name>/profile.json ----
std::string lowerS(std::string s) { for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }

// A profile name is one folder name: no separators, no reserved Windows names, no trailing dot/space.
bool validProfileName(const std::string& n) {
    if (n.empty() || n.size() > 64) return false;
    if (n.front() == ' ' || n.back() == ' ' || n.back() == '.' || n.front() == '.') return false;
    for (unsigned char c : n) if (c < 32 || std::strchr("<>:\"/\\|?*", c)) return false;
    static const char* reserved[] = {"con", "prn", "aux", "nul", "com1", "com2", "com3", "com4", "com5", "com6", "com7", "com8", "com9",
                                     "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};
    const std::string l = lowerS(n.substr(0, n.find('.')));
    for (const char* r : reserved) if (l == r) return false;
    return true;
}

bool profileRunning(const std::string& name) {
    for (DWORD pid : ipc::workerPids()) {
        auto m = ipc::parseInfo(ipc::request(pid, "info"));
        if (!m.empty() && lowerS(m["name"]) == lowerS(name)) return true;
    }
    return false;
}

// Paths inside the profile folder are stored relative to it (the folder stays copyable as one unit).
void relativize(std::string& p, const fs::path& folder) {
    if (p.empty()) return;
    const fs::path fp = fs::u8path(p);
    if (!fp.is_absolute()) return;
    const std::string full = narrow(fp.lexically_normal().generic_wstring());
    std::string base = narrow(folder.lexically_normal().generic_wstring());
    if (base.empty()) return;
    if (base.back() != '/') base += '/';
    if (lowerS(full).rfind(lowerS(base), 0) == 0 && full.size() > base.size()) p = full.substr(base.size());
}
void relativizeProfile(Profile& p, const fs::path& folder) {
    if (p.rom) relativize(*p.rom, folder);
    if (p.floppyA) relativize(p.floppyA->path, folder);
    if (p.floppyB) relativize(p.floppyB->path, folder);
    if (p.drives) for (auto& d : *p.drives) relativize(d.path, folder);
    if (p.hardDisks) for (auto& h : *p.hardDisks) relativize(h.path, folder);
}

const char* templateText(const std::string& t) {
    if (t == "st") return R"({"machine":{"model":"st"},"video":{"monitor":"color"}})";
    if (t == "ste") return R"({"machine":{"model":"ste","ramKb":4096},"video":{"monitor":"color"}})";
    if (t == "tt030") return R"({"machine":{"model":"ste","cpu":"68030mmu","cpuMHz":32,"ramKb":4096,"ttRamKb":16384},"video":{"monitor":"color"}})";
    if (t == "tt030-freemint") return R"({"machine":{"model":"ste","cpu":"68030mmu","cpuMHz":32,"ramKb":4096,"ttRamKb":65536},"video":{"monitor":"color"},"input":{"joystick":false},"network":{"mode":"nfeth","backend":"slirp","hostAccess":false}})";
    if (t == "blank") return "{}";
    return nullptr;
}

std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

std::wstring quoteArg(const std::wstring& s) {
    std::wstring r = L"\"";
    size_t bs = 0;
    for (wchar_t c : s) {
        if (c == L'\\') { ++bs; r += c; continue; }
        if (c == L'"') { r.append(bs + 1, L'\\'); r += c; bs = 0; continue; }
        bs = 0; r += c;
    }
    r.append(bs, L'\\');
    r += L'"';
    return r;
}

// Moves a folder to the Recycle Bin. FOF_WANTNUKEWARNING makes the shell ask before deleting for good when the folder is too big for the bin.
bool recycleFolder(const fs::path& dir) {
    std::wstring from = dir.wstring();
    from.push_back(L'\0');                       // SHFileOperation wants a double-null-terminated list
    SHFILEOPSTRUCTW op{};
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_NOERRORUI;
    const int rc = SHFileOperationW(&op);
    std::error_code ec;
    return rc == 0 && !op.fAnyOperationsAborted && !fs::exists(dir, ec);
}

// ---- disk image editor ----
std::mutex g_diskMutex;

// Save dialog for a new disk image. Empty string = cancelled.
std::string pickSavePath(const std::string& kind) {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::string result;
    IFileSaveDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg)))) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT);
        static const COMDLG_FILTERSPEC fl[] = {{L"Atari floppy image (*.st)", L"*.st"}, {L"All files", L"*.*"}};
        static const COMDLG_FILTERSPEC hd[] = {{L"Hard-disk image (*.img)", L"*.img"}, {L"All files", L"*.*"}};
        if (kind == "floppy") { dlg->SetFileTypes(2, fl); dlg->SetDefaultExtension(L"st"); }
        else { dlg->SetFileTypes(2, hd); dlg->SetDefaultExtension(L"img"); }
        if (SUCCEEDED(dlg->Show(GetForegroundWindow()))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item))) {
                PWSTR p = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { result = narrow(p); CoTaskMemFree(p); }
                item->Release();
            }
        }
        dlg->Release();
    }
    if (SUCCEEDED(co)) CoUninitialize();
    return result;
}

// Overlay side files that belong to this image (any profile, or the global overlays folder): editing the image under them would corrupt them.
std::vector<fs::path> overlaysOfImage(const fs::path& cfgDir, const std::string& imagePath) {
    std::vector<fs::path> out;
    const std::string key = programKey(fs::u8path(imagePath)) + "-";
    std::error_code ec;
    auto scan = [&](const fs::path& d) {
        for (const auto& e : fs::directory_iterator(d, ec))
            if (e.is_regular_file(ec) && e.path().extension() == ".hdo" && e.path().filename().string().rfind(key, 0) == 0) out.push_back(e.path());
    };
    scan(cfgDir / "overlays");
    for (const auto& p : fs::directory_iterator(profilesDir(cfgDir), ec)) if (p.is_directory(ec)) scan(p.path() / "overlays");
    return out;
}

json entryJson(const FatEntry& e) {
    return {{"name", e.name}, {"dir", e.dir}, {"size", e.size}, {"date", e.date}, {"time", e.time}};
}

struct DiskCtx {
    FatImage img;
    std::string path, error;
};

// Opens image + partition; writes need no emulator running and no overlay on the image. Sends the error reply itself.
bool openDisk(const fs::path& cfgDir, const httplib::Request& req, const json& body, bool writable, DiskCtx& c, httplib::Response& res) {
    auto param = [&](const char* k) { return body.is_object() && body.contains(k) ? body[k] : json(req.get_param_value(k)); };
    const json jp = param("path");
    c.path = jp.is_string() ? jp.get<std::string>() : "";
    if (c.path.empty()) { reply(res, 400, {{"error", "no image selected"}}); return false; }
    std::error_code ec;
    if (!fs::is_regular_file(fs::u8path(c.path), ec)) { reply(res, 404, {{"error", "no such file"}}); return false; }
    if (writable) {
        if (!ipc::workerPids().empty()) { reply(res, 409, {{"error", "Close the running emulator instances first: an image must not be edited while a machine may be using it."}}); return false; }
        const auto ov = overlaysOfImage(cfgDir, c.path);
        if (!ov.empty()) { reply(res, 409, {{"error", "This image has " + std::to_string(ov.size()) + " saved overlay(s) (changes kept aside by a profile). Editing the image would make them inconsistent: discard the overlay in the profile first."}}); return false; }
    }
    if (!c.img.open(c.path, writable, c.error)) { reply(res, 400, {{"error", c.error}}); return false; }
    return true;
}

bool mountPart(DiskCtx& c, const httplib::Request& req, const json& body, httplib::Response& res) {
    int part = 0;
    if (body.is_object() && body.contains("part") && body["part"].is_number()) part = body["part"];
    else if (req.has_param("part")) part = std::atoi(req.get_param_value("part").c_str());
    if (part < 0 || !c.img.mount(std::size_t(part), c.error)) { reply(res, 400, {{"error", c.error}}); return false; }
    return true;
}

std::string joinFat(const std::string& dir, const std::string& name) { return dir.empty() ? name : dir + "/" + name; }

struct XferReport { int files = 0, folders = 0; json conflicts = json::array(), renamed = json::array(), skipped = json::array(); };

// Host file/folder -> image (names reduced to 8.3 like the other image builders).
bool putHost(FatImage& im, const std::string& dir, const fs::path& host, bool overwrite, XferReport& rep, std::string& err, int depth) {
    std::error_code ec;
    const std::string hostName = host.filename().string();
    const std::string n83 = mapTo83(hostName, {});
    if (n83 != hostName && n83 != lowerS(hostName) && lowerS(n83) != lowerS(hostName)) rep.renamed.push_back({{"from", hostName}, {"to", n83}});
    if (fs::is_directory(host, ec)) {
        if (depth > 12) { rep.skipped.push_back(hostName + " (too deep)"); return true; }
        std::vector<FatEntry> cur;
        bool exists = false;
        if (im.list(dir, cur, err)) for (const auto& e : cur) if (e.dir && lowerS(e.name) == lowerS(n83)) exists = true;
        if (!exists) { if (!im.makeDir(dir, n83, err)) return false; ++rep.folders; }
        std::vector<fs::path> kids;
        for (const auto& k : fs::directory_iterator(host, ec)) if (k.path().filename().string()[0] != '.') kids.push_back(k.path());
        std::sort(kids.begin(), kids.end());
        std::vector<std::string> used;
        for (const auto& k : kids) if (!putHost(im, joinFat(dir, n83), k, overwrite, rep, err, depth + 1)) return false;
        return true;
    }
    std::vector<FatEntry> cur;
    if (im.list(dir, cur, err)) for (const auto& e : cur) if (!e.dir && lowerS(e.name) == lowerS(n83) && !overwrite) { rep.conflicts.push_back(joinFat(dir, n83)); return true; }
    std::ifstream in(host, std::ios::binary);
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (!in && !fs::exists(host, ec)) { err = "cannot read " + host.string(); return false; }
    if (!im.writeFile(dir, n83, data, true, err)) return false;
    ++rep.files;
    return true;
}

// Image -> host folder.
bool getFat(FatImage& im, const std::string& path, const fs::path& destDir, bool overwrite, XferReport& rep, std::string& err, int depth) {
    std::error_code ec;
    const std::string base = path.substr(path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1);
    const fs::path dest = destDir / fs::u8path(base);
    // folder or file: ask the parent listing
    const auto cut = path.find_last_of("/\\");
    std::vector<FatEntry> sib;
    if (!im.list(cut == std::string::npos ? "" : path.substr(0, cut), sib, err)) return false;
    const FatEntry* me = nullptr;
    for (const auto& e : sib) if (lowerS(e.name) == lowerS(base)) me = &e;
    if (!me) { err = "not found: " + path; return false; }
    if (me->dir) {
        if (depth > 24) { rep.skipped.push_back(path + " (too deep)"); return true; }
        fs::create_directories(dest, ec);
        if (ec) { err = ec.message(); return false; }
        ++rep.folders;
        std::vector<FatEntry> kids;
        if (!im.list(path, kids, err)) return false;
        for (const auto& k : kids) if (!getFat(im, path + "/" + k.name, dest, overwrite, rep, err, depth + 1)) return false;
        return true;
    }
    if (fs::exists(dest, ec) && !overwrite) { rep.conflicts.push_back(dest.string()); return true; }
    std::vector<std::uint8_t> data;
    if (!im.readFile(path, data, err)) return false;
    std::ofstream o(dest, std::ios::binary);
    o.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    if (!o) { err = "cannot write " + dest.string(); return false; }
    ++rep.files;
    return true;
}

json reportJson(const XferReport& r) { return {{"files", r.files}, {"folders", r.folders}, {"conflicts", r.conflicts}, {"renamed", r.renamed}, {"skipped", r.skipped}}; }

}

WebUi::WebUi(fs::path uiDir, fs::path cfgDir) : uiDir_(std::move(uiDir)), cfgDir_(std::move(cfgDir)), svr_(new httplib::Server()), token_(randomToken()) {}
WebUi::~WebUi() { stop(); }

std::string WebUi::url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/?t=" + token_; }

bool WebUi::authorized(const void* r) const {
    const auto& req = *static_cast<const httplib::Request*>(r);
    const std::string host = "127.0.0.1:" + std::to_string(port_);
    if (req.get_header_value("Host") != host) return false;                     // DNS rebinding
    const std::string origin = req.get_header_value("Origin");
    if (!origin.empty() && origin != "http://" + host) return false;             // cross-site requests
    const std::string t = req.has_header("X-WST-Token") ? req.get_header_value("X-WST-Token") : req.get_param_value("t");
    return t == token_;
}

void WebUi::routes() {
    auto guard = [this](const httplib::Request& req, httplib::Response& res) {
        if (authorized(&req)) return true;
        reply(res, 403, {{"error", "forbidden"}});
        return false;
    };
    svr_->Get("/", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::ifstream in(uiDir_ / "index.html", std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        if (!in) { res.status = 500; res.set_content("ui/index.html not found", "text/plain"); return; }
        res.set_header("Cache-Control", "no-store");
        res.set_header("Content-Security-Policy", "default-src 'self'; style-src 'self' 'unsafe-inline'; script-src 'self' 'unsafe-inline'");
        res.set_content(ss.str(), "text/html; charset=utf-8");
    });
    svr_->Get("/api/profile", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        fs::path f;
        const std::string path = req.get_param_value("path");
        if (!profilePath(cfgDir_, req.get_param_value("scope"), path, f)) return reply(res, 400, {{"error", "bad scope"}});
        Profile p; std::string err;
        if (!loadProfileFile(f, p, err)) return reply(res, 500, {{"error", err}});
        json out = {{"profile", json::parse(profileToJson(p))}};
        if (!path.empty()) out["resolved"] = json::parse(profileToJson(resolveProfile(cfgDir_, fs::u8path(path))));
        reply(res, 200, out);
    });
    svr_->Put("/api/profile", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        fs::path f;
        if (!profilePath(cfgDir_, req.get_param_value("scope"), req.get_param_value("path"), f)) return reply(res, 400, {{"error", "bad scope"}});
        std::string err;
        const Profile p = profileFromJson(req.body, err);
        if (!err.empty()) return reply(res, 400, {{"error", err}});
        if (!saveProfileFile(f, p, err)) return reply(res, 500, {{"error", err}});
        reply(res, 200, {{"ok", true}});
    });
    svr_->Get("/api/instances", [guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        json arr = json::array();
        for (DWORD pid : ipc::workerPids()) {
            auto m = ipc::parseInfo(ipc::request(pid, "info"));
            if (m.empty()) continue;
            arr.push_back({{"pid", pid}, {"name", m["name"]}, {"paused", m["paused"] == "1"}});
        }
        reply(res, 200, arr);
    });
    svr_->Post(R"(/api/instances/(\d+)/(pause|resume|reset|close))", [guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        const std::string r = ipc::request(DWORD(std::stoul(req.matches[1])), req.matches[2]);
        reply(res, r == "ok\n" ? 200 : 502, {{"ok", r == "ok\n"}});
    });
    // Overlay of a drive folder: size info and discard (refused while an emulator instance is running).
    auto overlayTargets = [this](const httplib::Request& req) {
        const std::string l = req.get_param_value("letter");
        return overlayDirs(cfgDir_, fs::u8path(req.get_param_value("path")), l.empty() ? '\0' : l[0]);
    };
    svr_->Get("/api/overlay", [guard, overlayTargets](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::uintmax_t bytes = 0, files = 0;
        std::error_code ec;
        for (const auto& d : overlayTargets(req)) {
            if (fs::is_regular_file(d, ec)) { ++files; bytes += fs::file_size(d, ec); continue; }
            for (const auto& e : fs::recursive_directory_iterator(d, ec))
                if (e.is_regular_file(ec)) { ++files; bytes += e.file_size(ec); }
        }
        reply(res, 200, {{"files", files}, {"bytes", bytes}});
    });
    svr_->Post("/api/overlay/discard", [guard, overlayTargets](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        if (!ipc::workerPids().empty()) return reply(res, 409, {{"error", "close the running emulator instances first"}});
        std::error_code ec;
        for (const auto& d : overlayTargets(req)) {
            fs::remove_all(d, ec);
            if (ec) return reply(res, 500, {{"error", ec.message()}});
        }
        reply(res, 200, {{"ok", true}});
    });
    // ---- named profiles (folders under <config>/profiles); names always travel as the `name` query parameter ----
    auto profFolder = [this](const std::string& name) { return profilesDir(cfgDir_) / fs::u8path(name); };
    auto nameOk = [this, profFolder](const httplib::Request& req, httplib::Response& res, std::string& name, bool mustExist) {
        name = req.get_param_value("name");
        if (!validProfileName(name)) { reply(res, 400, {{"error", "invalid profile name"}}); return false; }
        std::error_code ec;
        if (mustExist && !fs::exists(profFolder(name) / "profile.json", ec)) { reply(res, 404, {{"error", "no such profile"}}); return false; }
        return true;
    };
    svr_->Get("/api/profiles", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        json arr = json::array();
        for (const std::string& n : listProfiles(cfgDir_)) {
            Profile p; std::string err;
            json o = {{"name", n}, {"running", profileRunning(n)}};
            if (loadProfileFile(profilesDir(cfgDir_) / fs::u8path(n) / "profile.json", p, err)) {
                o["cpu"] = p.cpu ? *p.cpu : "68000";
                if (p.cpuMhz) o["mhz"] = *p.cpuMhz;
                if (p.ttRamKb) o["ttRamKb"] = *p.ttRamKb;
                o["disks"] = p.hardDisks ? p.hardDisks->size() : 0;
                o["network"] = p.networkMode ? *p.networkMode : "none";
            } else o["error"] = err;
            arr.push_back(o);
        }
        reply(res, 200, arr);
    });
    svr_->Get("/api/profiles/item", [this, guard, nameOk, profFolder](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::string name;
        if (!nameOk(req, res, name, true)) return;
        Profile p; std::string err;
        if (!loadProfileFile(profFolder(name) / "profile.json", p, err)) return reply(res, 500, {{"error", err}});
        reply(res, 200, {{"profile", json::parse(profileToJson(p))}, {"running", profileRunning(name)}, {"folder", narrow(profFolder(name).wstring())}});
    });
    svr_->Put("/api/profiles/item", [this, guard, nameOk, profFolder](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::string name;
        if (!nameOk(req, res, name, true)) return;
        std::string err;
        Profile p = profileFromJson(req.body, err);
        if (!err.empty()) return reply(res, 400, {{"error", err}});
        relativizeProfile(p, profFolder(name));
        if (!saveProfileFile(profFolder(name) / "profile.json", p, err)) return reply(res, 500, {{"error", err}});
        reply(res, 200, {{"ok", true}, {"running", profileRunning(name)}});
    });
    // Create from a template, or duplicate: {"name":"New","template":"tt030"} or {"name":"New","from":"Old"}.
    svr_->Post("/api/profiles", [this, guard, profFolder](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        json body = json::parse(req.body, nullptr, false);
        if (!body.is_object() || !body.contains("name") || !body["name"].is_string()) return reply(res, 400, {{"error", "name required"}});
        const std::string name = body["name"];
        if (!validProfileName(name)) return reply(res, 400, {{"error", "Invalid name: use letters, digits, spaces, - _ ( ) and dots inside; at most 64 characters; no \\ / : * ? \" < > | and no reserved names such as CON or NUL."}});
        std::error_code ec;
        for (const std::string& e : listProfiles(cfgDir_)) if (lowerS(e) == lowerS(name)) return reply(res, 409, {{"error", "a profile with that name exists"}});
        if (fs::exists(profFolder(name), ec)) return reply(res, 409, {{"error", "a folder with that name exists"}});
        Profile p; std::string err;
        if (body.contains("from") && body["from"].is_string()) {
            const std::string from = body["from"];
            if (!validProfileName(from) || !loadNamedProfile(cfgDir_, from, p, err)) return reply(res, 404, {{"error", err.empty() ? "no such profile" : err}});
            // loadNamedProfile gives absolute paths: the copy points at the same images (it starts with no overlays of its own).
        } else {
            const std::string t = body.value("template", "blank");
            const char* txt = templateText(t);
            if (!txt) return reply(res, 400, {{"error", "unknown template"}});
            p = profileFromJson(txt, err);
        }
        fs::create_directories(profFolder(name), ec);
        if (ec) return reply(res, 500, {{"error", ec.message()}});
        if (!saveProfileFile(profFolder(name) / "profile.json", p, err)) return reply(res, 500, {{"error", err}});
        reply(res, 200, {{"ok", true}, {"name", name}});
    });
    // What deleting would remove: files in the folder (big ones listed) and the overlays of its disks.
    svr_->Get("/api/profiles/info", [guard, nameOk, profFolder](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::string name;
        if (!nameOk(req, res, name, true)) return;
        std::uintmax_t bytes = 0, files = 0, ovl = 0;
        json big = json::array();
        std::error_code ec;
        const fs::path root = profFolder(name);
        for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::uintmax_t sz = it->file_size(ec);
            ++files; bytes += sz;
            if (it->path().extension() == ".hdo") ovl += sz;
            if (sz >= (8u << 20)) big.push_back({{"file", narrow(fs::relative(it->path(), root, ec).generic_wstring())}, {"bytes", sz}});
        }
        reply(res, 200, {{"files", files}, {"bytes", bytes}, {"overlayBytes", ovl}, {"big", big}, {"running", profileRunning(name)}});
    });
    svr_->Post("/api/profiles/delete", [guard, nameOk, profFolder](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::string name;
        if (!nameOk(req, res, name, true)) return;
        if (profileRunning(name)) return reply(res, 409, {{"error", "the profile is running: close it first"}});
        const fs::path root = profFolder(name);
        std::error_code ec;
        if (fs::is_symlink(root, ec)) return reply(res, 400, {{"error", "the profile folder is a link; remove it by hand"}});
        if (!recycleFolder(root)) return reply(res, 500, {{"error", "could not move the folder to the Recycle Bin (cancelled or in use)"}});
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/profiles/start", [this, guard, nameOk](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::string name;
        if (!nameOk(req, res, name, true)) return;
        const fs::path dir = uiDir_.parent_path();
        const fs::path worker = dir / L"worker.exe";
        std::error_code ec;
        if (!fs::exists(worker, ec)) return reply(res, 500, {{"error", "worker.exe not found next to wst-tray.exe"}});
        std::wstring cmd = quoteArg(worker.wstring()) + L" --profile-name " + quoteArg(wide(name));
        std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
        STARTUPINFOW si{}; si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(worker.c_str(), buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, dir.c_str(), &si, &pi))
            return reply(res, 500, {{"error", "cannot start worker.exe (error " + std::to_string(GetLastError()) + ")"}});
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        reply(res, 200, {{"ok", true}});
    });
    // ---- game library: categories mapped to host folders ----
    auto libFile = [this] { return cfgDir_ / "library" / "library.json"; };
    auto libEnsure = [this, libFile] { if (!libLoaded_) { libraryLoad(libFile(), lib_); libLoaded_ = true; } };   // call with libMutex_ held
    auto ssDir = [this] { return cfgDir_ / "library"; };
    auto ssAccount = [ssDir] {
        ScrapeAccount a; a.devId = builtInDevId(); a.devPassword = builtInDevPassword();
        std::ifstream in(ssDir() / "scraper.json");
        const json j = json::parse(in, nullptr, false);
        if (j.is_object()) {
            if (j.contains("user") && j["user"].is_string()) a.user = j["user"].get<std::string>();
            std::string pw;
            if (!a.user.empty() && j.contains("pass") && j["pass"].is_string() && dpapiUnprotect(j["pass"].get<std::string>(), pw)) a.password = pw;
        }
        return a;
    };
    auto ssEnsure = [this, ssDir, ssAccount] { if (!scraper_) scraper_ = std::make_unique<Scraper>(ssAccount(), ssDir(), winhttpGet); };   // call with ssMutex_ held
    svr_->Get("/api/library", [this, guard, libEnsure, ssEnsure](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(libMutex_);
        libEnsure();
        json cats = json::array(), ents = json::array();
        for (const auto& c : lib_.categories) cats.push_back({{"name", c.name}, {"folders", c.folders}, {"programs", c.programs}, {"profile", c.profile}});
        {
            std::lock_guard<std::mutex> l2(ssMutex_);
            ssEnsure();
            if (!ssMigrated_) { std::vector<std::string> names; for (const auto& ct : lib_.categories) names.push_back(ct.name); scraper_->migrateLegacy(lib_.entries, names); ssMigrated_ = true; }
            for (const auto& e : lib_.entries) ents.push_back({{"id", e.id}, {"t", e.title}, {"c", e.category}, {"n", e.files.size()}, {"m", scraper_->hasCover(libraryMediaId(e.title)) ? 1 : 0}});
        }
        reply(res, 200, {{"categories", cats}, {"entries", ents}, {"scanning", scanning_.load()}, {"complete", lib_.scanComplete}});
    });
    svr_->Get("/api/library/status", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        {
            std::lock_guard<std::mutex> lk(libMutex_);
            reply(res, 200, {{"scanning", scanning_.load()}, {"canceling", scanCanceling_.load()}, {"phase", scanProg_.phase.load()}, {"total", scanProg_.total.load()},
                             {"done", scanProg_.done.load()}, {"complete", lib_.scanComplete}, {"entries", lib_.entries.size()}});
        }
    });
    svr_->Get("/api/library/entry", [this, guard, libEnsure, ssEnsure](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(libMutex_);
        libEnsure();
        const std::string id = req.get_param_value("id");
        for (const auto& e : lib_.entries) if (e.id == id) {
            json out = {{"id", e.id}, {"title", e.title}, {"category", e.category}, {"files", e.files}};
            if (!e.notes.empty()) out["notes"] = e.notes;
            if (!e.alts.empty()) out["alts"] = e.alts;
            std::lock_guard<std::mutex> l2(ssMutex_);
            ssEnsure();
            ScrapeInfo si;
            if (scraper_->info(libraryMediaId(e.title), si)) {
                out["info"] = {{"name", si.name}, {"synopsis", si.synopsis}, {"publisher", si.publisher}, {"developer", si.developer}, {"players", si.players}, {"year", si.year}, {"genres", si.genres}};
                json shots = json::array();
                for (const char* k : {"cover", "ss", "title"}) if (!scraper_->mediaFile(libraryMediaId(e.title), k).empty()) shots.push_back(k);
                out["images"] = shots;
            }
            return reply(res, 200, out);
        }
        reply(res, 404, {{"error", "no such entry"}});
    });
    svr_->Put("/api/library/categories", [this, guard, libEnsure, libFile](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        const json b = json::parse(req.body, nullptr, false);
        if (!b.is_array()) return reply(res, 400, {{"error", "an array of categories is required"}});
        std::vector<LibCategory> cats;
        std::map<std::string, std::string> renames;                          // old name -> new name (the editor sends "orig" for categories that already existed)
        for (const auto& c : b) {
            if (!c.is_object() || !c.contains("name") || !c["name"].is_string()) return reply(res, 400, {{"error", "every category needs a name"}});
            LibCategory cat; cat.name = c["name"].get<std::string>();
            while (!cat.name.empty() && cat.name.back() == ' ') cat.name.pop_back();
            if (cat.name.empty() || cat.name.size() > 60) return reply(res, 400, {{"error", "category names are 1 to 60 characters"}});
            for (const auto& o : cats) if (o.name == cat.name) return reply(res, 400, {{"error", "duplicate category: " + cat.name}});
            if (c.contains("folders") && c["folders"].is_array()) for (const auto& f : c["folders"]) if (f.is_string() && !f.get<std::string>().empty()) cat.folders.push_back(f.get<std::string>());
            cat.programs = c.value("programs", false);
            if (c.contains("orig") && c["orig"].is_string() && !c["orig"].get<std::string>().empty() && c["orig"].get<std::string>() != cat.name) renames[c["orig"].get<std::string>()] = cat.name;
            if (c.contains("profile") && c["profile"].is_string()) {
                cat.profile = c["profile"].get<std::string>();
                std::error_code pe;
                if (!cat.profile.empty() && (cat.profile.size() > 100 || cat.profile.find_first_of("\\/\":*?<>|") != std::string::npos || !fs::is_directory(profilesDir(cfgDir_) / fs::u8path(cat.profile), pe)))
                    return reply(res, 400, {{"error", "no such profile: " + cat.profile}});
            }
            cats.push_back(std::move(cat));
        }
        std::lock_guard<std::mutex> lk(libMutex_);
        libEnsure();
        lib_.categories = std::move(cats);
        for (auto& e : lib_.entries) {                                       // a renamed category keeps its titles (and their art: it is keyed by title)
            const auto r = renames.find(e.category);
            if (r == renames.end()) continue;
            const bool oldStillThere = std::any_of(lib_.categories.begin(), lib_.categories.end(), [&](const LibCategory& c) { return c.name == e.category; });
            if (oldStillThere) continue;
            e.category = r->second;
            e.id = libraryEntryId(e.category, e.title);
        }
        { std::lock_guard<std::mutex> l2(ssMutex_); ssMigrated_ = false; }
        lib_.entries.erase(std::remove_if(lib_.entries.begin(), lib_.entries.end(), [&](const LibEntry& e) {      // entries of a removed category go away
            return std::none_of(lib_.categories.begin(), lib_.categories.end(), [&](const LibCategory& c) { return c.name == e.category; }); }), lib_.entries.end());
        if (!librarySave(libFile(), lib_)) return reply(res, 500, {{"error", "cannot write library.json"}});
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/library/scan", [this, guard, libEnsure, libFile](const httplib::Request& req, httplib::Response& res) {   // starts a scan; calling it again after a cancel resumes it
        if (!guard(req, res)) return;
        if (scanning_.exchange(true)) return reply(res, 200, {{"ok", true}, {"already", true}});
        if (scanThread_.joinable()) scanThread_.join();
        std::vector<LibCategory> cats;
        {
            std::lock_guard<std::mutex> lk(libMutex_);
            libEnsure();
            cats = lib_.categories;
            lib_.scanComplete = false;                                       // stays false if the scan is cancelled or the program is closed meanwhile
            librarySave(libFile(), lib_);
        }
        scanCancel_ = false; scanCanceling_ = false; scanProg_.phase = 0; scanProg_.total = 0; scanProg_.done = 0;
        scanThread_ = std::thread([this, cats, libFile] {
            try {                                                   // a failure in the scan must never take the tray down
            const fs::path cacheFile = cfgDir_ / "library" / "scancache.json";
            LibCache cache; libraryCacheLoad(cacheFile, cache);
            std::vector<LibEntry> found;
            const bool ok = libraryScan(cats, found, cache, &scanProg_, &scanCancel_, [&] { librarySaveCache(cacheFile, cache); });
            {
                std::lock_guard<std::mutex> lk(libMutex_);
                if (ok) { lib_.entries = std::move(found); lib_.scanComplete = true; librarySave(libFile(), lib_); }
            }
            } catch (...) {}
            scanCanceling_ = false;
            scanning_ = false;
        });
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/library/cancel", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        if (scanning_.load()) { scanCanceling_ = true; scanCancel_ = true; }
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/library/launch", [this, guard, libEnsure](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        const json b = json::parse(req.body, nullptr, false);
        if (!b.is_object() || !b.contains("id") || !b["id"].is_string()) return reply(res, 400, {{"error", "id required"}});
        std::string file, profile;
        {
            std::lock_guard<std::mutex> lk(libMutex_);
            libEnsure();
            for (const auto& e : lib_.entries) if (e.id == b["id"].get<std::string>()) {
                for (const auto& ct : lib_.categories) if (ct.name == e.category) profile = ct.profile;
                const std::size_t i = b.contains("index") && b["index"].is_number_unsigned() ? b["index"].get<std::size_t>() : 0;   // only files the scan found can be started
                if (i < e.files.size()) file = e.files[i];
            }
        }
        if (file.empty()) return reply(res, 404, {{"error", "no such entry"}});
        std::error_code ec;
        const fs::path zipPart = file.find('|') == std::string::npos ? fs::path(file) : fs::path(file.substr(0, file.find('|')));
        if (!fs::exists(zipPart, ec)) return reply(res, 404, {{"error", "the file is gone: " + file}});
        const fs::path dir = uiDir_.parent_path();
        const fs::path worker = dir / L"worker.exe";
        if (!fs::exists(worker, ec)) return reply(res, 500, {{"error", "worker.exe not found next to wst-tray.exe"}});
        std::wstring cmd = quoteArg(worker.wstring()) + L" " + quoteArg(wide(file));
        if (!profile.empty()) cmd += L" --profile-name " + quoteArg(wide(profile));
        std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
        STARTUPINFOW si{}; si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(worker.c_str(), buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP, nullptr, dir.c_str(), &si, &pi))
            return reply(res, 500, {{"error", "cannot start worker.exe (error " + std::to_string(GetLastError()) + ")"}});
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        reply(res, 200, {{"ok", true}});
    });
    // ---- ScreenScraper: cover art, description and screenshots (asynchronous; always inside the account's quotas) ----
    svr_->Get("/api/scraper", [this, guard, ssEnsure, ssAccount, libEnsure](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(ssMutex_);
        ssEnsure();
        const ScrapeSummary sm = scraper_->summary();
        unsigned pending = 0;
        {
            const std::string cat = req.get_param_value("c");
            std::lock_guard<std::mutex> l3(libMutex_);
            libEnsure();
            std::vector<LibEntry> sel;
            for (const auto& e : lib_.entries) if (cat.empty() || e.category == cat) sel.push_back(e);
            pending = scraper_->pending(sel);
        }
        const ScrapeAccount a = ssAccount();
        const ScrapeQuota& q = sm.quota;
        json last = json::object();
        { std::lock_guard<std::mutex> l2(ssLastMutex_); last = {{"stop", static_cast<int>(ssLast_.stop)}, {"message", ssLast_.message}}; }
        reply(res, 200, {{"available", !a.devId.empty()}, {"user", a.user}, {"hasPassword", !a.password.empty()},
                         {"running", ssRunning_.load()}, {"canceling", ssCancel_.load() && ssRunning_.load()},
                         {"total", ssProg_.total.load()}, {"done", ssProg_.done.load()}, {"found", ssProg_.found.load()}, {"missing", ssProg_.missing.load()},
                         {"titlesFound", sm.done}, {"titlesMissing", sm.missing}, {"pending", pending},
                         {"quota", {{"used", q.used}, {"max", q.maxPerDay}, {"ko", q.ko}, {"maxKo", q.maxKo}, {"blocked", !q.blockedDay.empty() && q.blockedDay == q.day}, {"why", q.blockedWhy}}},
                         {"last", last}});
    });
    svr_->Put("/api/scraper/account", [this, guard, ssDir, ssAccount](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        if (ssRunning_.load()) return reply(res, 409, {{"error", "Wait for the running lookup to finish (or cancel it) before changing the account."}});
        const json b = json::parse(req.body, nullptr, false);
        if (!b.is_object() || !b.contains("user") || !b["user"].is_string()) return reply(res, 400, {{"error", "user required"}});
        const std::string user = b["user"].get<std::string>();
        const std::string pass = b.contains("password") && b["password"].is_string() ? b["password"].get<std::string>() : std::string();
        if (user.size() > 100 || pass.size() > 200) return reply(res, 400, {{"error", "too long"}});
        std::lock_guard<std::mutex> lk(ssMutex_);
        const ScrapeAccount old = ssAccount();
        std::error_code ec;
        const fs::path file = ssDir() / "scraper.json";
        if (user.empty()) fs::remove(file, ec);
        else {
            const std::string keep = (user == old.user && pass.empty()) ? old.password : pass;              // an empty password field keeps the stored one
            json j = {{"user", user}, {"pass", keep.empty() ? std::string() : dpapiProtect(keep)}};
            fs::create_directories(ssDir(), ec);
            std::ofstream o(file, std::ios::trunc);
            o << j.dump() << "\n";
            if (!o) return reply(res, 500, {{"error", "cannot write scraper.json"}});
        }
        scraper_.reset();
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/scraper/test", [this, guard, ssEnsure, ssAccount](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        if (ssRunning_.load()) return reply(res, 409, {{"error", "A lookup is running."}});
        std::lock_guard<std::mutex> lk(ssMutex_);
        const ScrapeAccount a = ssAccount();
        if (a.devId.empty()) return reply(res, 400, {{"error", "This build has no ScreenScraper identity (see docs/config.md)."}});
        if (a.user.empty()) return reply(res, 400, {{"error", "Enter your ScreenScraper user name and password first."}});
        ssEnsure();
        const ScrapeResult r = scraper_->testAccount();
        if (r.stop != ScrapeStop::None) return reply(res, 200, {{"ok", false}, {"message", r.message}});
        const ScrapeQuota q = scraper_->summary().quota;
        reply(res, 200, {{"ok", true}, {"message", "Account accepted: " + std::to_string(q.maxPerDay) + " requests a day, " + std::to_string(q.maxThreads) + " at a time."}});
    });
    svr_->Post("/api/scraper/start", [this, guard, ssEnsure, ssAccount, libEnsure](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        if (ssAccount().devId.empty()) return reply(res, 400, {{"error", "This build has no ScreenScraper identity (see docs/config.md)."}});
        const json b = json::parse(req.body, nullptr, false);
        const std::string category = b.is_object() && b.contains("category") && b["category"].is_string() ? b["category"].get<std::string>() : std::string();
        const bool retry = b.is_object() && b.value("retryMissing", false);
        if (scanning_.load()) return reply(res, 409, {{"error", "Wait for the folder scan to finish."}});
        if (ssRunning_.exchange(true)) return reply(res, 200, {{"ok", true}, {"already", true}});
        if (ssThread_.joinable()) ssThread_.join();
        std::vector<LibEntry> entries;
        { std::lock_guard<std::mutex> lk(libMutex_); libEnsure(); for (const auto& e : lib_.entries) if (category.empty() || e.category == category) entries.push_back(e); }
        {
            std::lock_guard<std::mutex> lk(ssMutex_);
            ssEnsure();
            std::vector<std::string> names; std::vector<LibEntry> all;
            { std::lock_guard<std::mutex> l3(libMutex_); for (const auto& ct : lib_.categories) names.push_back(ct.name); all = lib_.entries; }
            scraper_->migrateLegacy(all, names);
            ssMigrated_ = true;
        }
        ssCancel_ = false;
        { std::lock_guard<std::mutex> l2(ssLastMutex_); ssLast_ = ScrapeResult{}; }
        ssThread_ = std::thread([this, entries = std::move(entries), retry] {
            try {
            ScrapeOptions opt; opt.retryMissing = retry;
            const ScrapeResult r = scraper_->run(entries, opt, &ssProg_, &ssCancel_);
            { std::lock_guard<std::mutex> l2(ssLastMutex_); ssLast_ = r; }
            } catch (...) { std::lock_guard<std::mutex> l2(ssLastMutex_); ssLast_ = ScrapeResult{ScrapeStop::Network, "The lookup failed unexpectedly."}; }
            ssRunning_ = false;
        });
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/scraper/cancel", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        if (ssRunning_.load()) ssCancel_ = true;
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/scraper/cleanup", [this, guard, ssEnsure, libEnsure](const httplib::Request& req, httplib::Response& res) {   // removes art and records of titles that are not in the library any more
        if (!guard(req, res)) return;
        if (ssRunning_.load()) return reply(res, 409, {{"error", "Cancel the running lookup first."}});
        std::vector<LibEntry> all;
        { std::lock_guard<std::mutex> lk(libMutex_); libEnsure(); all = lib_.entries; }
        std::lock_guard<std::mutex> lk(ssMutex_);
        ssEnsure();
        const ScrapeCleanup c = scraper_->cleanup(all);
        reply(res, 200, {{"folders", c.folders}, {"records", c.state}, {"bytes", c.bytes}});
    });
    svr_->Get("/api/library/media", [this, guard, ssEnsure, libEnsure](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        const std::string k = req.get_param_value("k");
        if (k != "cover" && k != "ss" && k != "title") return reply(res, 400, {{"error", "bad kind"}});
        std::string mid;
        { std::lock_guard<std::mutex> lk(libMutex_); libEnsure(); for (const auto& e : lib_.entries) if (e.id == req.get_param_value("id")) mid = libraryMediaId(e.title); }
        fs::path p;
        if (!mid.empty()) { std::lock_guard<std::mutex> lk(ssMutex_); ssEnsure(); p = scraper_->mediaFile(mid, k); }
        if (p.empty()) return reply(res, 404, {{"error", "no image"}});
        std::ifstream in(p, std::ios::binary);
        std::stringstream ss; ss << in.rdbuf();
        const std::string ext = p.extension().string();
        res.set_header("Cache-Control", "private, max-age=3600");
        res.set_content(ss.str(), ext == ".png" ? "image/png" : ext == ".gif" ? "image/gif" : "image/jpeg");
    });
    // ---- disk image editor (FAT12/16 images: floppies and hard disks) ----
    svr_->Get("/api/disk/info", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(g_diskMutex);
        DiskCtx c;
        if (!openDisk(cfgDir_, req, json(), false, c, res)) return;
        json parts = json::array();
        int i = 0;
        for (const auto& p : c.img.partitions())
            parts.push_back({{"index", i++}, {"kind", p.kind}, {"start", p.startLba}, {"sectors", p.sectors}, {"usable", p.usable}, {"bits", p.fatBits}, {"label", p.label}, {"note", p.note}});
        std::error_code ec;
        reply(res, 200, {{"partitions", parts}, {"swapped", c.img.byteSwapped()}, {"size", fs::file_size(fs::u8path(c.path), ec)},
                         {"overlays", overlaysOfImage(cfgDir_, c.path).size()}, {"running", !ipc::workerPids().empty()}});
    });
    svr_->Get("/api/disk/ls", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(g_diskMutex);
        DiskCtx c;
        if (!openDisk(cfgDir_, req, json(), false, c, res) || !mountPart(c, req, json(), res)) return;
        std::vector<FatEntry> v;
        if (!c.img.list(req.get_param_value("dir"), v, c.error)) return reply(res, 400, {{"error", c.error}});
        json arr = json::array();
        for (const auto& e : v) arr.push_back(entryJson(e));
        reply(res, 200, {{"entries", arr}, {"free", c.img.freeBytes()}, {"total", c.img.totalBytes()}, {"label", c.img.label()}, {"bits", c.img.fatBits()}});
    });
    svr_->Post("/api/disk/new", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(g_diskMutex);
        const json b = json::parse(req.body, nullptr, false);
        if (!b.is_object() || !b.contains("path") || !b["path"].is_string()) return reply(res, 400, {{"error", "path required"}});
        const std::string path = b["path"], kind = b.value("kind", "floppy"), label = b.value("label", "");
        const bool overwrite = b.value("overwrite", false);
        std::string err;
        const bool ok = kind == "floppy" ? createBlankFloppy(path, b.value("kb", 720u), label, overwrite, err)
                                         : createBlankHdd(path, b.value("mb", 32u), label, b.value("ahdi", false), overwrite, err);
        if (!ok) return reply(res, 400, {{"error", err}});
        reply(res, 200, {{"ok", true}});
    });
    svr_->Post("/api/disk/put", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(g_diskMutex);
        const json b = json::parse(req.body, nullptr, false);
        if (!b.is_object() || !b.contains("host") || !b["host"].is_string()) return reply(res, 400, {{"error", "host file or folder required"}});
        DiskCtx c;
        if (!openDisk(cfgDir_, req, b, true, c, res) || !mountPart(c, req, b, res)) return;
        XferReport rep;
        const std::string dir = b.value("dir", "");
        if (!putHost(c.img, dir, fs::u8path(b["host"].get<std::string>()), b.value("overwrite", false), rep, c.error, 0)) {
            std::string e2; c.img.flush(e2);
            return reply(res, 400, {{"error", c.error}, {"report", reportJson(rep)}});
        }
        if (!c.img.flush(c.error)) return reply(res, 500, {{"error", c.error}});
        reply(res, 200, reportJson(rep));
    });
    svr_->Post("/api/disk/get", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(g_diskMutex);
        const json b = json::parse(req.body, nullptr, false);
        if (!b.is_object() || !b.contains("targets") || !b["targets"].is_array() || !b.contains("dest") || !b["dest"].is_string()) return reply(res, 400, {{"error", "targets and dest required"}});
        DiskCtx c;
        if (!openDisk(cfgDir_, req, b, false, c, res) || !mountPart(c, req, b, res)) return;
        XferReport rep;
        for (const auto& t : b["targets"]) if (t.is_string() && !getFat(c.img, t.get<std::string>(), fs::u8path(b["dest"].get<std::string>()), b.value("overwrite", false), rep, c.error, 0))
            return reply(res, 400, {{"error", c.error}, {"report", reportJson(rep)}});
        reply(res, 200, reportJson(rep));
    });
    svr_->Post("/api/disk/edit", [this, guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        std::lock_guard<std::mutex> lk(g_diskMutex);
        const json b = json::parse(req.body, nullptr, false);
        const std::string op = b.is_object() ? b.value("op", "") : "";
        if (op != "mkdir" && op != "rm" && op != "rename") return reply(res, 400, {{"error", "unknown operation"}});
        DiskCtx c;
        if (!openDisk(cfgDir_, req, b, true, c, res) || !mountPart(c, req, b, res)) return;
        bool ok = false;
        if (op == "mkdir") ok = c.img.makeDir(b.value("dir", ""), b.value("name", ""), c.error);
        else if (op == "rename") ok = c.img.rename(b.value("target", ""), b.value("name", ""), c.error);
        else { ok = true; for (const auto& t : b.value("targets", json::array())) if (t.is_string() && !(ok = c.img.remove(t.get<std::string>(), c.error))) break; }
        if (!ok) return reply(res, 400, {{"error", c.error}});
        reply(res, 200, {{"ok", true}});
    });
    // Windows MIDI devices, for the profile editor's suggestions (midi.out / midi.in accept part of a name).
    svr_->Get("/api/midi", [guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        json o = json::array(), i = json::array();
        for (UINT d = 0; d < midiOutGetNumDevs(); ++d) { MIDIOUTCAPSW c{}; if (midiOutGetDevCapsW(d, &c, sizeof c) == MMSYSERR_NOERROR) o.push_back(narrow(c.szPname)); }
        for (UINT d = 0; d < midiInGetNumDevs(); ++d) { MIDIINCAPSW c{}; if (midiInGetDevCapsW(d, &c, sizeof c) == MMSYSERR_NOERROR) i.push_back(narrow(c.szPname)); }
        reply(res, 200, {{"out", o}, {"in", i}});
    });
    svr_->Post("/api/pick", [guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        const std::string p = req.get_param_value("save") == "1" ? pickSavePath(req.get_param_value("kind")) : pickPath(req.get_param_value("type") == "folder", req.get_param_value("kind"));
        reply(res, 200, {{"path", p}});
    });
}

bool WebUi::start(std::string& error) {
    routes();
    port_ = svr_->bind_to_any_port("127.0.0.1");
    if (port_ <= 0) { error = "cannot bind loopback port"; return false; }
    thread_ = std::thread([this] { svr_->listen_after_bind(); });
    return true;
}

void WebUi::stop() {
    scanCancel_ = true;
    if (scanThread_.joinable()) scanThread_.join();
    ssCancel_ = true;
    if (ssThread_.joinable()) ssThread_.join();
    if (svr_) svr_->stop();
    if (thread_.joinable()) thread_.join();
}

}
