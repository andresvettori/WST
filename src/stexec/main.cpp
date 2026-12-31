// stexec: launcher used by Explorer file associations and "Open with".
// One worker (emulator instance) per program; the worker itself enforces single-instance and
// focuses the existing window if the program is already running.
#include "assoc.h"

#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

static void message(const std::wstring& text, bool error) {
    MessageBoxW(nullptr, text.c_str(), L"WST", MB_OK | (error ? MB_ICONERROR : MB_ICONINFORMATION));
}
static std::wstring widen(const std::string& s) { return std::wstring(s.begin(), s.end()); }

static std::wstring quote(const std::wstring& s) {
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


// ---- profile selector (a plain Win32 window: list of <config>/profiles/<Name> folders) ----
static fs::path configDirW() {
    wchar_t env[MAX_PATH];
    if (GetEnvironmentVariableW(L"WST_CONFIG_DIR", env, MAX_PATH)) return env;
    if (GetEnvironmentVariableW(L"APPDATA", env, MAX_PATH)) return fs::path(env) / L"WST";
    return L".";
}

namespace {
struct PickState { std::vector<std::wstring> names; std::wstring chosen; HWND list = nullptr; };
constexpr int kListId = 100, kOkId = IDOK, kCancelId = IDCANCEL;
LRESULT CALLBACK pickProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    PickState* st = reinterpret_cast<PickState*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    switch (m) {
    case WM_CREATE: {
        st = reinterpret_cast<PickState*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        HWND label = CreateWindowW(L"STATIC", L"Choose the machine profile to start:", WS_CHILD | WS_VISIBLE, 12, 10, 360, 18, h, nullptr, nullptr, nullptr);
        st->list = CreateWindowW(L"LISTBOX", nullptr, WS_CHILD | WS_VISIBLE | WS_BORDER | WS_VSCROLL | LBS_NOTIFY, 12, 32, 360, 190, h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kListId)), nullptr, nullptr);
        HWND ok = CreateWindowW(L"BUTTON", L"Start", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON, 212, 232, 75, 26, h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kOkId)), nullptr, nullptr);
        HWND cancel = CreateWindowW(L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE, 297, 232, 75, 26, h, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kCancelId)), nullptr, nullptr);
        for (HWND c : {label, st->list, ok, cancel}) SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        for (const auto& n : st->names) SendMessageW(st->list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(n.c_str()));
        SendMessageW(st->list, LB_SETCURSEL, 0, 0);
        SetFocus(st->list);
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(w);
        if (id == kOkId || (id == kListId && HIWORD(w) == LBN_DBLCLK)) {
            const LRESULT sel = SendMessageW(st->list, LB_GETCURSEL, 0, 0);
            if (sel != LB_ERR) { st->chosen = st->names[static_cast<size_t>(sel)]; DestroyWindow(h); }
            return 0;
        }
        if (id == kCancelId) { DestroyWindow(h); return 0; }
        break;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
}

