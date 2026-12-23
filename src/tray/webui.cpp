#include <httplib.h>
#include "webui.h"

#include <windows.h>
#include <bcrypt.h>
#include <shobjidl.h>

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
            if (kind == "rom") dlg->SetFileTypes(2, rom); else if (kind == "disk") dlg->SetFileTypes(2, disk);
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
