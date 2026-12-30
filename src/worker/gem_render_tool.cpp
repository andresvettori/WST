// Developer tool: renders a .GEM metafile to a PNG (checks the GDI player without a guest).  gem_render in.gem out.png
#include "win_gem_player.h"
#include "png_writer.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: wst_gem_render in.gem out.png\n"); return 2; }
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<char> raw((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    wst::GemMeta m; std::string err;
    if (!wst::parseGemMeta(reinterpret_cast<const std::uint8_t*>(raw.data()), raw.size(), m, &err)) { std::fprintf(stderr, "parse: %s\n", err.c_str()); return 1; }
    std::fprintf(stderr, "%zu records, coords %d, extents %d,%d..%d,%d, drawing=%d bitmap='%s'\n", m.recs.size(), m.coords, m.xmin, m.ymin, m.xmax, m.ymax, wst::gemMetaHasDrawing(m), wst::gemMetaBitmapName(m).c_str());
    wst::RgbImage im; void* emf = nullptr;
    if (!wst::renderGemMeta(m, im, &emf)) { std::fprintf(stderr, "render failed\n"); return 1; }
    std::fprintf(stderr, "rendered %dx%d\n", im.w, im.h);
    std::vector<std::uint32_t> px(std::size_t(im.w) * std::size_t(im.h));
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = 0xFF000000u | (std::uint32_t(im.rgb[i * 3]) << 16) | (std::uint32_t(im.rgb[i * 3 + 1]) << 8) | im.rgb[i * 3 + 2];
    return wst::writePng(argv[2], px.data(), unsigned(im.w), unsigned(im.h), unsigned(im.w)) ? 0 : 1;
}
