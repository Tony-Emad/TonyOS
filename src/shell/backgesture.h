#pragma once
// Android-style back gesture: swipe in from the left or right screen edge.
// An arrow bubble follows the finger; releasing far enough goes back.
// Two thin strips on lv_layer_top catch the swipe, so they are only shown when
// "back" means something (see os::back_gesture_refresh()).

namespace backgesture {

void rebuild();  // (re)create with current theme colors
void set_enabled(bool on);

} // namespace backgesture
