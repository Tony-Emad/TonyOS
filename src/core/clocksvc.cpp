#include "core/clocksvc.h"
#include "core/settings.h"
#include "hal/hal.h"
#include "lvgl.h"

#include <cstdio>
#include <ctime>

namespace {

constexpr const char* KEY_ALARMS = "alarms";  // "07:00:1,08:30:0"
constexpr int SNOOZE_MIN = 5;

std::vector<clocksvc::Alarm> alarm_list;
long snooze_at = 0;  // time() when a snoozed alarm rings again, 0 = none

clocksvc::RingView view;

void ring(const std::string& time, const char* sub) {
    if (view.ring) view.ring(time, sub);
}

// ---------- Checks (every second) ----------

void tick(lv_timer_t*) {
    static int last_minute = -1;
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);

    int minute = t.tm_hour * 60 + t.tm_min;
    if (minute != last_minute && last_minute != -1) {
        for (const auto& a : alarm_list) {
            if (a.on && a.hour == t.tm_hour && a.minute == t.tm_min) {
                ring(clocksvc::format(a.hour, a.minute), "Every day");
                break;
            }
        }
    }
    last_minute = minute;

    if (snooze_at && now >= snooze_at) {
        snooze_at = 0;
        ring(clocksvc::format(t.tm_hour, t.tm_min), "Snoozed alarm");
    }
}

void load_alarms() {
    alarm_list.clear();
    std::string s = settings::get(KEY_ALARMS, "");
    int h, m, on, n = 0;
    const char* c = s.c_str();
    while (sscanf(c, "%d:%d:%d%n", &h, &m, &on, &n) == 3) {
        alarm_list.push_back({h, m, on != 0});
        c += n;
        if (*c != ',') break;
        c++;
    }
}

} // namespace

void clocksvc::set_view(RingView v) { view = std::move(v); }

void clocksvc::stop_ringing() {
    if (view.close) view.close();
}

void clocksvc::snooze() {
    snooze_at = (long)::time(nullptr) + SNOOZE_MIN * 60;
    stop_ringing();
}

void clocksvc::start() {
    static bool started = false;
    if (started) return;
    started = true;
    load_alarms();
    lv_timer_create(tick, 1000, nullptr);
}

std::vector<clocksvc::Alarm>& clocksvc::alarms() { return alarm_list; }

void clocksvc::save_alarms() {
    std::string s;
    for (const auto& a : alarm_list) {
        char buf[16];
        lv_snprintf(buf, sizeof(buf), "%s%02d:%02d:%d", s.empty() ? "" : ",", a.hour, a.minute, a.on);
        s += buf;
    }
    settings::set(KEY_ALARMS, s);
}

std::string clocksvc::format(int hour, int minute) {
    char buf[16];
    if (settings::h24()) lv_snprintf(buf, sizeof(buf), "%02d:%02d", hour, minute);
    else lv_snprintf(buf, sizeof(buf), "%d:%02d %s", hour % 12 ? hour % 12 : 12, minute, hour < 12 ? "AM" : "PM");
    return buf;
}
