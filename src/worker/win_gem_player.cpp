#define NOMINMAX
#include "win_gem_player.h"
#include "clip_text.h"

#include <windows.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>

namespace wst {

namespace {

const std::uint8_t kPens[16][3] = {
    {255, 255, 255}, {0, 0, 0},     {255, 0, 0},     {0, 255, 0},     {0, 0, 255},     {0, 255, 255},   {255, 255, 0},   {255, 0, 255},
    {192, 192, 192}, {128, 128, 128}, {128, 0, 0},   {0, 128, 0},     {0, 0, 128},     {0, 128, 128},   {128, 128, 0},   {128, 0, 128}};

struct State {
    COLORREF pal[256];
    int lineType = 1, lineWidth = 1, lineColor = 1;
    int fillInterior = 0, fillStyle = 1, fillColor = 1, perimeter = 1;
    int textHeight = 13, textColor = 1, textRot = 0, textFont = 1, textEffects = 0, hAlign = 0, vAlign = 0;
    int markType = 3, markHeight = 8, markColor = 1;
    bool clip = false;
    State() { for (int i = 0; i < 256; ++i) pal[i] = i < 16 ? RGB(kPens[i][0], kPens[i][1], kPens[i][2]) : RGB(0, 0, 0); }
    COLORREF col(int i) const { return pal[std::clamp(i, 0, 255)]; }
};

COLORREF blend(COLORREF c, double t) {   // t of the colour over white
    auto m = [&](int v) { return int(255 + (v - 255) * t + 0.5); };
    return RGB(m(GetRValue(c)), m(GetGValue(c)), m(GetBValue(c)));
}

struct Player {
    const GemMeta& m;
    HDC dc;
    State s;
    int ox = 0, oy = 0, W = 1, H = 1;
    double ndcW = 1, ndcH = 1;

    Player(const GemMeta& mm, HDC d) : m(mm), dc(d) {}

    POINT P(int x, int y) const {
        if (m.coords == 0) return {LONG(x * ndcW / 32767.0), LONG((32767 - y) * ndcH / 32767.0)};
        return {x - ox, y - oy};
    }
    LONG L(int v) const { return m.coords == 0 ? LONG(v * ndcW / 32767.0) : v; }

    HPEN pen() const {
        static const int st[8] = {PS_SOLID, PS_SOLID, PS_DASH, PS_DOT, PS_DASHDOT, PS_DASH, PS_DASHDOTDOT, PS_SOLID};
        const int w = std::max(1, s.lineWidth);
        return CreatePen(w > 1 ? PS_SOLID : st[std::clamp(s.lineType, 0, 7)], w, s.col(s.lineColor));
    }
    HBRUSH brush() const {
        switch (s.fillInterior) {
        case 0: return static_cast<HBRUSH>(GetStockObject(NULL_BRUSH));
        case 1: return CreateSolidBrush(s.col(s.fillColor));
        case 3: { static const int hs[12] = {HS_HORIZONTAL, HS_VERTICAL, HS_FDIAGONAL, HS_BDIAGONAL, HS_CROSS, HS_DIAGCROSS, HS_HORIZONTAL, HS_VERTICAL, HS_FDIAGONAL, HS_BDIAGONAL, HS_CROSS, HS_DIAGCROSS};
                  return CreateHatchBrush(hs[std::clamp(s.fillStyle, 1, 12) - 1], s.col(s.fillColor)); }
        case 2: return CreateSolidBrush(blend(s.col(s.fillColor), s.fillStyle >= 1 && s.fillStyle <= 8 ? s.fillStyle / 9.0 : 0.5));
        default: return CreateSolidBrush(blend(s.col(s.fillColor), 0.5));
        }
    }
    HPEN outline() const { return s.perimeter ? CreatePen(PS_SOLID, 1, s.col(s.fillColor)) : static_cast<HPEN>(GetStockObject(NULL_PEN)); }

