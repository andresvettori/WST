// wst-tray: notification-area icon. Lists running emulator instances (found through their control
// pipes) with focus / pause / reset / close, opens the configuration and toggles start with Windows.
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>

#include <filesystem>
#include <memory>
#include <fstream>
#include <string>
#include <vector>

#include "config.h"
#include "ipc.h"
#include "fuji_icon.h"
#include "webui.h"

namespace fs = std::filesystem;

namespace {
constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT kTimer = 1;
enum : UINT { ID_SETTINGS = 6, ID_CFG = 1, ID_DIR, ID_AUTOSTART, ID_REGISTER, ID_QUIT, ID_PROFDIR = 7, ID_INST = 1000, ID_PROF = 5000 };
enum Action { Focus, TogglePause, Reset, Close };
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

fs::path selfDirForUi() { wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); return fs::path(p).parent_path() / "ui"; }

struct Inst { DWORD pid; std::string name; bool paused; HWND hwnd; };
std::vector<Inst> g_insts;
NOTIFYICONDATAW g_nid{};
std::unique_ptr<wst::WebUi> g_web;

void openSettings() {
    if (!g_web) {
        g_web = std::make_unique<wst::WebUi>(selfDirForUi(), wst::configDir());
        std::string err;
        if (!g_web->start(err)) { MessageBoxW(nullptr, L"Cannot start the settings server.", L"WST", MB_OK | MB_ICONERROR); g_web.reset(); return; }
    }
    const std::string u = g_web->url();
    ShellExecuteA(nullptr, "open", u.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n);
    return w;
}

void refresh() {
    g_insts.clear();
    for (DWORD pid : wst::ipc::workerPids()) {
        auto m = wst::ipc::parseInfo(wst::ipc::request(pid, "info"));
        if (m.empty()) continue;
        g_insts.push_back({pid, m["name"], m["paused"] == "1", reinterpret_cast<HWND>(std::strtoull(m["hwnd"].c_str(), nullptr, 10))});
    }
    const std::wstring tip = L"WST - " + std::to_wstring(g_insts.size()) + L" running";
    wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

fs::path selfDir() { wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); return fs::path(p).parent_path(); }
fs::path configFile() { return wst::configDir() / "config.json"; }

bool autostartOn() {
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, L"WST Tray", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}
void setAutostart(bool on) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &k) != ERROR_SUCCESS) return;
    if (on) {
        wchar_t p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH);
        const std::wstring v = L"\"" + std::wstring(p) + L"\"";
        RegSetValueExW(k, L"WST Tray", 0, REG_SZ, reinterpret_cast<const BYTE*>(v.c_str()), DWORD((v.size() + 1) * 2));
    } else RegDeleteValueW(k, L"WST Tray");
    RegCloseKey(k);
}

void openConfig() {
    const fs::path f = configFile();
    std::error_code ec;
    if (!fs::exists(f, ec)) {                      // seed a documented-by-example file
        std::string err;
        wst::Profile p;
        p.scale = 3; p.volume = 100; p.captureMouse = false;
        wst::saveProfileFile(f, p, err);
    }
    ShellExecuteW(nullptr, L"open", f.c_str(), nullptr, nullptr, SW_SHOWNORMAL);   // default JSON editor
}

std::wstring quoteArg(const std::wstring& s) {
    std::wstring r = L"\"";
    size_t bs = 0;
    for (wchar_t c : s) {
        if (c == L'\\') { ++bs; r += c; continue; }
        if (c == L'"') { r.append(bs + 1, L'\\'); r += c; bs = 0; continue; }
        bs = 0; r += c;
    }
    r.append(bs, L'\\');   // backslashes before the closing quote must be doubled
    return r + L"\"";
}

