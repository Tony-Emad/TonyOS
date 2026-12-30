#pragma once
// Top bar (time, notification icons, Wi-Fi, Bluetooth, DND). Lives on
// lv_layer_top so it stays visible across screen changes. Drag it down to
// open the notification shade. Icons follow events::Event::StatusIcons.

namespace statusbar {

void rebuild();               // (re)create with current theme colors
void set_visible(bool visible);
void set_clock_visible(bool visible);  // hidden on the lock screen (big clock there)
void set_on_wallpaper(bool on);        // white over the wallpaper (home, lock), theme text colors on pages

} // namespace statusbar
