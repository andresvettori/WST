// Phase L: control pipe protocol (in-process server + client).
#include "ipc.h"

#include <cstdio>
#include <algorithm>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main() {
    static std::atomic<int> resets{0};
    wst::ipc::serve([](const std::string& c) -> std::string {
        if (c == "reset") { ++resets; return "ok\n"; }
        if (c == "info") return "pid=1\nname=TEST.PRG\npaused=0\nhwnd=42\n";
        return "error=unknown command\n";
    });
    const DWORD me = GetCurrentProcessId();
    Sleep(100);
    const auto pids = wst::ipc::workerPids();
    REQUIRE(std::find(pids.begin(), pids.end(), me) != pids.end());
    const auto info = wst::ipc::parseInfo(wst::ipc::request(me, "info"));
    REQUIRE(info.at("name") == "TEST.PRG" && info.at("hwnd") == "42");
    REQUIRE(wst::ipc::request(me, "reset") == "ok\n");
    REQUIRE(wst::ipc::request(me, "reset") == "ok\n");
    REQUIRE(resets == 2);
    REQUIRE(wst::ipc::request(me, "reset\r") == "ok\n");   // CRLF tolerated
    REQUIRE(resets == 3);
    REQUIRE(wst::ipc::request(me, "bogus").find("error") == 0);
    REQUIRE(wst::ipc::request(999999, "info").empty());       // no such worker
    std::puts("PASS phase L");
    return 0;
}
