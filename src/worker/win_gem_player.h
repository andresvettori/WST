// Plays a GEM VDI metafile (SCRAP.GEM) through GDI: a vector Windows enhanced metafile plus a raster of it.
#pragma once
#include "gem_img.h"
#include "gem_meta.h"

namespace wst {

// raster: the drawing as pixels (at 1x..4x the metafile units). emf: a HENHMETAFILE the caller owns (null when not wanted).
// false when nothing could be drawn.
bool renderGemMeta(const GemMeta& m, RgbImage& raster, void** emf);

}  // namespace wst
