#pragma once

#include <string>

namespace timeutil {

std::string clock();      // "14:05" or "2:05 PM" depending on settings
std::string clock_digits();  // "14:05" or "2:05": big clocks draw AM / PM smaller, beside it
std::string ampm();          // "PM", or "" in 24-hour time
std::string date_long();  // "Thursday, 29 October"
std::string date_short(); // "Thu, Oct 29"
std::string weekday();    // "Thursday"
std::string day_month();  // "29 October" (no leading zero)
std::string hours();      // "14" or "02" depending on settings
std::string minutes();    // "05"
std::string ago(long t);  // "now", "5 min", "2 h", "3 d" since a time() value

// Time zones. `posix` goes into the TZ variable, which the C library on both
// macOS and the ESP32 (newlib) understands, daylight saving rules included.
struct Zone {
    const char* id;     // "Africa/Cairo", saved in settings
    const char* label;  // "Cairo"
    const char* gmt;    // "GMT+2" (standard time)
    const char* posix;
};
int zone_count();
const Zone& zone(int index);
int zone_index();   // the saved one (Cairo by default)
void apply_zone();  // at boot and after changing settings::key::tz

} // namespace timeutil
