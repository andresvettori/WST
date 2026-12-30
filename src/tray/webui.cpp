#include <httplib.h>
#include "webui.h"

#include <windows.h>
#include <bcrypt.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

#include "config.h"
#include "ipc.h"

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
            static const COMDLG_FILTERSPEC disk[] = {{L"Atari disk images (*.st;*.msa)", L"*.st;*.msa"}, {L"All files", L"*.*"}};
            static const COMDLG_FILTERSPEC hd[] = {{L"Hard-disk images (*.img;*.hd;*.hdf;*.vhd)", L"*.img;*.hd;*.hdf;*.vhd"}, {L"All files", L"*.*"}};
            if (kind == "rom") dlg->SetFileTypes(2, rom); else if (kind == "disk") dlg->SetFileTypes(2, disk); else if (kind == "hd") dlg->SetFileTypes(2, hd);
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
    res.set_content(j.dump(), "application/json");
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
    svr_->Post("/api/pick", [guard](const httplib::Request& req, httplib::Response& res) {
        if (!guard(req, res)) return;
        const std::string p = pickPath(req.get_param_value("type") == "folder", req.get_param_value("kind"));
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
    if (svr_) svr_->stop();
    if (thread_.joinable()) thread_.join();
}

}
