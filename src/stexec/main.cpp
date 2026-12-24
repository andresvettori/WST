// stexec: launcher used by Explorer file associations and "Open with".
// One worker (emulator instance) per program; the worker itself enforces single-instance and
// focuses the existing window if the program is already running.
#include "assoc.h"

#define NOMINMAX
#include <windows.h>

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

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const fs::path dir = fs::path(self).parent_path();

    if (argc >= 2) {
        const std::wstring a1 = argv[1];
        std::string err;
        if (a1 == L"--register") {
            const bool def = argc >= 3 && std::wstring(argv[2]) == L"--default";
            if (!wst::registerAssociations(self, def, err)) { message(widen(err), true); return 1; }
            message(def ? L"WST is now the default handler for .PRG .TOS .TTP .APP .ST .MSA."
                        : L"WST added to \"Open with\" for .PRG .TOS .TTP .APP .ST .MSA.\nUse --register --default to make it the default.", false);
            return 0;
        }
        if (a1 == L"--unregister") {
            wst::unregisterAssociations(err);
            message(L"WST file associations removed.", false);
            return 0;
        }
    }
    if (argc < 2) {
        message(L"Usage: stexec <program.prg|.tos|.ttp|disk.st|disk.msa> [worker options]\n"
                L"       stexec --register [--default] | --unregister", false);
        return 2;
    }

    const fs::path worker = dir / L"worker.exe";
    if (!fs::exists(worker)) { message(L"worker.exe not found next to stexec.exe", true); return 1; }
    std::wstring cmd = quote(worker.wstring());
    for (int i = 1; i < argc; ++i) {
        std::wstring a = argv[i];
        if (i == 1 && a.rfind(L"--", 0) != 0) a = fs::absolute(a).lexically_normal().wstring();   // the program path
        cmd += L" " + quote(a);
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
                        nullptr, fs::absolute(argv[1]).parent_path().c_str(), &si, &pi)) {
        message(L"Cannot start worker.exe (error " + std::to_wstring(GetLastError()) + L")", true);
        return 1;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
