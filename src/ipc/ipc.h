#pragma once
// Tiny line-based request/response protocol over per-worker named pipes (\\.\pipe\WST.worker.<pid>).
// Commands: info | pause | resume | reset | close.  info answers "key=value" lines.
#define NOMINMAX
#include <windows.h>

#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace wst::ipc {

inline std::wstring pipeName(DWORD pid) { return L"\\\\.\\pipe\\WST.worker." + std::to_wstring(pid); }

// Client: one request, one reply. Empty string on failure.
inline std::string request(DWORD pid, const std::string& cmd, DWORD timeoutMs = 300) {
    const std::wstring name = pipeName(pid);
    // The server makes its next pipe instance only after it has answered the previous client, so for a moment there may be no
    // instance at all (WaitNamedPipe then fails at once) or only a busy one: keep trying until the timeout.
    const DWORD start = GetTickCount();
    HANDLE h = INVALID_HANDLE_VALUE;
    for (;;) {
        h = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) break;
        const DWORD err = GetLastError();
        const DWORD spent = GetTickCount() - start;
        if ((err != ERROR_PIPE_BUSY && err != ERROR_FILE_NOT_FOUND) || spent >= timeoutMs) return {};
        if (err == ERROR_PIPE_BUSY) WaitNamedPipeW(name.c_str(), timeoutMs - spent); else Sleep(2);
    }
    std::string line = cmd + "\n";
    DWORD n = 0;
    std::string out;
    if (WriteFile(h, line.data(), DWORD(line.size()), &n, nullptr)) {
        char buf[2048];
        while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n) out.append(buf, n);
    }
    CloseHandle(h);
    return out;
}

// PIDs of running workers (their pipes exist).
inline std::vector<DWORD> workerPids() {
    std::vector<DWORD> v;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(L"\\\\.\\pipe\\*", &fd);
    if (h == INVALID_HANDLE_VALUE) return v;
    do {
        const std::wstring n = fd.cFileName;
        if (n.rfind(L"WST.worker.", 0) == 0) v.push_back(DWORD(std::wcstoul(n.c_str() + 11, nullptr, 10)));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return v;
}

inline std::map<std::string, std::string> parseInfo(const std::string& s) {
    std::map<std::string, std::string> m;
    size_t p = 0;
    while (p < s.size()) {
        size_t e = s.find('\n', p);
        if (e == std::string::npos) e = s.size();
        const std::string line = s.substr(p, e - p);
        const size_t eq = line.find('=');
        if (eq != std::string::npos) m[line.substr(0, eq)] = line.substr(eq + 1);
        p = e + 1;
    }
    return m;
}

// Server: runs a detached thread answering requests with `handler(cmd) -> reply`.
inline void serve(std::function<std::string(const std::string&)> handler) {
    std::thread([handler = std::move(handler)] {
        const std::wstring name = pipeName(GetCurrentProcessId());
        for (;;) {
            HANDLE h = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                        PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, nullptr);   // default DACL: same user only
            if (h == INVALID_HANDLE_VALUE) return;
            if (ConnectNamedPipe(h, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED) {
                char buf[256]; DWORD n = 0;
                std::string cmd;
                while (cmd.find('\n') == std::string::npos && cmd.size() < 200 && ReadFile(h, buf, sizeof(buf), &n, nullptr) && n)
                    cmd.append(buf, n);
                cmd = cmd.substr(0, cmd.find('\n'));
                while (!cmd.empty() && (cmd.back() == '\r' || cmd.back() == ' ')) cmd.pop_back();   // tolerate CRLF clients
                const std::string reply = handler(cmd);
                WriteFile(h, reply.data(), DWORD(reply.size()), &n, nullptr);
                FlushFileBuffers(h);
            }
            DisconnectNamedPipe(h);
            CloseHandle(h);
        }
    }).detach();
}

}
