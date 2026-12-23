#pragma once
// One emulator instance per program: a named mutex per program key; a second launch focuses
// the existing window (found through a window property set by the owner) and exits.
#define NOMINMAX
#include <windows.h>
#include <SDL.h>
#include <SDL_syswm.h>

#include <functional>
#include <string>

namespace wst {

class InstanceLock {
public:
    ~InstanceLock() { if (mutex_) CloseHandle(mutex_); }
    // True if this process is the first for `key`. Otherwise the existing window is raised.
    bool acquire(const std::string& key) {
        hash_ = std::hash<std::string>{}(key);
        const std::wstring name = L"Local\\WST.Instance." + std::to_wstring(hash_);
        mutex_ = CreateMutexW(nullptr, TRUE, name.c_str());
        if (mutex_ && GetLastError() == ERROR_ALREADY_EXISTS) { focusExisting(); CloseHandle(mutex_); mutex_ = nullptr; return false; }
        return true;
    }
    // Mark the SDL window so later launches can find it.
    void tag(SDL_Window* w) const {
        SDL_SysWMinfo info; SDL_VERSION(&info.version);
        if (SDL_GetWindowWMInfo(w, &info)) SetPropW(info.info.win.window, L"WST.Key", reinterpret_cast<HANDLE>(static_cast<uintptr_t>(hash_)));
    }
private:
    HANDLE mutex_ = nullptr;
    size_t hash_ = 0;
    static BOOL CALLBACK enumProc(HWND h, LPARAM p) {
        auto* self = reinterpret_cast<InstanceLock*>(p);
        if (GetPropW(h, L"WST.Key") == reinterpret_cast<HANDLE>(static_cast<uintptr_t>(self->hash_))) {
            if (IsIconic(h)) ShowWindow(h, SW_RESTORE);
            SetForegroundWindow(h);
            return FALSE;
        }
        return TRUE;
    }
    void focusExisting() { EnumWindows(enumProc, reinterpret_cast<LPARAM>(this)); }
};

}
