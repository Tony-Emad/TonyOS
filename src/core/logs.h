#pragma once
// Small in-memory system log (Settings > Developer options > Logs, and the
// web panel later). Also printed to the console. LVGL warnings land here too.

#include <deque>
#include <string>

namespace logs {

constexpr size_t MAX_LINES = 100;

void start();  // once at boot: catches LVGL warnings
void add(const char* tag, const char* fmt, ...);  // printf style
const std::deque<std::string>& lines();          // oldest first, "12:04:05 wifi: connected"
void clear();

} // namespace logs