    template <class F> void filled(F draw) {
        HBRUSH b = brush(); HPEN p = outline();
        HGDIOBJ ob = SelectObject(dc, b), op = SelectObject(dc, p);
        SetBkMode(dc, TRANSPARENT);
        draw();
        SelectObject(dc, ob); SelectObject(dc, op);
        if (s.fillInterior != 0) DeleteObject(b);
        if (s.perimeter) DeleteObject(p);
    }
    template <class F> void stroked(F draw) {
        HPEN p = pen(); HGDIOBJ op = SelectObject(dc, p), ob = SelectObject(dc, GetStockObject(NULL_BRUSH));
        SetBkMode(dc, TRANSPARENT);
        draw();
        SelectObject(dc, op); SelectObject(dc, ob); DeleteObject(p);
    }

    void arcPoint(int cx, int cy, int rx, int ry, int tenths, LONG& x, LONG& y) const {
        const double a = tenths * 3.14159265358979 / 1800.0;
        x = LONG(std::lround(cx + rx * std::cos(a))); y = LONG(std::lround(cy - ry * std::sin(a)));
    }

    void text(const GemRecord& r) {
        if (r.pts.size() < 2 || r.ints.empty()) return;
        std::string a; for (auto c : r.ints) a.push_back(char(c & 255));
        const std::string u = atariToUtf8(a);
        const int n = MultiByteToWideChar(CP_UTF8, 0, u.c_str(), int(u.size()), nullptr, 0);
        std::wstring ws(std::size_t(std::max(n, 0)), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, u.c_str(), int(u.size()), ws.data(), n);
        LOGFONTW lf{}; lf.lfHeight = -LONG(std::max(4.0, L(s.textHeight) * 1.2));
        lf.lfEscapement = lf.lfOrientation = s.textRot;
        lf.lfWeight = (s.textEffects & 1) ? FW_BOLD : (s.textEffects & 2) ? FW_LIGHT : FW_NORMAL;
        lf.lfItalic = (s.textEffects & 4) != 0; lf.lfUnderline = (s.textEffects & 8) != 0; lf.lfCharSet = DEFAULT_CHARSET; lf.lfQuality = ANTIALIASED_QUALITY;
        wcscpy_s(lf.lfFaceName, s.textFont <= 2 ? L"Arial" : L"Times New Roman");
        HFONT f = CreateFontIndirectW(&lf); HGDIOBJ of = SelectObject(dc, f);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, s.col(s.textColor));
        SetTextAlign(dc, UINT((s.hAlign == 1 ? TA_CENTER : s.hAlign == 2 ? TA_RIGHT : TA_LEFT) | (s.vAlign == 0 ? TA_BASELINE : s.vAlign <= 2 ? TA_TOP : TA_BOTTOM)));
        const POINT p = P(r.pts[0], r.pts[1]);
        TextOutW(dc, p.x, p.y, ws.c_str(), int(ws.size()));
        SelectObject(dc, of); DeleteObject(f);
    }

    void marker(const GemRecord& r) {
        const int h = std::max(2, int(L(s.markHeight)) / 2);
        HPEN p = CreatePen(PS_SOLID, 1, s.col(s.markColor)); HGDIOBJ op = SelectObject(dc, p);
        for (std::size_t i = 0; i + 1 < r.pts.size(); i += 2) {
            const POINT c = P(r.pts[i], r.pts[i + 1]);
            auto line = [&](int x1, int y1, int x2, int y2) { MoveToEx(dc, c.x + x1, c.y + y1, nullptr); LineTo(dc, c.x + x2, c.y + y2); };
            switch (s.markType) {
            case 2: line(-h, 0, h + 1, 0); line(0, -h, 0, h + 1); break;
            case 3: line(-h, 0, h + 1, 0); line(0, -h, 0, h + 1); line(-h, -h, h + 1, h + 1); line(-h, h, h + 1, -h - 1); break;
            case 4: { HGDIOBJ ob = SelectObject(dc, GetStockObject(NULL_BRUSH)); Rectangle(dc, c.x - h, c.y - h, c.x + h + 1, c.y + h + 1); SelectObject(dc, ob); break; }
            case 5: line(-h, -h, h + 1, h + 1); line(-h, h, h + 1, -h - 1); break;
            case 6: { POINT d[5] = {{c.x, c.y - h}, {c.x + h, c.y}, {c.x, c.y + h}, {c.x - h, c.y}, {c.x, c.y - h}}; Polyline(dc, d, 5); break; }
            default: SetPixel(dc, c.x, c.y, s.col(s.markColor)); break;
            }
        }
        SelectObject(dc, op); DeleteObject(p);
    }

