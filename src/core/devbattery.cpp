#include "core/devbattery.h"
#include "core/events.h"
#include "core/logs.h"
#include "core/notify.h"
#include "fonts/fonts.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <cstdlib>
#include <string>

namespace {

constexpr uint32_t POLL_MS = 3000;
// A 1S cell reads 3.0..4.2 V (a bit more while the charger pushes). Outside
// this range it is a pin pulled to 0 V by the divider or a floating pin.
constexpr int MIN_MV = 2800, MAX_MV = 4500;
constexpr int MAX_JUMP_MV = 250;  // a real cell doesn't jump this much in 3 s; noise does
constexpr int CONFIRM = 3;        // readings in a row before "present" flips
constexpr int LOW_PCT = 15, REARM_PCT = 20;
// TP4056 CHRG is low only while charging: once the cell is full it lets go,
// which looks the same as "unplugged". After charging, a cell still above
// FULL_MV counts as on the charger; the TP4056 starts charging again at
// ~4.05 V, so falling below HOLD_RELEASE_MV without that means it was unplugged.
constexpr int FULL_MV = 4100, HOLD_RELEASE_MV = 4030;
// The cell sags under load (backlight, CPU at full speed, Wi-Fi) and the
// percent table is for a resting cell. Rough value for this board; tune it
// by comparing the reading just before and a few seconds after screen off.
constexpr int LOAD_SAG_MV = 80;

bool is_present = false;
int streak = 0;     // readings in a row that disagree with is_present
int last_raw = 0;
float smooth = 0;   // smoothed mV
int pct = 0;
int chg = -1;
bool low_warned = false;
bool full_hold = false;  // charge finished, still on the charger
bool heavy_load = true;  // screen on (set by the shell)

// Resting voltage -> charge for a typical Li-ion / LiPo cell
int to_percent(int mv) {
    static const int V[] = {3300, 3500, 3600, 3700, 3750, 3800, 3850, 3900, 4000, 4100, 4200};
    static const int P[] = {0, 5, 10, 20, 30, 40, 50, 60, 75, 90, 100};
    if (mv <= V[0]) return 0;
    for (int i = 1; i < 11; i++)
        if (mv <= V[i]) return P[i - 1] + (mv - V[i - 1]) * (P[i] - P[i - 1]) / (V[i] - V[i - 1]);
    return 100;
}

// On the charger the voltage is lifted, not sagging: no compensation there
int resting_mv(int mv) { return heavy_load && chg != 1 ? mv + LOAD_SAG_MV : mv; }

bool looks_like_cell(int mv) {
    bool ok = mv >= MIN_MV && mv <= MAX_MV && (!last_raw || std::abs(mv - last_raw) <= MAX_JUMP_MV);
    last_raw = mv;
    return ok;
}

void poll(lv_timer_t*) {
    hal::BatteryReading r = hal::battery_read();
    bool cell = looks_like_cell(r.mv);
    bool was_present = is_present;
    int old_pct = pct, old_chg = chg;

    streak = cell == is_present ? 0 : streak + 1;
    if (streak >= CONFIRM) {
        is_present = cell;
        streak = 0;
        smooth = r.mv;
        pct = to_percent(resting_mv(r.mv));
        low_warned = false;
        full_hold = false;
        if (is_present) {
            logs::add("power", "battery session started at %d%% (%d mV)", pct, r.mv);
        } else {
            logs::add("power", "battery session ended at %d%%", old_pct);
        }
    }
    if (!is_present) {
        chg = -1;
        if (was_present) events::emit(events::Event::StatusIcons);
        return;
    }
    if (r.charging == 1) full_hold = false;
    else if (r.charging == 0 && old_chg == 1 && smooth >= FULL_MV) full_hold = true;
    else if (full_hold && smooth < HOLD_RELEASE_MV) full_hold = false;
    chg = full_hold ? 1 : r.charging;
    if (chg != old_chg && old_chg != -1)
        logs::add("power", "%s at %d%%", chg == 1 ? "charger connected" : "charger disconnected", pct);
    if (cell && was_present) {
        smooth += (r.mv - smooth) * 0.2f;
        // The charger lifts the voltage and Wi-Fi bursts dip it: keep the number
        // from wobbling. Discharging it only goes down, charging only up, unless
        // the real change is big (charger plugged in / out without the pin).
        int p = to_percent(resting_mv((int)smooth));
        bool charge_now = chg == 1;
        if (chg != old_chg || (charge_now ? p > pct : p < pct) || std::abs(p - pct) >= 5) pct = p;
    }
    if (chg == 1 || pct >= REARM_PCT) low_warned = false;
    if (!low_warned && chg != 1 && pct <= LOW_PCT) {
        low_warned = true;
        notify::post("System", ICON_BATTERY_ANDROID_ALERT, 0xE5484D, "Battery low",
                     std::to_string(pct) + "% left. Connect the charger.");
    }
    if (!was_present || pct != old_pct || chg != old_chg) events::emit(events::Event::StatusIcons);
}

} // namespace

void devbattery::start() {
    static bool started = false;
    if (started) return;
    started = true;
    // Decide right away at boot instead of after ~9 s
    for (int i = 0; i <= CONFIRM; i++) poll(nullptr);
    lv_timer_create(poll, POLL_MS, nullptr);
}

bool devbattery::present() { return is_present; }
int devbattery::percent() { return pct; }
int devbattery::millivolts() { return (int)smooth; }
int devbattery::charging() { return is_present ? chg : -1; }
void devbattery::set_heavy_load(bool on) { heavy_load = on; }

const char* devbattery::icon() {
    if (chg == 1) return ICON_BATTERY_ANDROID_BOLT;
    if (pct <= 5) return ICON_BATTERY_ANDROID_ALERT;
    if (pct >= 95) return ICON_BATTERY_ANDROID_FULL;
    static const char* bars[] = {ICON_BATTERY_ANDROID_0, ICON_BATTERY_ANDROID_1, ICON_BATTERY_ANDROID_2,
                                 ICON_BATTERY_ANDROID_3, ICON_BATTERY_ANDROID_4, ICON_BATTERY_ANDROID_5,
                                 ICON_BATTERY_ANDROID_6};
    return bars[pct * 7 / 95];  // pct < 95 here: 0..6
}
