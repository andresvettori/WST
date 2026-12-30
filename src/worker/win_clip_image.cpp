#include "win_clip_image.h"

#include <windows.h>
#include <wincodec.h>

#include <cstring>
#include <vector>

namespace wst {

namespace {

UINT pngFormat() { static const UINT f = RegisterClipboardFormatA("PNG"); return f; }

struct Com {
    bool ok = false;
    Com() { const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); ok = SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};

IWICImagingFactory* factory() {
    static Com com;
    static IWICImagingFactory* f = [] {
        IWICImagingFactory* p = nullptr;
        CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&p));
        return p;
    }();
    return f;
}

template <class T> void release(T*& p) { if (p) { p->Release(); p = nullptr; } }

struct Clip {
    bool open = false;
    Clip() { for (int i = 0; i < 10 && !open; ++i) { open = OpenClipboard(nullptr) != 0; if (!open) Sleep(5); } }
    ~Clip() { if (open) CloseClipboard(); }
};

bool decodePng(const void* data, std::size_t size, RgbImage& out) {
    IWICImagingFactory* f = factory(); if (!f) return false;
    IWICStream* st = nullptr; IWICBitmapDecoder* dec = nullptr; IWICBitmapFrameDecode* fr = nullptr; IWICFormatConverter* cv = nullptr;
    bool ok = false;
    if (SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromMemory(static_cast<WICInProcPointer>(const_cast<void*>(data)), DWORD(size))) &&
        SUCCEEDED(f->CreateDecoderFromStream(st, nullptr, WICDecodeMetadataCacheOnDemand, &dec)) && SUCCEEDED(dec->GetFrame(0, &fr)) &&
        SUCCEEDED(f->CreateFormatConverter(&cv)) &&
        SUCCEEDED(cv->Initialize(fr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
        UINT w = 0, h = 0; cv->GetSize(&w, &h);
        if (w > 0 && h > 0 && std::uint64_t(w) * h <= 64u * 1024u * 1024u) {
            std::vector<std::uint8_t> px(std::size_t(w) * h * 4);
            if (SUCCEEDED(cv->CopyPixels(nullptr, w * 4, UINT(px.size()), px.data()))) {
                out.w = int(w); out.h = int(h); out.rgb.resize(std::size_t(w) * h * 3);
                for (std::size_t i = 0, n = std::size_t(w) * h; i < n; ++i) {   // flatten on white
                    const int a = px[i * 4 + 3];
                    for (int c = 0; c < 3; ++c) out.rgb[i * 3 + std::size_t(c)] = std::uint8_t((px[i * 4 + std::size_t(2 - c)] * a + 255 * (255 - a)) / 255);
                }
                ok = true;
            }
        }
    }
    release(cv); release(fr); release(dec); release(st);
    return ok;
}

// CF_DIB (any bit depth) -> RGB, using GDI to do the format work.
bool decodeDib(const void* mem, RgbImage& out) {
    const BITMAPINFO* bi = static_cast<const BITMAPINFO*>(mem);
    const BITMAPINFOHEADER& h = bi->bmiHeader;
    if (h.biSize < sizeof(BITMAPINFOHEADER) || h.biWidth <= 0 || h.biHeight == 0 || h.biPlanes != 1) return false;
    const int w = h.biWidth, ht = h.biHeight < 0 ? -h.biHeight : h.biHeight;
    if (std::uint64_t(w) * ht > 64u * 1024u * 1024u) return false;
    std::size_t off = h.biSize;
    if (h.biCompression == BI_BITFIELDS && h.biSize == sizeof(BITMAPINFOHEADER)) off += 12;
    const DWORD colors = h.biClrUsed ? h.biClrUsed : (h.biBitCount <= 8 ? (1u << h.biBitCount) : 0);
    off += std::size_t(colors) * 4;
    const void* bits = static_cast<const std::uint8_t*>(mem) + off;

    BITMAPINFO dst{}; dst.bmiHeader.biSize = sizeof(BITMAPINFOHEADER); dst.bmiHeader.biWidth = w; dst.bmiHeader.biHeight = -ht;
    dst.bmiHeader.biPlanes = 1; dst.bmiHeader.biBitCount = 32; dst.bmiHeader.biCompression = BI_RGB;
    void* dbits = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bmp = dc ? CreateDIBSection(dc, &dst, DIB_RGB_COLORS, &dbits, nullptr, 0) : nullptr;
    bool ok = false;
    if (bmp && dbits) {
        HGDIOBJ old = SelectObject(dc, bmp);
        std::memset(dbits, 0xFF, std::size_t(w) * ht * 4);
        const int lines = StretchDIBits(dc, 0, 0, w, ht, 0, 0, w, ht, bits, bi, DIB_RGB_COLORS, SRCCOPY);
        SelectObject(dc, old);
        if (lines != GDI_ERROR && lines != 0) {
            const std::uint8_t* s = static_cast<const std::uint8_t*>(dbits);
            out.w = w; out.h = ht; out.rgb.resize(std::size_t(w) * ht * 3);
            for (std::size_t i = 0, n = std::size_t(w) * ht; i < n; ++i) { out.rgb[i * 3] = s[i * 4 + 2]; out.rgb[i * 3 + 1] = s[i * 4 + 1]; out.rgb[i * 3 + 2] = s[i * 4]; }
            ok = true;
        }
    }
    if (bmp) DeleteObject(bmp);
    if (dc) DeleteDC(dc);
    return ok;
}

HGLOBAL makeDib(const RgbImage& im) {
    const std::size_t stride = (std::size_t(im.w) * 3 + 3) & ~std::size_t(3);
    HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + stride * std::size_t(im.h));
    if (!g) return nullptr;
    auto* p = static_cast<std::uint8_t*>(GlobalLock(g));
    BITMAPINFOHEADER bh{}; bh.biSize = sizeof(bh); bh.biWidth = im.w; bh.biHeight = im.h; bh.biPlanes = 1; bh.biBitCount = 24; bh.biCompression = BI_RGB;
    bh.biSizeImage = DWORD(stride * std::size_t(im.h));
    std::memcpy(p, &bh, sizeof(bh));
    std::uint8_t* d = p + sizeof(bh);
    for (int y = 0; y < im.h; ++y) {                                   // bottom-up, BGR, rows padded to 4 bytes
        std::uint8_t* row = d + std::size_t(im.h - 1 - y) * stride;
        const std::uint8_t* s = &im.rgb[std::size_t(y) * std::size_t(im.w) * 3];
        for (int x = 0; x < im.w; ++x) { row[x * 3] = s[x * 3 + 2]; row[x * 3 + 1] = s[x * 3 + 1]; row[x * 3 + 2] = s[x * 3]; }
        std::memset(row + std::size_t(im.w) * 3, 0, stride - std::size_t(im.w) * 3);
    }
    GlobalUnlock(g);
    return g;
}

