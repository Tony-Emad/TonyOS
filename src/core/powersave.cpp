#include "core/powersave.h"
#include "core/devbattery.h"
#include "core/logs.h"
#include "core/notify.h"
#include "core/settings.h"
#include "fonts/fonts.h"

#include <algorithm>
#include <string>

namespace {
bool is_active = false;
}

int powersave::mode() {
    int m = settings::get_int(settings::key::saver, DEFAULT_MODE);
    return m < OFF || m > ON ? DEFAULT_MODE : m;
}

void powersave::set_mode(int m) { settings::set_int(settings::key::saver, m); }

// A cell with its reading wire: what it says. Without one (no voltage on
// GPIO 1) the user's "Running on battery" switch decides.
bool powersave::on_battery() {
    if (devbattery::present()) return devbattery::charging() != 1;
    return settings::get_int(settings::key::batt_manual, 0) == 1;
}

bool powersave::battery_manual() { return !devbattery::present() && on_battery(); }

bool powersave::update() {
    bool now = false;
    if (on_battery()) {
        int m = mode(), pct = devbattery::percent();
        // No percent without the reading wire: Auto can't wait for 20%, so it saves from the start
        if (m == ON || (m == AUTO && battery_manual())) now = true;
        // Hysteresis: a cell that recovers a little at rest doesn't flip it back and forth
        else if (m == AUTO) now = pct <= AUTO_ON_PCT || (is_active && pct < AUTO_OFF_PCT);
    }
    if (now == is_active) return false;
    is_active = now;
    logs::add("power", "battery saver %s (%d%%)", now ? "on" : "off", devbattery::percent());
    if (now && mode() == AUTO)
        notify::post("System", ICON_BATTERY_ANDROID_ALERT, 0xE0A43A, "Battery saver on",
                     std::to_string(devbattery::percent()) +
                         "% left. Screen at most " + std::to_string(SAVER_MAX_BRIGHTNESS) +
                         "%, sleeps sooner. Off when you charge.");
    return true;
}

bool powersave::active() { return is_active; }

int powersave::saved_brightness() {
    int value = on_battery() ? settings::battery_brightness() : settings::brightness();
    return std::max(5, std::min(100, value));
}

int powersave::display_brightness() {
    int value = saved_brightness();
    return is_active ? std::min(value, SAVER_MAX_BRIGHTNESS) : value;
}

void powersave::save_brightness(int pct) {
    pct = std::max(5, std::min(100, pct));
    settings::set_int(on_battery() ? settings::key::battery_brightness : settings::key::brightness, pct);
}

int powersave::timeout(int wanted_s) {
    if (!is_active) return wanted_s;
    return wanted_s == 0 ? SAVER_TIMEOUT_S : std::min(wanted_s, SAVER_TIMEOUT_S);
}
