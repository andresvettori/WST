// Atari-style "Fuji" logo rendered at runtime into an HICON (supersampled, alpha), so no binary asset is needed.
#pragma once
#include <windows.h>
#include <cmath>
#include <vector>
#include "fuji_logo.h"

namespace wst {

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
