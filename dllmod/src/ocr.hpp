// Windows' built-in OCR (Windows.Media.Ocr), the same engine the companion app
// uses, so nothing is downloaded. MSVC builds only (C++/WinRT); other builds
// report that OCR is unavailable.
#pragma once

#include <string>
#include <vector>

#include "app.hpp"
#include "jump.hpp"

namespace qs {

// Call on the thread that will read, before the first ocr_words. false = no
// OCR here; `error` says why in words the user can act on.
bool ocr_thread_begin(std::string& error);
void ocr_thread_end();

// Words inside box = {x0, y0, x1, y1} of the frame (nullptr = all of it), in
// frame coordinates. Throws std::runtime_error on failure.
// zoom > 1 enlarges a small box first (helps with short words).
std::vector<jump::Word> ocr_words(const Frame& frame, const int* box, double zoom = 1.0);

}  // namespace qs
