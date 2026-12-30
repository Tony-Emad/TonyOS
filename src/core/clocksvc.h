#pragma once
// Alarms. Runs in the background so they ring when the Clock app is closed;
// the shell draws the full-screen ringing page (shell/screens).

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace clocksvc {

void start();  // once at boot
void stop_ringing();
void snooze();  // stops ringing, rings again in 5 minutes

struct RingView {
    std::function<void(const std::string& time, const char* sub)> ring;  // shows the page
    std::function<void()> close;
};
void set_view(RingView view);

// ---- Alarms (saved in settings) ----
struct Alarm {
    int hour, minute;
    bool on;
};
constexpr int MAX_ALARMS = 6;
std::vector<Alarm>& alarms();
void save_alarms();  // call after changing alarms()
std::string format(int hour, int minute);  // "07:30" or "7:30 AM"

} // namespace clocksvc
