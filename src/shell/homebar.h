#pragma once
// iPhone-style home bar: a short line at the bottom center. Swiping it up goes
// to the home screen (from an app, the app drawer or the lock screen). Lives on
// lv_layer_top; shown only where "home" means something (os::back_gesture_refresh()).

namespace homebar {

void rebuild();  // (re)create with current theme colors
void set_enabled(bool on);

} // namespace homebar
