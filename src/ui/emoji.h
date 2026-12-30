#pragma once
// Color emoji in labels. The text fonts have none, so emoji are drawn as
// small pictures (Twemoji, CC-BY 4.0): each one is downloaded the first time
// it shows, decoded to ARGB8888 at the font's size and kept in RAM. Until it
// arrives the emoji takes its place in the line as a see-through square.
#include "lvgl.h"

namespace emoji {

// `base` with emoji after its own letters (one copy per font, kept for good)
const lv_font_t* font(const lv_font_t* base);

} // namespace emoji
