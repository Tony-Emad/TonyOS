#pragma once
// Full-screen PIN keypad on lv_layer_top (unlock, set / change PIN), or the
// same page with a 3 x 3 dot grid to draw a pattern on.

#include "lvgl.h"

#include <functional>
#include <string>

namespace pinpad {

constexpr int MIN_DIGITS = 4;
constexpr int MAX_DIGITS = 6;
constexpr int MIN_PATTERN = 4;  // dots in a pattern (up to all 9)

// `done` gets the digits when OK is pressed. Return "" to accept (the pad
// slides up and away, showing whatever `done` put on screen under it), or a
// message to clear the entry and show it. Back / Cancel closes
// the pad without calling `done`. Opening a pad replaces the one on screen.
// `length` > 0: the pad continues by itself once that many digits are typed
// (unlock, current PIN, confirm PIN); 0: the user presses OK (a new PIN).
// `pattern`: a dot grid instead of the keys. `done` gets the dots in the order
// they were joined, as digits "1".."9" (1 = top left, 9 = bottom right), when
// the finger lifts; `length` is not used.
void open(const char* title, std::function<std::string(const std::string&)> done,
          std::function<void()> cancel = nullptr, int length = 0, bool pattern = false);
// The same pad as its own screen (unlock: lock -> PIN -> home are picture
// slides). The caller loads it; it is deleted with the screen.
lv_obj_t* create_screen(const char* title, std::function<std::string(const std::string&)> done,
                        std::function<void()> cancel = nullptr, int length = 0, bool pattern = false);
void close(bool animate = false);
bool is_open();  // a pad covers the screen (screen changes under it need no animation)

} // namespace pinpad
