#include "core/timeutil.h"
#include "core/settings.h"
#include "hal/hal.h"

#include <cstdlib>
#include <ctime>

namespace {

const timeutil::Zone zones[] = {
    {"Pacific/Honolulu", "Honolulu", "GMT-10", "HST10"},
    {"America/Los_Angeles", "Los Angeles", "GMT-8", "PST8PDT,M3.2.0,M11.1.0"},
    {"America/Denver", "Denver", "GMT-7", "MST7MDT,M3.2.0,M11.1.0"},
    {"America/Chicago", "Chicago", "GMT-6", "CST6CDT,M3.2.0,M11.1.0"},
    {"America/New_York", "New York", "GMT-5", "EST5EDT,M3.2.0,M11.1.0"},
    {"America/Sao_Paulo", "São Paulo", "GMT-3", "<-03>3"},
    {"UTC", "UTC", "GMT+0", "UTC0"},
    {"Europe/London", "London", "GMT+0", "GMT0BST,M3.5.0/1,M10.5.0"},
    {"Africa/Lagos", "Lagos", "GMT+1", "WAT-1"},
    {"Europe/Paris", "Paris, Berlin, Rome", "GMT+1", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {"Africa/Cairo", "Cairo", "GMT+2", "EET-2EEST,M4.5.5/0,M10.5.4/24"},
    {"Africa/Johannesburg", "Johannesburg", "GMT+2", "SAST-2"},
    {"Europe/Athens", "Athens", "GMT+2", "EET-2EEST,M3.5.0/3,M10.5.0/4"},
    {"Europe/Istanbul", "Istanbul", "GMT+3", "<+03>-3"},
    {"Europe/Moscow", "Moscow", "GMT+3", "MSK-3"},
    {"Asia/Riyadh", "Riyadh, Kuwait, Baghdad", "GMT+3", "<+03>-3"},
    {"Africa/Nairobi", "Nairobi", "GMT+3", "EAT-3"},
    {"Asia/Dubai", "Dubai", "GMT+4", "<+04>-4"},
    {"Asia/Karachi", "Karachi", "GMT+5", "PKT-5"},
    {"Asia/Kolkata", "India", "GMT+5:30", "IST-5:30"},
    {"Asia/Dhaka", "Dhaka", "GMT+6", "<+06>-6"},
    {"Asia/Bangkok", "Bangkok, Jakarta", "GMT+7", "<+07>-7"},
    {"Asia/Shanghai", "Beijing, Singapore", "GMT+8", "CST-8"},
    {"Asia/Tokyo", "Tokyo, Seoul", "GMT+9", "JST-9"},
    {"Australia/Sydney", "Sydney", "GMT+10", "AEST-10AEDT,M10.1.0,M4.1.0/3"},
    {"Pacific/Auckland", "Auckland", "GMT+12", "NZST-12NZDT,M9.5.0,M4.1.0/3"},
};
constexpr int ZONE_COUNT = sizeof(zones) / sizeof(zones[0]);
constexpr int DEFAULT_ZONE = 10;  // Africa/Cairo

std::string format(const char* fmt) {
    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    char buf[64];
    strftime(buf, sizeof(buf), fmt, &t);
    return buf;
}

} // namespace

std::string timeutil::clock() {
    std::string a = ampm();
    return a.empty() ? clock_digits() : clock_digits() + " " + a;
}

std::string timeutil::clock_digits() {
    if (settings::h24()) return format("%H:%M");
    std::string s = format("%I:%M");
    if (s[0] == '0') s.erase(0, 1);
    return s;
}

std::string timeutil::ampm() { return settings::h24() ? "" : format("%p"); }

std::string timeutil::date_long() { return format("%A, %d %B"); }

std::string timeutil::date_short() { return format("%a, %b %d"); }

std::string timeutil::weekday() { return format("%A"); }

std::string timeutil::day_month() {
    std::string s = format("%d %B");
    return s.size() > 1 && s[0] == '0' ? s.substr(1) : s;
}
std::string timeutil::hours() { return format(settings::h24() ? "%H" : "%I"); }
std::string timeutil::minutes() { return format("%M"); }

std::string timeutil::ago(long t) {
    long d = (long)time(nullptr) - t;
    if (d < 60) return "now";
    if (d < 3600) return std::to_string(d / 60) + " min";
    if (d < 86400) return std::to_string(d / 3600) + " h";
    return std::to_string(d / 86400) + " d";
}

int timeutil::zone_count() { return ZONE_COUNT; }

const timeutil::Zone& timeutil::zone(int index) {
    return zones[index >= 0 && index < ZONE_COUNT ? index : DEFAULT_ZONE];
}

int timeutil::zone_index() {
    std::string id = settings::get(settings::key::tz, "");
    for (int i = 0; i < ZONE_COUNT; i++) if (id == zones[i].id) return i;
    return DEFAULT_ZONE;
}

void timeutil::apply_zone() {
    setenv("TZ", zone(zone_index()).posix, 1);
    tzset();
}