    void gdp(const GemRecord& r) {
        auto pt = [&](std::size_t i) { return P(r.pts[i * 2], r.pts[i * 2 + 1]); };
        const std::size_t np = r.pts.size() / 2;
        auto ang = [&](std::size_t i) { return i < r.ints.size() ? int(r.ints[i]) : 0; };
        switch (r.sub) {
        case 1: if (np >= 2) { const POINT a = pt(0), b = pt(1); filled([&] { Rectangle(dc, std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x) + 1, std::max(a.y, b.y) + 1); }); } break;
        case 2: case 3: case 4: case 5: case 6: case 7: {
            if (np < 1) break;
            const POINT c = pt(0);
            int rx = 0, ry = 0;
            if (r.sub == 2 || r.sub == 3) { rx = ry = np >= 4 ? int(L(r.pts[6])) : 0; }
            else if (r.sub == 4) { rx = ry = np >= 3 ? int(L(r.pts[4])) : 0; }
            else { rx = np >= 2 ? int(L(r.pts[2])) : 0; ry = np >= 2 ? int(L(r.pts[3])) : 0; }
            if (m.coords == 0) ry = rx = std::max(rx, ry);
            const bool full = r.sub == 4 || r.sub == 5;
            LONG sx, sy, ex, ey;
            arcPoint(c.x, c.y, std::max(rx, 1), std::max(ry, 1), ang(0), sx, sy); arcPoint(c.x, c.y, std::max(rx, 1), std::max(ry, 1), ang(1), ex, ey);
            const bool pie = r.sub == 3 || r.sub == 7;
            if (full) filled([&] { Ellipse(dc, c.x - rx, c.y - ry, c.x + rx + 1, c.y + ry + 1); });
            else if (pie) filled([&] { Pie(dc, c.x - rx, c.y - ry, c.x + rx + 1, c.y + ry + 1, sx, sy, ex, ey); });
            else stroked([&] { Arc(dc, c.x - rx, c.y - ry, c.x + rx + 1, c.y + ry + 1, sx, sy, ex, ey); });
            break; }
        case 8: case 9:
            if (np >= 2) {
                const POINT a = pt(0), b = pt(1);
                const int w = std::abs(b.x - a.x), h = std::abs(b.y - a.y), rr = std::max(2, std::min(w, h) / 4);
                if (r.sub == 9) filled([&] { RoundRect(dc, std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x) + 1, std::max(a.y, b.y) + 1, rr, rr); });
                else stroked([&] { RoundRect(dc, std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x) + 1, std::max(a.y, b.y) + 1, rr, rr); });
            }
            break;
        case 10: text(r); break;
        default: break;
        }
    }

    void play(const GemRecord& r) {
        auto I = [&](std::size_t i) { return i < r.ints.size() ? int(r.ints[i]) : 0; };
        switch (r.op) {
        case 6: if (r.pts.size() >= 4) { std::vector<POINT> v; for (std::size_t i = 0; i + 1 < r.pts.size(); i += 2) v.push_back(P(r.pts[i], r.pts[i + 1])); stroked([&] { Polyline(dc, v.data(), int(v.size())); }); } break;
        case 7: marker(r); break;
        case 8: text(r); break;
        case 9: if (r.pts.size() >= 6) { std::vector<POINT> v; for (std::size_t i = 0; i + 1 < r.pts.size(); i += 2) v.push_back(P(r.pts[i], r.pts[i + 1])); filled([&] { Polygon(dc, v.data(), int(v.size())); }); } break;
        case 11: gdp(r); break;
        case 114: if (r.pts.size() >= 4) { const POINT a = P(r.pts[0], r.pts[1]), b = P(r.pts[2], r.pts[3]); HBRUSH br = brush(); HGDIOBJ ob = SelectObject(dc, br), op = SelectObject(dc, GetStockObject(NULL_PEN));
                Rectangle(dc, std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x) + 2, std::max(a.y, b.y) + 2); SelectObject(dc, ob); SelectObject(dc, op); if (s.fillInterior != 0) DeleteObject(br); } break;
        case 12: if (r.pts.size() >= 2) s.textHeight = std::max(1, int(r.pts[1])); break;
        case 107: if (!r.ints.empty()) s.textHeight = std::max(1, I(0) * 4 / 3); break;
        case 13: s.textRot = I(0); break;
        case 14: if (r.ints.size() >= 4 && r.ints[0] >= 0 && r.ints[0] < 256) { auto c = [&](int v) { return std::clamp(v, 0, 1000) * 255 / 1000; }; s.pal[r.ints[0]] = RGB(c(r.ints[1]), c(r.ints[2]), c(r.ints[3])); } break;
        case 15: s.lineType = I(0); break;
        case 16: if (!r.pts.empty()) s.lineWidth = std::max(1, int(L(r.pts[0]))); break;
        case 17: s.lineColor = I(0); break;
        case 18: s.markType = I(0); break;
        case 19: if (r.pts.size() >= 2) s.markHeight = std::max(2, int(r.pts[1])); break;
        case 20: s.markColor = I(0); break;
        case 21: s.textFont = I(0); break;
        case 22: s.textColor = I(0); break;
        case 23: s.fillInterior = I(0); break;
        case 24: s.fillStyle = I(0); break;
        case 25: s.fillColor = I(0); break;
        case 39: s.hAlign = I(0); s.vAlign = I(1); break;
        case 104: s.perimeter = I(0); break;
        case 106: s.textEffects = I(0); break;
        case 129:
            if (I(0) && r.pts.size() >= 4) { const POINT a = P(r.pts[0], r.pts[1]), b = P(r.pts[2], r.pts[3]); IntersectClipRect(dc, std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x) + 1, std::max(a.y, b.y) + 1); s.clip = true; }
            else { SelectClipRgn(dc, nullptr); s.clip = false; }
            break;
        default: break;
        }
    }
};

}  // namespace

