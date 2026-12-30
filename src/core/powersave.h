#pragma once
// Battery saver. Decides when the OS should save power on the board's own
// cell (core/devbattery): Off, Auto (on at 20% or less, off at 25% or when
// charging) or On (whenever running from the cell). The default is On so a
// new device does not spend a full battery session with the display awake.
// While active the screen is dimmer and sleeps sooner, and the board lowers Wi-Fi transmit power
// (smaller current peaks: a small cell sags less, so no brownout resets).
// Animations and frame rate are never reduced. Without a cell (USB power) it
// is never active. UI thread only.

namespace powersave {

enum Mode { OFF = 0, AUTO = 1, ON = 2 };
constexpr Mode DEFAULT_MODE = ON;
constexpr int AUTO_ON_PCT = 20;
constexpr int AUTO_OFF_PCT = 25;
constexpr int SAVER_TIMEOUT_S = 30;     // screen timeout while active (shorter settings stay)
constexpr int SAVER_MAX_BRIGHTNESS = 50; // backlight cap while active (lower settings stay)

int mode();  // settings::key::saver, default ON
void set_mode(int m);

// Re-reads the battery and the setting. True when active() changed (posts
// "Battery saver on" when Auto turned it on).
bool update();
bool active();
bool on_battery();  // a cell is connected and not charging, or the manual switch (no reading wire)
bool battery_manual();  // on battery by the manual switch: no percent known

int display_brightness();  // what the backlight gets: the power source's saved level, capped while active
int saved_brightness();    // the saved USB or battery level for the current power source (sliders)
void save_brightness(int pct); // persists a user change to the active power-source setting
int timeout(int wanted_s);   // screen timeout in seconds (0 = never)

} // namespace powersave
