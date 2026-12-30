#pragma once
// Screen flow and navigation: boot -> lock -> home -> pages (apps, sub-pages).

#include "lvgl.h"

#include <functional>
#include <string>

namespace os {

using Builder = std::function<void(lv_obj_t* content)>;

void start();    // also used as "restart"
void show_lock(lv_screen_load_anim_t anim = LV_SCR_LOAD_ANIM_FADE_IN);
void show_home(lv_screen_load_anim_t anim = LV_SCR_LOAD_ANIM_MOVE_TOP);

void push(const char* title, Builder build);  // open an app or a sub-page
// A picture before the page's title in its header (an app's logo). `content`
// is what the page's Builder got; `size` in px.
void title_icon(lv_obj_t* content, const void* src, int size);
void back();
// Finger-driven slides. back_drag_begin(): swipe in from the left edge on a
// page (the page below comes back). unlock_drag_begin(): swipe left on the lock
// screen (the PIN screen or home comes in from the right). False when there is
// nothing to drag to. Then drag_move() with the finger's distance and
// drag_end(go): finish the slide, or spring back.
bool back_drag_begin();
bool unlock_drag_begin();
void drag_move(int progress);  // px, 0..screen width
void drag_end(bool go);
bool is_open(const char* title);  // a page with this title is in the page stack (app running)
void close(const char* title);    // drop that page and the ones above it (force stop)
void back_to(const char* title);  // drop the pages above that one (it stays)
void refresh();      // rebuild the current screen
void apply_theme();  // after changing dark mode / accent
void show_perf(bool on);  // FPS / CPU overlay (Developer options)
// Free RAM is below the warning level now (checked every 2 s): the status bar
// shows a memory icon and "Memory is low" was posted (StatusIcons on change)
extern bool memory_low;
void wake();              // turn the screen back on (alarms, timers)
void sleep_now();         // lock and turn the screen off (double-tap to lock)
void set_brightness(int pct);   // live brightness; UI saves the active power-source value on release
std::string top_title();  // the open page's title, "" on home / lock
void power_settings_changed();  // after changing the Battery saver setting
void back_gesture_refresh();  // after anything that changes whether "back" is possible
// Leaving the lock screen asks for the PIN (if one is set) before `then` runs
void unlock(std::function<void()> then);

} // namespace os