bool renderGemMeta(const GemMeta& m, RgbImage& raster, void** emfOut) {
    // size: header extents, widened by every drawn point
    int x0 = INT_MAX, y0 = INT_MAX, x1 = INT_MIN, y1 = INT_MIN;
    auto grow = [&](int x, int y) { x0 = std::min(x0, x); y0 = std::min(y0, y); x1 = std::max(x1, x); y1 = std::max(y1, y); };
    if (m.coords != 0) {
        for (const auto& r : m.recs) {
            if (r.op == 5 || r.op == 129 || r.op == 12 || r.op == 16 || r.op == 19) continue;
            if (r.op == 11 && (r.sub == 2 || r.sub == 3 || r.sub == 4 || r.sub == 5 || r.sub == 6 || r.sub == 7) && r.pts.size() >= 2) {   // circles and arcs: centre +- radius
                const int rx = r.sub <= 3 ? (r.pts.size() >= 8 ? r.pts[6] : 0) : r.sub == 4 ? (r.pts.size() >= 6 ? r.pts[4] : 0) : (r.pts.size() >= 4 ? r.pts[2] : 0);
                const int ry = r.sub <= 4 ? rx : (r.pts.size() >= 4 ? r.pts[3] : 0);
                grow(r.pts[0] - rx, r.pts[1] - ry); grow(r.pts[0] + rx, r.pts[1] + ry); continue;
            }
            for (std::size_t i = 0; i + 1 < r.pts.size(); i += 2) grow(r.pts[i], r.pts[i + 1]);
            if (r.op == 8 && r.pts.size() >= 2) grow(r.pts[0] + int(r.ints.size()) * 8, r.pts[1] + 4);
        }
        if (x1 < x0) { if (m.xmax > m.xmin && m.ymax > m.ymin) { grow(m.xmin, m.ymin); grow(m.xmax, m.ymax); } else return false; }   // the drawn points decide; the header extents only when nothing was measured
    }
    Player* dummy = nullptr; (void)dummy;
    int W, H, ox = 0, oy = 0;
    double nw = 1, nh = 1;
    if (m.coords == 0) {
        nw = m.xpage > 0 ? m.xpage * 96.0 / 254.0 : 800; nh = m.ypage > 0 ? m.ypage * 96.0 / 254.0 : 800;
        W = int(nw); H = int(nh);
    } else {
        ox = x0 - 4; oy = y0 - 4; W = x1 - x0 + 9; H = y1 - y0 + 9;
    }
    if (W < 1 || H < 1 || W > 16000 || H > 16000) return false;

    HDC ref = GetDC(nullptr);
    const double ppmmX = double(GetDeviceCaps(ref, HORZRES)) / std::max(1, GetDeviceCaps(ref, HORZSIZE));
    const double ppmmY = double(GetDeviceCaps(ref, VERTRES)) / std::max(1, GetDeviceCaps(ref, VERTSIZE));
    RECT frame{0, 0, LONG(W * 100.0 / ppmmX), LONG(H * 100.0 / ppmmY)};
    HDC edc = CreateEnhMetaFileW(ref, nullptr, &frame, L"WST\0GEM metafile\0");
    ReleaseDC(nullptr, ref);
    if (!edc) return false;
    {
        Player pl(m, edc); pl.ox = ox; pl.oy = oy; pl.W = W; pl.H = H; pl.ndcW = nw; pl.ndcH = nh;
        SetMapMode(edc, MM_TEXT);
        for (const auto& r : m.recs) pl.play(r);
    }
    HENHMETAFILE emf = CloseEnhMetaFile(edc);
    if (!emf) return false;

    // raster
    const double sc = std::max(W, H) > 3000 ? 3000.0 / std::max(W, H) : double(std::clamp(1200 / std::max(W, 1), 1, 4));   // 1x..4x, or shrunk so the longest side is 3000
    const int pw = std::max(1, int(W * sc)), ph = std::max(1, int(H * sc));
    BITMAPINFO bi{}; bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); bi.bmiHeader.biWidth = pw; bi.bmiHeader.biHeight = -ph; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HDC mdc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = mdc ? CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    bool ok = false;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mdc, bmp);
        std::memset(bits, 0xFF, std::size_t(pw) * std::size_t(ph) * 4);
        RECT rc{0, 0, pw, ph};
        PlayEnhMetaFile(mdc, emf, &rc);
        GdiFlush();
        SelectObject(mdc, old);
        const std::uint8_t* sp = static_cast<const std::uint8_t*>(bits);
        raster.w = pw; raster.h = ph; raster.rgb.resize(std::size_t(pw) * std::size_t(ph) * 3);
        for (std::size_t i = 0, n = std::size_t(pw) * std::size_t(ph); i < n; ++i) { raster.rgb[i * 3] = sp[i * 4 + 2]; raster.rgb[i * 3 + 1] = sp[i * 4 + 1]; raster.rgb[i * 3 + 2] = sp[i * 4]; }
        ok = true;
    }
    if (bmp) DeleteObject(bmp);
    if (mdc) DeleteDC(mdc);
    if (emfOut && ok) *emfOut = emf; else DeleteEnhMetaFile(emf);
    return ok;
}

}  // namespace wst