HGLOBAL makePng(const RgbImage& im) {
    IWICImagingFactory* f = factory(); if (!f) return nullptr;
    IStream* stream = nullptr; IWICBitmapEncoder* enc = nullptr; IWICBitmapFrameEncode* fr = nullptr; IPropertyBag2* props = nullptr;
    HGLOBAL result = nullptr;
    std::vector<std::uint8_t> bgr(std::size_t(im.w) * std::size_t(im.h) * 3);
    for (std::size_t i = 0, n = std::size_t(im.w) * std::size_t(im.h); i < n; ++i) { bgr[i * 3] = im.rgb[i * 3 + 2]; bgr[i * 3 + 1] = im.rgb[i * 3 + 1]; bgr[i * 3 + 2] = im.rgb[i * 3]; }
    if (SUCCEEDED(CreateStreamOnHGlobal(nullptr, FALSE, &stream)) && SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
        SUCCEEDED(enc->Initialize(stream, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, &props)) && SUCCEEDED(fr->Initialize(props)) &&
        SUCCEEDED(fr->SetSize(UINT(im.w), UINT(im.h)))) {
        WICPixelFormatGUID fmt = GUID_WICPixelFormat24bppBGR;
        fr->SetPixelFormat(&fmt);
        if (SUCCEEDED(fr->WritePixels(UINT(im.h), UINT(im.w) * 3, UINT(bgr.size()), bgr.data())) && SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit()))
            GetHGlobalFromStream(stream, &result);
    }
    release(props); release(fr); release(enc);
    if (stream) { if (!result) { HGLOBAL g = nullptr; if (SUCCEEDED(GetHGlobalFromStream(stream, &g)) && g) GlobalFree(g); } stream->Release(); }
    return result;
}

}  // namespace

unsigned long clipboardSequence() { return GetClipboardSequenceNumber(); }

bool clipboardHasImage() { return IsClipboardFormatAvailable(pngFormat()) || IsClipboardFormatAvailable(CF_DIB); }

bool getClipboardImage(RgbImage& out) {
    Clip c; if (!c.open) return false;
    if (HANDLE h = GetClipboardData(pngFormat())) {
        if (const void* p = GlobalLock(h)) { const bool ok = decodePng(p, GlobalSize(h), out); GlobalUnlock(h); if (ok) return true; }
    }
    if (HANDLE h = GetClipboardData(CF_DIB)) {
        if (const void* p = GlobalLock(h)) { const bool ok = decodeDib(p, out); GlobalUnlock(h); return ok; }
    }
    return false;
}

bool setClipboardContent(const std::string& utf8Text, const RgbImage* image, void* emf) {
    Clip c; if (!c.open) { if (emf) DeleteEnhMetaFile(static_cast<HENHMETAFILE>(emf)); return false; }
    EmptyClipboard();
    bool any = false;
    if (!utf8Text.empty()) {
        const int n = MultiByteToWideChar(CP_UTF8, 0, utf8Text.c_str(), -1, nullptr, 0);
        if (n > 0) {
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, std::size_t(n) * sizeof(wchar_t))) {
                MultiByteToWideChar(CP_UTF8, 0, utf8Text.c_str(), -1, static_cast<wchar_t*>(GlobalLock(g)), n); GlobalUnlock(g);
                if (SetClipboardData(CF_UNICODETEXT, g)) any = true; else GlobalFree(g);
            }
        }
    }
    if (emf) { if (SetClipboardData(CF_ENHMETAFILE, static_cast<HENHMETAFILE>(emf))) any = true; else DeleteEnhMetaFile(static_cast<HENHMETAFILE>(emf)); }
    if (image && !image->empty()) {
        if (HGLOBAL g = makeDib(*image)) { if (SetClipboardData(CF_DIB, g)) any = true; else GlobalFree(g); }
        if (HGLOBAL g = makePng(*image)) { if (!SetClipboardData(pngFormat(), g)) GlobalFree(g); }
    }
    return any;
}

}  // namespace wst
