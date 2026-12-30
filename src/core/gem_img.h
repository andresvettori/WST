// GEM Bit Image (IMG) and its colour extension (XIMG): the clipboard format SCRAP.IMG. Pure data conversion, no OS calls.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace wst {

struct RgbImage {
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgb;   // w*h*3, top row first
    bool empty() const { return w <= 0 || h <= 0 || rgb.size() != std::size_t(w) * std::size_t(h) * 3; }
};

// Decodes IMG / XIMG (1..8 planes; XIMG RGB palette, else black/white or the standard 16-pen VDI palette). false + err when unreadable.
bool decodeGemImg(const std::uint8_t* data, std::size_t size, RgbImage& out, std::string* err = nullptr);

// Encodes a classic 1-plane IMG (black = 1), dithering the picture (Floyd-Steinberg) after shrinking it to fit maxW x maxH.
std::vector<std::uint8_t> encodeGemImgMono(const RgbImage& in, int maxW = 1280, int maxH = 960);

// Box-filter shrink so the picture fits within maxW x maxH (never enlarges).
RgbImage fitWithin(const RgbImage& in, int maxW, int maxH);

}  // namespace wst
