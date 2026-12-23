// Atari-style "Fuji" logo rendered at runtime into an HICON (supersampled, alpha), so no binary asset is needed.
#pragma once
#include <windows.h>
#include <cmath>
#include <vector>

namespace wst {

// Geometry of content/images/AtariFuji.svg (viewBox 0 2.346 24 19.308): left arm outline (cubic segments), mirrored
// for the right arm, plus the central stem. Point-in-polygon on the flattened outline.
namespace fuji_detail {
struct P { double x, y; };
using Poly = std::vector<P>;
inline void cubic(Poly& o, P a, P b, P c, P d) {
    for (int i = 1; i <= 12; ++i) {
        const double t = i / 12.0, u = 1 - t;
        o.push_back({u*u*u*a.x + 3*u*u*t*b.x + 3*u*t*t*c.x + t*t*t*d.x, u*u*u*a.y + 3*u*u*t*b.y + 3*u*t*t*c.y + t*t*t*d.y});
    }
}
inline const std::vector<Poly>& shapes() {
    static const std::vector<Poly> s = [] {
        Poly l{{0, 21.653}};
        cubic(l, {0, 21.653}, {0, 21.653}, {3.154, 21.298}, {5.612, 19.269});
        cubic(l, {5.612, 19.269}, {7.951, 17.339}, {8.797, 15.677}, {9.382, 13.793});
        cubic(l, {9.382, 13.793}, {9.966, 11.908}, {10.053, 7.374}, {10.053, 6.029});
        l.push_back({10.053, 2.346}); l.push_back({8.598, 2.346}); l.push_back({8.598, 3.711});
        cubic(l, {8.598, 3.711}, {8.574, 5.752}, {8.398, 9.629}, {7.463, 12.155});
        cubic(l, {7.463, 12.155}, {5.203, 18.242}, {0, 18.775}, {0, 18.775});
        // Small-icon legibility: nudge the arm tops outward and slim the stem so the gaps survive at 16 px.
        for (P& p : l) { const double k = (p.x - 3) / 4; p.x -= 0.6 * (k < 0 ? 0 : k > 1 ? 1 : k); }
        Poly r; for (const P& p : l) r.push_back({24 - p.x, p.y});
        Poly stem{{10.95, 2.348}, {13.05, 2.348}, {13.05, 21.654}, {10.95, 21.654}};
        return std::vector<Poly>{l, r, stem};
    }();
    return s;
}
inline bool inside(const Poly& p, double x, double y) {
    bool in = false;
    for (size_t i = 0, j = p.size() - 1; i < p.size(); j = i++)
        if ((p[i].y > y) != (p[j].y > y) && x < (p[j].x - p[i].x) * (y - p[i].y) / (p[j].y - p[i].y) + p[i].x) in = !in;
    return in;
}
} // namespace fuji_detail

// Coverage of the Fuji at (x,y) in the unit square (logo centred, aspect kept).
inline bool fujiHit(double x, double y) {
    const double X = x * 24.0, Y = 2.346 + 19.308 / 2 + (y - 0.5) * 24.0;
    for (const auto& s : fuji_detail::shapes()) if (fuji_detail::inside(s, X, Y)) return true;
    return false;
}

inline HICON makeFujiIcon(int n, COLORREF rgb = RGB(0xE4, 0x20, 0x2E)) {
    BITMAPV5HEADER bi{};
    bi.bV5Size = sizeof(bi); bi.bV5Width = n; bi.bV5Height = -n; bi.bV5Planes = 1; bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask = 0x00FF0000; bi.bV5GreenMask = 0x0000FF00; bi.bV5BlueMask = 0x000000FF; bi.bV5AlphaMask = 0xFF000000;
    void* bits = nullptr;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bi), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    if (!color) return nullptr;
    auto* px = static_cast<unsigned*>(bits);
    constexpr int S = 4;
    for (int j = 0; j < n; ++j)
        for (int i = 0; i < n; ++i) {
            int hit = 0;
            for (int sj = 0; sj < S; ++sj)
                for (int si = 0; si < S; ++si)
                    hit += fujiHit((i + (si + 0.5) / S) / n, (j + (sj + 0.5) / S) / n) ? 1 : 0;
            const unsigned a = unsigned(hit * 255 / (S * S));
            const unsigned r = GetRValue(rgb) * a / 255, g = GetGValue(rgb) * a / 255, b = GetBValue(rgb) * a / 255;   // premultiplied
            px[j * n + i] = (a << 24) | (r << 16) | (g << 8) | b;
        }
    HBITMAP mask = CreateBitmap(n, n, 1, 1, nullptr);
    ICONINFO ii{}; ii.fIcon = TRUE; ii.hbmColor = color; ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(color); DeleteObject(mask);
    return icon;
}

} // namespace wst