// Returns the chosen profile's folder name, or empty (cancelled / no profiles: the user is told where to create them).
static std::wstring pickProfile() {
    const fs::path root = configDirW() / L"profiles";
    PickState st;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(root, ec))
        if (e.is_directory(ec) && fs::exists(e.path() / L"profile.json", ec)) st.names.push_back(e.path().filename().wstring());
    std::sort(st.names.begin(), st.names.end(), [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    if (st.names.empty()) {
        message(L"No profiles found.\n\nCreate a folder with a profile.json for each machine in:\n" + root.wstring() + L"\n\nExample: " + (root / L"Games" / L"profile.json").wstring(), false);
        return L"";
    }
    WNDCLASSW wc{};
    wc.lpfnWndProc = pickProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = L"WST.ProfilePicker";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    RegisterClassW(&wc);
    RECT r{0, 0, 384, 270};
    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);
    const int w = r.right - r.left, h = r.bottom - r.top;
    HWND win = CreateWindowExW(WS_EX_TOPMOST, wc.lpszClassName, L"WST - choose a profile", WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                               (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 3, w, h, nullptr, nullptr, wc.hInstance, &st);
    if (!win) return L"";
    SetForegroundWindow(win);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { if (!IsDialogMessageW(win, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); } }
    return st.chosen;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path dir = fs::path(self).parent_path();

    if (argc >= 2) {
        const std::wstring a1 = argv[1];
        std::string err;
        // --quiet (installer): no message boxes, the exit code tells the result
        bool def = false, quiet = false;
        for (int i = 2; i < argc; ++i) { if (std::wstring(argv[i]) == L"--default") def = true; else if (std::wstring(argv[i]) == L"--quiet") quiet = true; }
        if (a1 == L"--register") {
            if (!wst::registerAssociations(self, def, err)) { if (!quiet) message(widen(err), true); return 1; }
            if (!quiet) message(def ? L"WST is now the default handler for .PRG .TOS .TTP .APP .ST .MSA .STX."
                        : L"WST added to \"Open with\" for .PRG .TOS .TTP .APP .ST .MSA .STX.\nUse --register --default to make it the default.", false);
            return 0;
        }
        if (a1 == L"--unregister") {
            wst::unregisterAssociations(err);
            if (!quiet) message(L"WST file associations removed.", false);
            return 0;
        }
    }
    // Profile selector: no arguments, --profiles, or the artificial launcher stub (an ATARI.PRG / DESKTOP.PRG of a few bytes at most,
    // see docs/config.md) -> pick one of <config>/profiles/<Name> and start the emulator with it and no program.
    bool selector = argc < 2 || std::wstring(argv[1]) == L"--profiles";
    if (!selector && argc >= 2) {
        std::error_code ec;
        std::wstring n = fs::path(argv[1]).filename().wstring();
        for (auto& c : n) c = static_cast<wchar_t>(towupper(c));
        if ((n == L"ATARI.PRG" || n == L"DESKTOP.PRG") && fs::exists(argv[1], ec) && fs::file_size(argv[1], ec) <= 64) selector = true;
    }

    const fs::path worker = dir / L"worker.exe";
    if (!fs::exists(worker)) { message(L"worker.exe not found next to stexec.exe", true); return 1; }
    std::wstring cmd = quote(worker.wstring());
    fs::path workDir = dir;
    if (selector) {
        const std::wstring name = pickProfile();
        if (name.empty()) return 0;
        cmd += L" --profile-name " + quote(name);
    } else {
        for (int i = 1; i < argc; ++i) {
            std::wstring a = argv[i];
            if (i == 1 && a.rfind(L"--", 0) != 0) a = fs::absolute(a).lexically_normal().wstring();   // the program path
            cmd += L" " + quote(a);
        }
        workDir = fs::absolute(argv[1]).parent_path();
    }
    if (GetAsyncKeyState(VK_SHIFT) & 0x8000) cmd += L" --no-autorun";   // Shift held: desktop first, image inserted after it
    // Start the tray (once per session) so the user always has the management icon.
    {
        HANDLE tray = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\WST.Tray");
        if (tray) CloseHandle(tray);
        else if (fs::exists(dir / L"wst-tray.exe")) {
            STARTUPINFOW tsi{}; tsi.cb = sizeof(tsi);
            PROCESS_INFORMATION tpi{};
            std::wstring tcmd = quote((dir / L"wst-tray.exe").wstring());
            std::vector<wchar_t> tb(tcmd.begin(), tcmd.end()); tb.push_back(0);
            if (CreateProcessW((dir / L"wst-tray.exe").c_str(), tb.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, dir.c_str(), &tsi, &tpi)) {
                CloseHandle(tpi.hThread); CloseHandle(tpi.hProcess);
            }
        }
    }
    STARTUPINFOW si{}; si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end()); buf.push_back(0);
    if (!CreateProcessW(worker.c_str(), buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                        nullptr, workDir.c_str(), &si, &pi)) {
        message(L"Cannot start worker.exe (error " + std::to_wstring(GetLastError()) + L")", true);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
