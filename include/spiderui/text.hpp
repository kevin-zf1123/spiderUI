#pragma once
#include "ui.hpp"

namespace spiderui {
// A single UTF-8 line with the requested pixel em size and optional font
// family, on transparent black. Use the alpha channel as glyph coverage.
// The platform's text shaper provides a fallback for unavailable faces.
Picture rasterize_text(std::string_view utf8, float pixel_size, std::string_view family = {});
} // namespace spiderui
