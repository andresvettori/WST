// GEM VDI metafile (.GEM, the clipboard format SCRAP.GEM): header + a list of recorded VDI calls. Words are 16 bit little-endian (Intel GEM).
// Format reference: https://www.seasip.info/Gem/ff_gem.html (header, record layout, metafile sub-opcodes).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace wst {

struct GemRecord {
    int op = 0, sub = 0;                 // VDI opcode and sub-opcode (GDP / escape id)
    std::vector<std::int16_t> pts;       // x,y pairs flattened
    std::vector<std::int16_t> ints;
};

struct GemMeta {
    int version = 0, coords = 0;         // coords: 0 = normalised device (0..32767, origin bottom left), 2 = raster (origin top left)
    int xmin = 0, ymin = 0, xmax = 0, ymax = 0, xpage = 0, ypage = 0;   // extents; page size in 0.1 mm
    int xminc = 0, yminc = 0, xmaxc = 0, ymaxc = 0, flags = 0;
    std::vector<GemRecord> recs;
};

// false + err when it is not a metafile. A cut file keeps the records that arrived.
bool parseGemMeta(const std::uint8_t* data, std::size_t size, GemMeta& out, std::string* err = nullptr);

// Name of the .IMG a bitmap-wrapper metafile (escape 23, as GEM Paint writes) points to; empty when there is none.
std::string gemMetaBitmapName(const GemMeta& m);

// True when the metafile draws something itself (lines, areas, text, arcs...), not only a wrapper around an IMG.
bool gemMetaHasDrawing(const GemMeta& m);

}  // namespace wst
