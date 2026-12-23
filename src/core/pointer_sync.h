#pragma once
// Integrated host pointer over the IKBD's relative mouse (what GEM uses).
//
// GEM clamps its pointer to the screen, so (0,0) is a known state: after the host pointer enters the
// window (or the resolution changes) we "home" it with a large negative move, then move to the target.
// After that every host position becomes a relative delta from the last position we put the pointer at.
#include <algorithm>
#include <utility>
#include <vector>

namespace wst {

class PointerSync {
public:
    void setScreen(int w, int h) { if (w != w_ || h != h_) { w_ = w; h_ = h; homed_ = false; } }
    void lost() { homed_ = false; }                       // pointer left the window / focus lost
    // nx, ny in 0..1 over the ST picture. Returns the relative moves to send, in order.
    std::vector<std::pair<int, int>> target(double nx, double ny) {
        std::vector<std::pair<int, int>> out;
        const int tx = std::clamp(static_cast<int>(nx * w_), 0, w_ - 1);
        const int ty = std::clamp(static_cast<int>(ny * h_), 0, h_ - 1);
        if (!homed_) {
            out.push_back({-2 * w_, -2 * h_});
            x_ = y_ = 0;
            homed_ = true;
        }
        if (tx != x_ || ty != y_) { out.push_back({tx - x_, ty - y_}); x_ = tx; y_ = ty; }
        return out;
    }
    int x() const { return x_; }
    int y() const { return y_; }
private:
    int w_ = 320, h_ = 200, x_ = 0, y_ = 0;
    bool homed_ = false;
};

}
