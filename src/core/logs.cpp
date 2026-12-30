#include "core/logs.h"
#include "lvgl.h"

#include <cstdarg>
#include <cstdio>
#include <ctime>

namespace {

std::deque<std::string> list;

void push(const std::string& line) {
    printf("%s\n", line.c_str());
    list.push_back(line);
    if (list.size() > logs::MAX_LINES) list.pop_front();
}

void lvgl_print(lv_log_level_t, const char* buf) {
    std::string s = buf;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    logs::add("lvgl", "%s", s.c_str());
}

} // namespace

void logs::start() { lv_log_register_print_cb(lvgl_print); }

void logs::add(const char* tag, const char* fmt, ...) {
    char msg[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    char stamp[12];
    strftime(stamp, sizeof(stamp), "%H:%M:%S", &t);
    push(std::string(stamp) + " " + tag + ": " + msg);
}

const std::deque<std::string>& logs::lines() { return list; }
void logs::clear() { list.clear(); }
