// Images on the Windows clipboard: read PNG (registered format "PNG") or CF_DIB; write CF_DIB plus "PNG" (and optionally text).
#pragma once
#include "gem_img.h"
#include <string>

namespace wst {

unsigned long clipboardSequence();                 // changes whenever any program changes the clipboard
bool clipboardHasImage();                          // PNG or a bitmap is on the clipboard
bool getClipboardImage(RgbImage& out);             // transparency is flattened onto white
// Replaces the clipboard with text (UTF-8, may be empty) and/or a picture (may be null), in one go.
bool setClipboardContent(const std::string& utf8Text, const RgbImage* image);

}  // namespace wst
