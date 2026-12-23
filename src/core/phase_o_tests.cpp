// Phase O: IKBD absolute mouse commands and the integrated-pointer helper.
#include "atari_ikbd.h"
#include "pointer_sync.h"

#include <cstdio>
#include <vector>

#define REQUIRE(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

using wst::AtariIkbd;
static std::vector<int> drain(AtariIkbd& k) { std::vector<int> v; while (k.hasOutput()) v.push_back(k.pop()); return v; }
static void send(AtariIkbd& k, std::initializer_list<int> b) { for (int x : b) k.receive(std::uint8_t(x)); }

int main() {
    AtariIkbd k; k.reset();
    // Relative by default.
    k.mouseMove(3, -2);
    REQUIRE(drain(k) == (std::vector<int>{0xF8, 3, 0xFE}));
    // Absolute mode 640x400: motion is accumulated and clamped, nothing is sent until interrogated.
    send(k, {0x09, 0x02, 0x80, 0x01, 0x90});
    REQUIRE(k.mouseMode() == AtariIkbd::MouseMode::Absolute);
    k.mouseMove(100, 50); k.mouseMove(1000, 1000);
    REQUIRE(!k.hasOutput() && k.absX() == 640 && k.absY() == 400);
    send(k, {0x0E, 0x00, 0x01, 0x00, 0x00, 0x32});     // load (256, 50)
    send(k, {0x0D});
    REQUIRE(drain(k) == (std::vector<int>{0xF7, 0, 0x01, 0x00, 0x00, 0x32}));
    k.mouseAbsolute(321, 10);
    send(k, {0x0D});
    REQUIRE(drain(k) == (std::vector<int>{0xF7, 0, 0x01, 0x41, 0x00, 0x0A}));
    // Y at bottom (0x0F): reported mirrored.
    send(k, {0x0F, 0x0D});
    REQUIRE(drain(k) == (std::vector<int>{0xF7, 0, 0x01, 0x41, 0x01, 0x86}));   // 400-10 = 390 = $0186
    send(k, {0x10});
    // Button transitions are accumulated; action 0x07 bit0 reports on press, bit1 on release.
    k.mouseButtons(true, false);
    REQUIRE(!k.hasOutput());
    send(k, {0x07, 0x03});
    k.mouseButtons(false, false);                        // left released -> report (L press seen earlier + release)
    auto r = drain(k);
    REQUIRE(r.size() == 6 && r[0] == 0xF7 && r[1] == (4 | 8));
    k.mouseButtons(false, true);                         // right pressed -> immediate report
    r = drain(k);
    REQUIRE(r.size() == 6 && r[1] == 1);
    // Back to relative, disable.
    send(k, {0x08});
    k.mouseMove(1, 1);
    REQUIRE(drain(k).size() == 3);
    send(k, {0x12});
    k.mouseMove(1, 1);
    REQUIRE(!k.hasOutput() && !k.mouseEnabled());

    // Pointer sync: first target homes (a move far past the corner), then relative deltas.
    wst::PointerSync ps;
    ps.setScreen(640, 400);
    auto m = ps.target(0.5, 0.25);
    REQUIRE(m.size() == 2 && m[0].first == -1280 && m[0].second == -800 && m[1].first == 320 && m[1].second == 100);
    m = ps.target(0.5, 0.25);
    REQUIRE(m.empty());
    m = ps.target(0.75, 0.0);
    REQUIRE(m.size() == 1 && m[0].first == 160 && m[0].second == -100 && ps.x() == 480 && ps.y() == 0);
    m = ps.target(2.0, 2.0);                              // outside the picture: clamped to the last pixel
    REQUIRE(m.size() == 1 && ps.x() == 639 && ps.y() == 399);
    ps.setScreen(320, 200);                               // resolution change: home again
    REQUIRE(ps.target(0.0, 0.0).size() == 1);
    ps.lost();
    REQUIRE(ps.target(0.5, 0.5).size() == 2);
    std::puts("PASS phase O");
    return 0;
}