// Starts worker.exe with a profile folder (<config>/profiles/<name>). The worker allows one instance per profile and
// raises the window of the running one instead of starting a second machine on the same disks.
void startProfile(const std::string& name) {
    const fs::path worker = selfDir() / L"worker.exe";
    std::error_code ec;
    if (!fs::exists(worker, ec)) { MessageBoxW(nullptr, L"worker.exe not found next to wst-tray.exe.", L"WST", MB_OK | MB_ICONERROR); return; }
    std::wstring cmd = quoteArg(worker.wstring()) + L" --profile-name " + quoteArg(widen(name));
    std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    STARTUPINFOW si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(worker.c_str(), buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                        nullptr, selfDir().c_str(), &si, &pi)) {
        MessageBoxW(nullptr, (L"Cannot start worker.exe (error " + std::to_wstring(GetLastError()) + L")").c_str(), L"WST", MB_OK | MB_ICONERROR);
        return;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

void showMenu(HWND hwnd) {
    refresh();
    HMENU menu = CreatePopupMenu();
    if (g_insts.empty()) AppendMenuW(menu, MF_GRAYED, 0, L"No programs running");
    for (size_t i = 0; i < g_insts.size(); ++i) {
        HMENU sub = CreatePopupMenu();
        const UINT base = ID_INST + UINT(i) * 10;
        AppendMenuW(sub, MF_STRING, base + Focus, L"Show window");
        AppendMenuW(sub, MF_STRING, base + TogglePause, g_insts[i].paused ? L"Resume" : L"Pause");
        AppendMenuW(sub, MF_STRING, base + Reset, L"Reset");
        AppendMenuW(sub, MF_STRING, base + Close, L"Close");
        AppendMenuW(menu, MF_POPUP | MF_STRING, reinterpret_cast<UINT_PTR>(sub),
                    (widen(g_insts[i].name) + (g_insts[i].paused ? L"  (paused)" : L"")).c_str());
    }
    // Profiles: <config>/profiles/<Name>/profile.json. A running one is ticked; choosing it raises its window.
    const std::vector<std::string> profiles = wst::listProfiles(wst::configDir());
    {
        HMENU psub = CreatePopupMenu();
        if (profiles.empty()) AppendMenuW(psub, MF_GRAYED, 0, L"No profiles yet");
        for (size_t i = 0; i < profiles.size(); ++i) {
            bool running = false;
            for (const Inst& in : g_insts) if (in.name == profiles[i]) running = true;
            AppendMenuW(psub, MF_STRING | (running ? MF_CHECKED : 0), ID_PROF + UINT(i), widen(profiles[i]).c_str());
        }
        AppendMenuW(psub, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(psub, MF_STRING, ID_PROFDIR, L"Open profiles folder");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_POPUP | MF_STRING, reinterpret_cast<UINT_PTR>(psub), L"Start profile");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_SETTINGS, L"Settings...");
    AppendMenuW(menu, MF_STRING, ID_CFG, L"Edit config.json (advanced)");
    AppendMenuW(menu, MF_STRING, ID_DIR, L"Open configuration folder");
    AppendMenuW(menu, MF_STRING | (autostartOn() ? MF_CHECKED : 0), ID_AUTOSTART, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, ID_REGISTER, L"Add to \"Open with\" (.prg .st .msa .stx ...)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_QUIT, L"Exit tray");
    POINT pt; GetCursorPos(&pt);
    SetForegroundWindow(hwnd);                     // required so the menu closes when clicking elsewhere
    const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
    if (cmd == 0) return;
    switch (cmd) {
    case ID_SETTINGS: openSettings(); return;
    case ID_CFG: openConfig(); return;
    case ID_DIR: { std::error_code ec; fs::create_directories(wst::configDir(), ec); ShellExecuteW(nullptr, L"open", wst::configDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
    case ID_AUTOSTART: setAutostart(!autostartOn()); return;
    case ID_REGISTER: ShellExecuteW(nullptr, L"open", (selfDir() / L"stexec.exe").c_str(), L"--register", nullptr, SW_SHOWNORMAL); return;
    case ID_QUIT: DestroyWindow(hwnd); return;
    case ID_PROFDIR: { const fs::path d = wst::configDir() / "profiles"; std::error_code ec; fs::create_directories(d, ec); ShellExecuteW(nullptr, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL); return; }
    }
    if (cmd >= ID_PROF && cmd < ID_PROF + profiles.size()) { startProfile(profiles[cmd - ID_PROF]); return; }
    if (cmd >= ID_INST) {
        const size_t i = (cmd - ID_INST) / 10;
        if (i >= g_insts.size()) return;
        const Inst& in = g_insts[i];
        switch ((cmd - ID_INST) % 10) {
        case Focus:
            if (IsIconic(in.hwnd)) ShowWindow(in.hwnd, SW_RESTORE);
            SetForegroundWindow(in.hwnd);
            break;
        case TogglePause: wst::ipc::request(in.pid, in.paused ? "resume" : "pause"); break;
        case Reset: wst::ipc::request(in.pid, "reset"); break;
        case Close: wst::ipc::request(in.pid, "close"); break;
        }
    }
}

LRESULT CALLBACK wndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_TRAY:
        if (LOWORD(l) == WM_RBUTTONUP || LOWORD(l) == WM_LBUTTONUP) showMenu(h);
        return 0;
    case WM_TIMER: refresh(); return 0;
    case WM_DESTROY:
        KillTimer(h, kTimer);
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\WST.Tray");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;       // already running
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndProc; wc.hInstance = inst; wc.lpszClassName = L"WSTTrayWindow";
    RegisterClassW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"WST Tray", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = wst::makeFujiIcon(GetSystemMetrics(SM_CXSMICON));
    if (!g_nid.hIcon) g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(g_nid.szTip, L"WST - Atari ST");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    SetTimer(hwnd, kTimer, 5000, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    g_web.reset();
    CloseHandle(mutex);
    return 0;
}
